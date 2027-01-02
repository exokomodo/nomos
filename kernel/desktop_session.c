#include "desktop_session.h"

#include "kstring.h"
#include "term_repl.h"
#include "trap_gic_arm64.h"
#include "uart_pl011.h"

static char     g_cmd_buf[256];
static uint32_t g_cmd_len = 0U;

__attribute__((noreturn)) void nomos_desktop_bringup_and_run(const nomos_desktop_params_t* p) {
    /* M7: Initialize any attached VirtIO-Input (keyboard / tablet / mouse) HID devices */
    uint32_t active_inputs = 0U;
    for (uint32_t i = 0U; i < p->input_dev_count; ++i) {
        nomos_cap_t in_dma_cap = NOMOS_CAP_INVALID;
        void*       in_dma_mem = NULL;
        if (nomos_sys_arena_create(&g_kernel, p->drv_pid, &in_dma_cap, &in_dma_mem) == NOMOS_OK &&
            nomos_virtio_input_init(
                &g_input_devs[active_inputs], p->input_mmios[i], p->input_vers[i], in_dma_mem, p->aot_notify)) {
            active_inputs++;
        }
    }

    uint32_t scan_w     = (active_inputs > 0U) ? NOMOS_DESKTOP_W : 640U;
    uint32_t scan_h     = (active_inputs > 0U) ? NOMOS_DESKTOP_H : 400U;
    int32_t  desk_scale = (scan_w >= 1600U) ? 2 : 1;
    nomos_hid_init(&g_hid, (int32_t)scan_w, (int32_t)scan_h);

    /* M5, M7, M10 & M12: Register 3 Windows (`nsh`, `Studio`, `Bred`) under 4-Workspace Tiling/Floating WM */
    uint32_t bred_pid = 0U;
    KASSERT(nomos_sys_spawn(
                &g_kernel, p->init_pid, "bred", NOMOS_CAP_INVALID, NOMOS_XFER_MOVE, &bred_pid, NULL, NULL) == NOMOS_OK,
            "spawn bred");

    nomos_compositor_init(&g_compositor, &g_kernel, p->comp_pid);
    nomos_compositor_set_scale(&g_compositor, desk_scale);
    nomos_compositor_enable_wm(&g_compositor, (int32_t)scan_w, (int32_t)scan_h, NOMOS_WM_TILED);
    g_compositor.split_x_permille = 580;
    g_compositor.split_y_permille = 460;

    /* Window 1: `Nomos Shell (nsh)` -> slot 1 (Workspaces `1:Split` + `2:Shell` fullscreen) */
    nomos_cap_t nsh_ui_w      = NOMOS_CAP_INVALID;
    nomos_cap_t nsh_ui_r_app  = NOMOS_CAP_INVALID;
    nomos_cap_t nsh_ui_r_comp = NOMOS_CAP_INVALID;
    KASSERT(nomos_sys_slot_create(&g_kernel, p->nsh_pid, &nsh_ui_w, &nsh_ui_r_app) == NOMOS_OK, "nsh ui slot");
    KASSERT(nomos_sys_slot_share_reader(&g_kernel, p->nsh_pid, nsh_ui_r_app, p->comp_pid, &nsh_ui_r_comp) == NOMOS_OK,
            "nsh ui share");
    nomos_cap_t nsh_ev_send = NOMOS_CAP_INVALID;
    nomos_cap_t nsh_ev_b    = NOMOS_CAP_INVALID;
    nomos_cap_t nsh_ev_recv = NOMOS_CAP_INVALID;
    KASSERT(nomos_sys_chan_create(&g_kernel, p->comp_pid, 8U, &nsh_ev_send, &nsh_ev_b) == NOMOS_OK, "nsh ev ch");
    KASSERT(nomos_sys_chan_grant_ep(&g_kernel, p->comp_pid, nsh_ev_b, p->nsh_pid, &nsh_ev_recv) == NOMOS_OK,
            "nsh ev grant");
    KASSERT(nomos_compositor_register_window(&g_compositor, p->nsh_pid, nsh_ui_r_comp, nsh_ev_send, NULL, NULL) ==
                NOMOS_OK,
            "reg nsh win");
    const uint32_t nsh_win_slot = 1U;
    (void)nomos_compositor_set_window_workspaces(&g_compositor, nsh_win_slot, (uint8_t)((1U << 0) | (1U << 1)));
    (void)nomos_compositor_set_window_pos(&g_compositor, nsh_win_slot, 18 * desk_scale, 36 * desk_scale);
    (void)nomos_compositor_set_window_size(&g_compositor, nsh_win_slot, 690 * desk_scale, 340 * desk_scale);
    nomos_ui_client_init(&g_nsh_ui, &g_kernel, p->nsh_pid, nsh_ui_w, nsh_ev_recv);
    nomos_ui_set_scale(&g_nsh_ui, desk_scale);

    /* Window 2: `Signal Studio + EL0 Supervisor` -> slot 2 (Workspaces `1:Split` + `4:Studio` fullscreen) */
    nomos_cap_t ui_w      = NOMOS_CAP_INVALID;
    nomos_cap_t ui_r_app  = NOMOS_CAP_INVALID;
    nomos_cap_t ui_r_comp = NOMOS_CAP_INVALID;
    KASSERT(nomos_sys_slot_create(&g_kernel, p->studio_pid, &ui_w, &ui_r_app) == NOMOS_OK, "ui slot");
    KASSERT(nomos_sys_slot_share_reader(&g_kernel, p->studio_pid, ui_r_app, p->comp_pid, &ui_r_comp) == NOMOS_OK,
            "ui share");

    nomos_cap_t ev_send = NOMOS_CAP_INVALID;
    nomos_cap_t ev_b    = NOMOS_CAP_INVALID;
    nomos_cap_t ev_recv = NOMOS_CAP_INVALID;
    KASSERT(nomos_sys_chan_create(&g_kernel, p->comp_pid, 8U, &ev_send, &ev_b) == NOMOS_OK, "ev ch");
    KASSERT(nomos_sys_chan_grant_ep(&g_kernel, p->comp_pid, ev_b, p->studio_pid, &ev_recv) == NOMOS_OK, "ev grant");

    nomos_ui_cap_t ui_inspect_cap = 0ULL;
    nomos_ui_cap_t ui_act_cap     = 0ULL;
    KASSERT(nomos_compositor_register_window(
                &g_compositor, p->studio_pid, ui_r_comp, ev_send, &ui_inspect_cap, &ui_act_cap) == NOMOS_OK,
            "reg studio win");
    const uint32_t studio_win_slot = 2U;
    (void)nomos_compositor_set_window_workspaces(&g_compositor, studio_win_slot, (uint8_t)((1U << 0) | (1U << 3)));
    (void)nomos_compositor_set_window_pos(&g_compositor, studio_win_slot, 770 * desk_scale, 36 * desk_scale);
    (void)nomos_compositor_set_window_size(&g_compositor, studio_win_slot, 490 * desk_scale, 740 * desk_scale);

    nomos_ui_client_init(&g_studio_ui, &g_kernel, p->studio_pid, ui_w, ev_recv);
    nomos_ui_set_scale(&g_studio_ui, desk_scale);
    int64_t gain_db   = -12;
    int64_t cutoff_hz = 2400;

    int32_t st_x = 0, st_y = 0, st_w = 480 * desk_scale, st_h = 740 * desk_scale;
    (void)nomos_compositor_get_window_rect(&g_compositor, studio_win_slot, &st_x, &st_y, &st_w, &st_h, NULL);
    nomos_ui_begin(&g_studio_ui, "Signal Studio + EL0 Supervisor", st_x, st_y, st_w, st_h);
    (void)nomos_ui_canvas_spirv(&g_studio_ui,
                                ":viz",
                                st_w - 16 * desk_scale,
                                80 * desk_scale,
                                SPIRV_STUDIO_SPECTRUM,
                                NOMOS_SPIRV_STUDIO_WORDS,
                                0xFF15243BU);
    (void)nomos_ui_slider(&g_studio_ui, ":gain", "Gain (dB)", &gain_db, -60, 6);
    (void)nomos_ui_slider(&g_studio_ui, ":cutoff", "Cutoff (Hz)", &cutoff_hz, 200, 8000);
    KASSERT(nomos_ui_end(&g_studio_ui, NULL) == NOMOS_OK, "ui end 1");

    /* AI Agent inspects `^UiFrame` and dispatches `:set-value -3` intent */
    const void* agent_uiframe = NULL;
    KASSERT(nomos_compositor_inspect(&g_compositor, ui_inspect_cap, &agent_uiframe, NULL) == NOMOS_OK,
            "agent inspect");
    nomos_cap_t intent_cap = NOMOS_CAP_INVALID;
    void*       intent_mem = NULL;
    KASSERT(nomos_sys_arena_create(&g_kernel, p->agent_pid, &intent_cap, &intent_mem) == NOMOS_OK, "intent arena");
    static const char INTENT_TXT[] = "^UiIntent {:target :gain :op :set-value :value -3}";
    KASSERT(ndron_parse_text(INTENT_TXT, sizeof(INTENT_TXT) - 1U, intent_mem, NDRON_ARENA_QUANTUM, NULL) == NDRON_OK,
            "intent parse");
    KASSERT(nomos_compositor_act(&g_compositor, p->agent_pid, ui_act_cap, intent_cap) == NOMOS_OK, "agent act");

    nomos_ui_begin(&g_studio_ui, "Signal Studio + EL0 Supervisor", st_x, st_y, st_w, st_h);
    (void)nomos_ui_canvas_spirv(&g_studio_ui,
                                ":viz",
                                st_w - 16 * desk_scale,
                                80 * desk_scale,
                                SPIRV_STUDIO_SPECTRUM,
                                NOMOS_SPIRV_STUDIO_WORDS,
                                0xFF15243BU);
    bool slider_updated = nomos_ui_slider(&g_studio_ui, ":gain", "Gain (dB)", &gain_db, -60, 6);
    (void)nomos_ui_slider(&g_studio_ui, ":cutoff", "Cutoff (Hz)", &cutoff_hz, 200, 8000);
    KASSERT(slider_updated && gain_db == -3, "AI agent UiAct slider update failed");
    KASSERT(nomos_ui_end(&g_studio_ui, NULL) == NOMOS_OK, "ui end 2");

    /* Window 3: `Bred Code Editor` -> slot 3 (Workspaces `1:Split` + `3:Bred` fullscreen) */
    nomos_cap_t bred_ui_w      = NOMOS_CAP_INVALID;
    nomos_cap_t bred_ui_r_app  = NOMOS_CAP_INVALID;
    nomos_cap_t bred_ui_r_comp = NOMOS_CAP_INVALID;
    KASSERT(nomos_sys_slot_create(&g_kernel, bred_pid, &bred_ui_w, &bred_ui_r_app) == NOMOS_OK, "bred ui slot");
    KASSERT(nomos_sys_slot_share_reader(&g_kernel, bred_pid, bred_ui_r_app, p->comp_pid, &bred_ui_r_comp) == NOMOS_OK,
            "bred ui share");
    nomos_cap_t bred_ev_send = NOMOS_CAP_INVALID;
    nomos_cap_t bred_ev_b    = NOMOS_CAP_INVALID;
    nomos_cap_t bred_ev_recv = NOMOS_CAP_INVALID;
    KASSERT(nomos_sys_chan_create(&g_kernel, p->comp_pid, 8U, &bred_ev_send, &bred_ev_b) == NOMOS_OK, "bred ev ch");
    KASSERT(nomos_sys_chan_grant_ep(&g_kernel, p->comp_pid, bred_ev_b, bred_pid, &bred_ev_recv) == NOMOS_OK,
            "bred ev grant");
    KASSERT(nomos_compositor_register_window(&g_compositor, bred_pid, bred_ui_r_comp, bred_ev_send, NULL, NULL) ==
                NOMOS_OK,
            "reg bred win");
    const uint32_t bred_win_slot = 3U;
    (void)nomos_compositor_set_window_workspaces(&g_compositor, bred_win_slot, (uint8_t)((1U << 0) | (1U << 2)));
    (void)nomos_compositor_set_window_pos(&g_compositor, bred_win_slot, 48 * desk_scale, 356 * desk_scale);
    (void)nomos_compositor_set_window_size(&g_compositor, bred_win_slot, 710 * desk_scale, 420 * desk_scale);
    nomos_ui_client_init(&g_bred_ui, &g_kernel, bred_pid, bred_ui_w, bred_ev_recv);
    nomos_ui_set_scale(&g_bred_ui, desk_scale);

    nomos_cap_t bred_buf_w      = NOMOS_CAP_INVALID;
    nomos_cap_t bred_buf_r_app  = NOMOS_CAP_INVALID;
    nomos_cap_t bred_buf_r_comp = NOMOS_CAP_INVALID;
    KASSERT(nomos_sys_slot_create(&g_kernel, bred_pid, &bred_buf_w, &bred_buf_r_app) == NOMOS_OK, "bred buf slot");
    KASSERT(nomos_sys_slot_share_reader(&g_kernel, bred_pid, bred_buf_r_app, p->comp_pid, &bred_buf_r_comp) ==
                NOMOS_OK,
            "bred buf share");

    nomos_bred_init(&g_bred, "bred_live.c", NOMOS_BRED_LANG_C23);
    g_bred.visible_rows = 14U;
    bool restored_bred  = false;
    if (p->recovered_from_disk) {
        nomos_dl_query_t tbq;
        memset(&tbq, 0, sizeof(tbq));
        tbq.clause_count  = 1U;
        tbq.clauses[0].op = NOMOS_DL_TAG_EQ;
        memcpy(tbq.clauses[0].str_val, "TextBuffer", 11U);
        const void* tb_arenas[8];
        uint32_t    tb_hits = 0U;
        if (nomos_store_query(&g_store, &g_nsh.active_root_cap, 1U, &tbq, NULL, tb_arenas, 8U, &tb_hits) == NOMOS_OK &&
            tb_hits > 0U) {
            uint32_t last_tb = (tb_hits <= 8U ? tb_hits : 8U) - 1U;
            if (nomos_bred_load_dron(&g_bred, tb_arenas[last_tb], NDRON_ARENA_QUANTUM) == NOMOS_OK) {
                g_bred.visible_rows = 14U;
                restored_bred       = true;
            }
        }
    }
    if (!restored_bred) {
        nomos_bred_set_text(&g_bred, BRED_C23_TEMPLATE);
        nomos_bred_set_cursor(&g_bred, 2U, 13U);
    }
    KASSERT(nomos_bred_publish_slot(&g_bred, &g_kernel, bred_pid, bred_buf_w, NULL) == NOMOS_OK, "bred publish");

    term_println("Nomos Lisp-1 Shell (nsh) - Workspaces 1..4 (Top Bar / F1..F4) | Drag Splitters to Resize");
    term_println("  fib-c23 12  |  persist-cube 9  |  bred_live 12  |  query-tag 'Package  |  help");
    term_println("------------------------------------------------------------------------------------");
    if (p->recovered_from_disk) {
        term_println("[boot] M11 Cross-Reboot Recovery: BLAKE3-verified store & Bred buffer from virtio-blk!");
    } else {
        term_println("[boot] M11 Checkpoint: formatted & persisted BLAKE3 store to virtio-blk!");
    }

    int64_t bred_arg_x0   = 12;
    int64_t bred_boot_ret = 0;
    char    bred_status[144];
    bred_status[0] = '\0';
    KASSERT(compile_and_run_bred_el0(bred_arg_x0, &bred_boot_ret, bred_status, sizeof(bred_status)),
            "M10 Bred live -> NIR -> EL0 compile/run failed!");
    if (!restored_bred) {
        KASSERT(bred_boot_ret == 144, "M10 Bred default template result mismatch");
    }

    nsh_ref_t nsh_res = 0U;
    if (!p->recovered_from_disk && p->blk_mmio != 0UL) {
        KASSERT(nomos_nsh_eval_line(&g_nsh, "save-store", &nsh_res) == NSH_OK &&
                    nomos_nsh_as_int(&g_nsh, nsh_res) >= 8,
                "M11 virtio-blk store checkpoint failed!");
        uart_puts("[NOMOS] M11 virtio-blk Checkpoint OK: persisted ");
        uart_put_u64(g_store.obj_count);
        uart_puts(" objects (");
        uart_put_u64((uint64_t)nomos_nsh_as_int(&g_nsh, nsh_res));
        uart_puts(" sectors) to disk\n");
    }

    static const char BRED_BTN_ID_BUF[4][12]  = {":b-run", ":b-c23", ":b-scm", ":b-undo"};
    static const char BRED_BTN_LBL_BUF[4][24] = {
        "Compile & Save @ EL0", "C23 Template", "Scheme Template", "Undo (Ctrl+Z)"};
    const char* bred_btn_ids[4];
    const char* bred_btn_labels[4];
    for (uint32_t b = 0U; b < 4U; ++b) {
        bred_btn_ids[b]    = BRED_BTN_ID_BUF[b];
        bred_btn_labels[b] = BRED_BTN_LBL_BUF[b];
    }

    int32_t br_x = 0, br_y = 0, br_w = 700 * desk_scale, br_h = 400 * desk_scale;
    (void)nomos_compositor_get_window_rect(&g_compositor, bred_win_slot, &br_x, &br_y, &br_w, &br_h, NULL);
    int32_t init_ed_h = (br_h - 120 * desk_scale) > (56 * desk_scale) ? (br_h - 120 * desk_scale) : (56 * desk_scale);
    nomos_ui_begin(&g_bred_ui, "Bred Live NIR IDE - ^TextBuffer -> EL0", br_x, br_y, br_w, br_h);
    (void)nomos_ui_button_row(&g_bred_ui, 4U, bred_btn_ids, bred_btn_labels, NULL);
    (void)nomos_ui_slider(&g_bred_ui, ":b-arg", "EL0 Arg x0", &bred_arg_x0, 0, 40);
    (void)nomos_ui_text_editor_ex(&g_bred_ui, ":editor", nomos_cap_slot(bred_buf_r_comp), init_ed_h, NULL, NULL);
    nomos_ui_label(&g_bred_ui, ":b-stat", bred_status, 0xFF4C8DFFU);
    KASSERT(nomos_ui_end(&g_bred_ui, NULL) == NOMOS_OK, "bred ui end");

    static const char NSH_BTN_ID_BUF[5][12]  = {":q-ps", ":q-fib", ":q-save", ":q-pkgs", ":q-clear"};
    static const char NSH_BTN_LBL_BUF[5][14] = {"ps", "fib-c23 12", "save-store", "packages", "clear"};
    const char*       nsh_btn_ids[5];
    const char*       nsh_btn_labels[5];
    for (uint32_t b = 0U; b < 5U; ++b) {
        nsh_btn_ids[b]    = NSH_BTN_ID_BUF[b];
        nsh_btn_labels[b] = NSH_BTN_LBL_BUF[b];
    }
    render_nsh_ui_frame(nsh_win_slot, nsh_btn_ids, nsh_btn_labels, NULL, "", 0U, true, 0xFF4C8DFFU);
    KASSERT(nomos_ui_end(&g_nsh_ui, NULL) == NOMOS_OK, "nsh ui end");
    (void)nomos_compositor_bring_to_front(&g_compositor, nsh_win_slot);

    uint32_t drawn_widgets = 0U;
    KASSERT(nomos_compositor_render_desktop(&g_compositor,
                                            NOMOS_THEME_MIDNIGHT,
                                            "NOMOS v0.6",
                                            "Procs: 7  |  60 Hz  |  EL0 + AI Bus: Ready",
                                            g_hid.cursor_x,
                                            g_hid.cursor_y,
                                            false,
                                            0U,
                                            g_desktop_fb,
                                            scan_w,
                                            scan_h,
                                            &drawn_widgets) == NOMOS_OK &&
                drawn_widgets > 4U,
            "compositor desktop render failed");

    nomos_cap_t gpu_dma_cap   = NOMOS_CAP_INVALID;
    void*       gpu_dma_arena = NULL;
    KASSERT(nomos_sys_arena_create(&g_kernel, p->drv_pid, &gpu_dma_cap, &gpu_dma_arena) == NOMOS_OK, "gpu dma");
    if (p->gpu_mmio != 0UL) {
        KASSERT(nomos_virtio_gpu_init(
                    &g_gpu_dev, p->gpu_mmio, p->gpu_ver, gpu_dma_arena, g_desktop_fb, scan_w, scan_h, p->aot_notify),
                "virtio-gpu 2D scanout init failed");
    }
    uart_puts("[NOMOS] M5 Compositor + SPIR-V + AI Bus + virtio-gpu 2D Scanout OK\n");

    /* M6: Capability-Scoped Networking (`netd`) + Cross-ISA `x86_64` AOT */
    nomos_netd_init(&g_netd);
    nomos_net_cap_t net_cap = 0ULL;
    KASSERT(
        nomos_netd_mint_root(
            &g_netd, nomos_ipv4_pack(10, 42, 0, 0), 16U, 443U, 443U, NOMOS_PROTO_HTTPS, "exokomodo.com", &net_cap) ==
            NOMOS_OK,
        "netd mint");
    nomos_cap_t net_req_cap = NOMOS_CAP_INVALID;
    void*       net_req_mem = NULL;
    KASSERT(nomos_sys_arena_create(&g_kernel, p->studio_pid, &net_req_cap, &net_req_mem) == NOMOS_OK, "net req");
    static const char NET_REQ[] = "^NetConnect {:host \"api.exokomodo.com\" :ip (10 42 1 9) :port 443 :proto :https}";
    KASSERT(ndron_parse_text(NET_REQ, sizeof(NET_REQ) - 1U, net_req_mem, NDRON_ARENA_QUANTUM, NULL) == NDRON_OK,
            "net parse");
    KASSERT(nomos_netd_authorize_dron(&g_netd, net_cap, net_req_mem) == NOMOS_OK, "netd authorize failed");
    (void)nomos_sys_cap_drop(&g_kernel, p->studio_pid, net_req_cap);
    uart_puts("[NOMOS] M6 netd CIDR/Domain Capability + NIR->x86_64 Cross-AOT (");
    uart_put_u64(p->x64_probe_bytes);
    uart_puts("B) OK\n");

    uint64_t elapsed_ticks = nomos_arch_timer_ticks() - p->t0;
    uart_puts("[NOMOS] SELF-TEST PASS: M0-M12 Full OS Stack Verified (");
    uart_put_u64(elapsed_ticks);
    uart_puts(" ticks)\n");

    if (active_inputs == 0U || !g_gpu_dev.initialized) {
        uart_puts("[NOMOS] BOOT OK — Powering off cleanly via PSCI SYSTEM_OFF.\n");
        uart_puts("============================================================\n");
        psci_system_off();
    }

    uart_puts("[NOMOS] M7/M8/M12 Interactive Retina Desktop Active (2560x1600 @ 60Hz, ");
    uart_put_u64(active_inputs);
    uart_puts(" VirtIO-HID devices + EL0 Supervisor)\n");
    uart_puts("============================================================\n");
    uart_puts("nsh> ");

    nomos_theme_id_t active_theme  = NOMOS_THEME_MIDNIGHT;
    uint32_t         worker_seq    = 1U;
    uint32_t         agent_seq     = 0U;
    uint32_t         frame_counter = 1U;
    uint64_t         frame_ticks   = p->hz / 60ULL;
    if (frame_ticks == 0ULL) {
        frame_ticks = 100000ULL;
    }
    uint64_t next_frame_due = nomos_arch_timer_ticks() + frame_ticks;

    char store_badge[64];
    store_badge[0] = '\0';
    k_append_str(store_badge, sizeof(store_badge), "Store: @blake3/");
    k_append_str(store_badge, sizeof(store_badge), p->sb_hex);

    char agent_status[64];
    agent_status[0] = '\0';
    k_append_str(agent_status, sizeof(agent_status), "AI Bus: UiAct :gain -> -3 dB");

    for (;;) {
        nomos_hid_begin_frame(&g_hid);
        bool saw_pointer = false;

        for (uint32_t d = 0U; d < active_inputs; ++d) {
            virtio_input_event_t ev;
            while (nomos_virtio_input_poll(&g_input_devs[d], &ev)) {
                nomos_hid_process_event(&g_hid, &ev);
                if (ev.type == NOMOS_EV_ABS || ev.type == NOMOS_EV_REL ||
                    (ev.type == NOMOS_EV_KEY && ev.code == NOMOS_BTN_LEFT)) {
                    saw_pointer = true;
                }
            }
        }

        char uch = '\0';
        while (uart_try_getc(&uch)) {
            nomos_hid_push_char(&g_hid, uch);
        }

        if (saw_pointer || g_hid.left_down || g_hid.left_just_pressed) {
            (void)nomos_compositor_pointer_event(
                &g_compositor, g_hid.cursor_x, g_hid.cursor_y, g_hid.left_down, g_hid.left_just_pressed, NULL);
        }

        char kch       = '\0';
        bool bred_edit = false;
        while (nomos_hid_pop_char(&g_hid, &kch)) {
            uint8_t uk = (uint8_t)kch;
            if (uk >= NOMOS_HID_KEY_WS1 && uk <= NOMOS_HID_KEY_WS4) {
                (void)nomos_compositor_switch_workspace(&g_compositor, (uint32_t)(uk - NOMOS_HID_KEY_WS1));
                continue;
            }
            if (uk == NOMOS_HID_KEY_WM_TOGGLE) {
                nomos_compositor_toggle_wm_mode(&g_compositor);
                continue;
            }

            if (g_compositor.focused_slot == bred_win_slot) {
                if (nomos_bred_handle_key(&g_bred, kch)) {
                    bred_edit = true;
                }
                continue;
            }
            if (kch == '\b' || uk == NOMOS_HID_KEY_DEL_FWD) {
                if (g_cmd_len > 0U) {
                    g_cmd_len--;
                    g_cmd_buf[g_cmd_len] = '\0';
                    uart_puts("\b \b");
                }
            } else if (kch == '\n') {
                uart_putc('\n');
                g_cmd_buf[g_cmd_len] = '\0';
                exec_interactive_nsh_command(g_cmd_buf,
                                             p->agent_pid,
                                             ui_inspect_cap,
                                             ui_act_cap,
                                             p->el0_code_arena,
                                             p->el0_stack_arena,
                                             p->el0_ro_dron_arena,
                                             p->el0_peer_priv_arena,
                                             &active_theme,
                                             &agent_seq,
                                             agent_status,
                                             sizeof(agent_status));
                g_cmd_len    = 0U;
                g_cmd_buf[0] = '\0';
                uart_puts("nsh> ");
            } else if (uk >= 0x20U && uk <= 0x7EU && g_cmd_len + 1U < sizeof(g_cmd_buf)) {
                g_cmd_buf[g_cmd_len++] = kch;
                g_cmd_buf[g_cmd_len]   = '\0';
                uart_putc(kch);
            }
        }
        if (bred_edit) {
            (void)nomos_bred_publish_slot(&g_bred, &g_kernel, bred_pid, bred_buf_w, NULL);
        }

        uint64_t now = nomos_arch_timer_ticks();
        if (now < next_frame_due) {
            for (volatile uint32_t pause = 0U; pause < 4000U; ++pause) {
                __asm__ volatile("yield");
            }
            continue;
        }
        next_frame_due = now + frame_ticks;
        frame_counter++;

        nomos_ui_theme_t th          = nomos_ui_get_theme(active_theme);
        int32_t          nsh_btn_idx = -1;
        render_nsh_ui_frame(nsh_win_slot,
                            nsh_btn_ids,
                            nsh_btn_labels,
                            &nsh_btn_idx,
                            g_cmd_buf,
                            g_cmd_len,
                            ((frame_counter / 20U) & 1U) == 0U,
                            th.accent);
        if (nsh_btn_idx >= 0) {
            const char* quick_cmd = NULL;
            if (nsh_btn_idx == 0) {
                quick_cmd = "ps";
            } else if (nsh_btn_idx == 1) {
                quick_cmd = "fib-c23 12";
            } else if (nsh_btn_idx == 2) {
                quick_cmd = "save-store";
            } else if (nsh_btn_idx == 3) {
                quick_cmd = "query-tag 'Package";
            } else if (nsh_btn_idx == 4) {
                quick_cmd = "clear";
            }
            if (quick_cmd != NULL) {
                exec_interactive_nsh_command(quick_cmd,
                                             p->agent_pid,
                                             ui_inspect_cap,
                                             ui_act_cap,
                                             p->el0_code_arena,
                                             p->el0_stack_arena,
                                             p->el0_ro_dron_arena,
                                             p->el0_peer_priv_arena,
                                             &active_theme,
                                             &agent_seq,
                                             agent_status,
                                             sizeof(agent_status));
            }
        }
        (void)nomos_ui_end(&g_nsh_ui, NULL);

        int32_t  bred_btn_idx = -1;
        uint32_t clk_ln       = 0U;
        uint32_t clk_col      = 0U;
        int32_t  bx = 96, by = 686, bw = 1440, bh = 882;
        (void)nomos_compositor_get_window_rect(&g_compositor, bred_win_slot, &bx, &by, &bw, &bh, NULL);
        int32_t  ed_h     = (bh - 120 * desk_scale) > (56 * desk_scale) ? (bh - 120 * desk_scale) : (56 * desk_scale);
        uint32_t ed_vrows = (uint32_t)((ed_h - 10 * desk_scale) / (19 * desk_scale));
        ed_vrows          = ed_vrows > 2U ? ed_vrows : 2U;
        if (g_bred.visible_rows != ed_vrows) {
            g_bred.visible_rows = ed_vrows;
            (void)nomos_bred_publish_slot(&g_bred, &g_kernel, bred_pid, bred_buf_w, NULL);
        }

        nomos_ui_begin(&g_bred_ui, "Bred Live NIR IDE - ^TextBuffer -> EL0", bx, by, bw, bh);
        if (nomos_ui_button_row(&g_bred_ui, 4U, bred_btn_ids, bred_btn_labels, &bred_btn_idx)) {
            if (bred_btn_idx == 0) {
                if (compile_and_run_bred_el0(bred_arg_x0, NULL, bred_status, sizeof(bred_status))) {
                    uint32_t secs = 0U;
                    if (kernel_persist_store_and_bred(NULL, &secs)) {
                        k_append_str(bred_status, sizeof(bred_status), " [Saved]");
                    }
                }
            } else if (bred_btn_idx == 1) {
                nomos_bred_init(&g_bred, "bred_live.c", NOMOS_BRED_LANG_C23);
                g_bred.visible_rows = ed_vrows;
                nomos_bred_set_text(&g_bred, BRED_C23_TEMPLATE);
                (void)nomos_bred_publish_slot(&g_bred, &g_kernel, bred_pid, bred_buf_w, NULL);
            } else if (bred_btn_idx == 2) {
                nomos_bred_init(&g_bred, "bred_live.scm", NOMOS_BRED_LANG_SCHEME);
                g_bred.visible_rows = ed_vrows;
                nomos_bred_set_text(&g_bred, BRED_SCM_TEMPLATE);
                (void)nomos_bred_publish_slot(&g_bred, &g_kernel, bred_pid, bred_buf_w, NULL);
            } else if (bred_btn_idx == 3) {
                if (nomos_bred_undo(&g_bred)) {
                    (void)nomos_bred_publish_slot(&g_bred, &g_kernel, bred_pid, bred_buf_w, NULL);
                }
            }
        }
        (void)nomos_ui_slider(&g_bred_ui, ":b-arg", "EL0 Arg x0", &bred_arg_x0, 0, 40);
        if (nomos_ui_text_editor_ex(&g_bred_ui, ":editor", nomos_cap_slot(bred_buf_r_comp), ed_h, &clk_ln, &clk_col)) {
            nomos_bred_set_cursor(&g_bred, clk_ln, clk_col);
            (void)nomos_bred_publish_slot(&g_bred, &g_kernel, bred_pid, bred_buf_w, NULL);
        }
        nomos_ui_label(&g_bred_ui, ":b-stat", bred_status, th.accent);
        (void)nomos_ui_end(&g_bred_ui, NULL);

        char el0_badge[80];
        el0_badge[0] = '\0';
        k_append_str(el0_badge, sizeof(el0_badge), "EL0 ASID=1 Contained Faults: ");
        k_append_i64(el0_badge, sizeof(el0_badge), (int64_t)g_el0_contained_faults);

        char irq_badge[80];
        irq_badge[0] = '\0';
        k_append_str(irq_badge, sizeof(irq_badge), "GICv");
        k_append_i64(irq_badge, sizeof(irq_badge), (int64_t)g_gic_version);
        k_append_str(irq_badge, sizeof(irq_badge), " Timer IRQs (250 Hz): ");
        k_append_i64(irq_badge, sizeof(irq_badge), (int64_t)g_timer_irq_count);

        int32_t sx = 1580, sy = 76, sw = 952, sh_px = 1492;
        (void)nomos_compositor_get_window_rect(&g_compositor, studio_win_slot, &sx, &sy, &sw, &sh_px, NULL);
        int32_t canvas_w = (sw > 32 * desk_scale) ? (sw - 16 * desk_scale) : (32 * desk_scale);
        int32_t canvas_h = sh_px - 364 * desk_scale;
        if (canvas_h > 150 * desk_scale) {
            canvas_h = 150 * desk_scale;
        }
        if (canvas_h < 44 * desk_scale) {
            canvas_h = 44 * desk_scale;
        }

        nomos_ui_begin(&g_studio_ui, "Signal Studio + EL0 Supervisor", sx, sy, sw, sh_px);
        (void)nomos_ui_canvas_spirv(
            &g_studio_ui, ":viz", canvas_w, canvas_h, SPIRV_STUDIO_SPECTRUM, NOMOS_SPIRV_STUDIO_WORDS, 0xFF15243BU);
        (void)nomos_ui_slider(&g_studio_ui, ":gain", "Gain (dB)", &gain_db, -60, 6);
        (void)nomos_ui_slider(&g_studio_ui, ":cutoff", "Cutoff (Hz)", &cutoff_hz, 200, 8000);
        nomos_ui_label(&g_studio_ui, ":st-oid", store_badge, 0U);
        nomos_ui_label(&g_studio_ui, ":st-el0", el0_badge, th.accent);
        nomos_ui_label(&g_studio_ui, ":st-irq", irq_badge, 0U);
        nomos_ui_label(&g_studio_ui, ":st-net", "Net Cap: 10.42.0.0/16 :443 https", 0U);
        nomos_ui_label(&g_studio_ui, ":st-ai", agent_status, th.accent);

        if (nomos_ui_button(&g_studio_ui, ":btn-ai", "AI Agent: Auto-Tune UI")) {
            ai_agent_auto_tune_studio(
                p->agent_pid, ui_inspect_cap, ui_act_cap, &agent_seq, agent_status, sizeof(agent_status));
        }
        if (nomos_ui_button(&g_studio_ui, ":btn-el0", "Run EL0 NIR Sandbox + Trap Test")) {
            run_el0_live_sandbox_demo(
                p->el0_code_arena, p->el0_stack_arena, p->el0_ro_dron_arena, p->el0_peer_priv_arena);
        }
        if (nomos_ui_button(&g_studio_ui, ":btn-theme", "Switch Desktop Theme")) {
            active_theme = (nomos_theme_id_t)(((uint32_t)active_theme + 1U) % 3U);
            term_println("[compositor] Switched OS theme");
        }
        if (nomos_ui_button(&g_studio_ui, ":btn-spawn", "Spawn Isolated Process")) {
            char wname[24];
            wname[0] = '\0';
            k_append_str(wname, sizeof(wname), "worker-");
            k_append_i64(wname, sizeof(wname), (int64_t)worker_seq++);
            uint32_t wpid = 0U;
            if (nomos_sys_spawn(
                    &g_kernel, p->init_pid, wname, NOMOS_CAP_INVALID, NOMOS_XFER_MOVE, &wpid, NULL, NULL) ==
                NOMOS_OK) {
                char sp_msg[64];
                sp_msg[0] = '\0';
                k_append_str(sp_msg, sizeof(sp_msg), "[kernel] Spawned ");
                k_append_str(sp_msg, sizeof(sp_msg), wname);
                k_append_str(sp_msg, sizeof(sp_msg), " (pid=");
                k_append_i64(sp_msg, sizeof(sp_msg), (int64_t)wpid);
                k_append_str(sp_msg, sizeof(sp_msg), ")");
                term_println(sp_msg);
            } else {
                term_println("[kernel] Process table full (max 32)");
            }
        }
        if (nomos_ui_button(&g_studio_ui, ":btn-off", "Power Off Nomos")) {
            uart_puts("\n[NOMOS] Power Off clicked in GUI — shutting down via PSCI.\n");
            psci_system_off();
        }
        (void)nomos_ui_end(&g_studio_ui, NULL);

        static const char THEME_NAMES[3][12] = {"Midnight", "Paper", "Contrast"};
        char              right_bar[96];
        right_bar[0] = '\0';
        k_append_str(right_bar, sizeof(right_bar), "Procs: ");
        k_append_i64(right_bar, sizeof(right_bar), (int64_t)count_active_procs());
        k_append_str(right_bar, sizeof(right_bar), "  |  IRQs: ");
        k_append_i64(right_bar, sizeof(right_bar), (int64_t)g_timer_irq_count);
        k_append_str(right_bar, sizeof(right_bar), "  |  Theme: ");
        k_append_str(right_bar, sizeof(right_bar), THEME_NAMES[(uint32_t)active_theme % 3U]);

        uint32_t anim_phase = frame_counter + (uint32_t)(gain_db + 60);
        (void)nomos_compositor_render_desktop(&g_compositor,
                                              active_theme,
                                              "NOMOS v0.6",
                                              right_bar,
                                              g_hid.cursor_x,
                                              g_hid.cursor_y,
                                              g_hid.left_down,
                                              anim_phase,
                                              g_desktop_fb,
                                              NOMOS_DESKTOP_W,
                                              NOMOS_DESKTOP_H,
                                              NULL);
        (void)nomos_virtio_gpu_flush(&g_gpu_dev, 0U, 0U, NOMOS_DESKTOP_W, NOMOS_DESKTOP_H);
    }
}
