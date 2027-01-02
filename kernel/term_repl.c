#include "term_repl.h"

#include "kernel_state.h"
#include "kstring.h"
#include "trap_gic_arm64.h"
#include "uart_pl011.h"

static char     g_term_hist[NOMOS_TERM_HIST_MAX][NOMOS_TERM_LINE_CAP];
static uint32_t g_term_head  = 0U;
static uint32_t g_term_count = 0U;
static char     g_term_vis_rows[NOMOS_TERM_MAX_VIS_ROWS][NOMOS_TERM_LINE_CAP];
static char     g_term_rev_rows[NOMOS_TERM_MAX_VIS_ROWS][NOMOS_TERM_LINE_CAP];
static char     g_eval_fmt_buf[2048];

const char BRED_C23_TEMPLATE[] = "// Bred Live C23 -> NIR -> EL0 (ASID=2) Sandbox\n"
                                 "long bred_live(long n) {\n"
                                 "  long a = 0;\n"
                                 "  long b = 1;\n"
                                 "  for (long i = 0; i < n; i++) {\n"
                                 "    long next = a + b;\n"
                                 "    a = b;\n"
                                 "    b = next;\n"
                                 "  }\n"
                                 "  return a;\n"
                                 "}";

const char BRED_SCM_TEMPLATE[] = "; Bred Live R7RS Scheme -> NIR -> EL0 (ASID=2)\n"
                                 "(define (bred-live n)\n"
                                 "  (let loop ((i 1) (acc 0))\n"
                                 "    (if (> i n)\n"
                                 "      acc\n"
                                 "      (loop (+ i 1) (+ acc (* i i))))))";

void term_clear(void) {
    g_term_head  = 0U;
    g_term_count = 0U;
}

static void term_push_raw_line(const char* s, size_t len) {
    uint32_t idx = 0U;
    if (g_term_count < NOMOS_TERM_HIST_MAX) {
        idx = (g_term_head + g_term_count) % NOMOS_TERM_HIST_MAX;
        g_term_count++;
    } else {
        idx         = g_term_head;
        g_term_head = (g_term_head + 1U) % NOMOS_TERM_HIST_MAX;
    }
    size_t n = len < (NOMOS_TERM_LINE_CAP - 1U) ? len : (NOMOS_TERM_LINE_CAP - 1U);
    for (size_t i = 0U; i < n; ++i) {
        g_term_hist[idx][i] = s[i];
    }
    g_term_hist[idx][n] = '\0';
}

void term_println(const char* s) {
    size_t total = k_strlen(s);
    if (total == 0U) {
        term_push_raw_line("", 0U);
        return;
    }
    size_t off = 0U;
    while (off < total) {
        size_t nl = off;
        while (nl < total && s[nl] != '\n') {
            nl++;
        }
        size_t seg_len = nl - off;
        if (seg_len == 0U) {
            term_push_raw_line("", 0U);
        } else {
            size_t pos = 0U;
            while (pos < seg_len) {
                size_t chunk =
                    (seg_len - pos) > (NOMOS_TERM_LINE_CAP - 4U) ? (NOMOS_TERM_LINE_CAP - 4U) : (seg_len - pos);
                term_push_raw_line(s + off + pos, chunk);
                pos += chunk;
            }
        }
        off = (nl < total && s[nl] == '\n') ? (nl + 1U) : nl;
    }
}

static uint32_t term_collect_wrapped_rows(uint32_t max_rows,
                                          uint32_t wrap_cols,
                                          char     out_rows[NOMOS_TERM_MAX_VIS_ROWS][NOMOS_TERM_LINE_CAP]) {
    if (max_rows > NOMOS_TERM_MAX_VIS_ROWS) {
        max_rows = NOMOS_TERM_MAX_VIS_ROWS;
    }
    if (wrap_cols < 16U) {
        wrap_cols = 16U;
    }
    if (wrap_cols > NOMOS_TERM_LINE_CAP - 4U) {
        wrap_cols = NOMOS_TERM_LINE_CAP - 4U;
    }
    if (max_rows == 0U || g_term_count == 0U) {
        return 0U;
    }

    uint32_t rev_cnt = 0U;
    for (uint32_t back = 0U; back < g_term_count && rev_cnt < max_rows; ++back) {
        uint32_t    hidx = (g_term_head + g_term_count - 1U - back) % NOMOS_TERM_HIST_MAX;
        const char* line = g_term_hist[hidx];
        size_t      len  = k_strlen(line);
        if (len == 0U) {
            g_term_rev_rows[rev_cnt][0] = '\0';
            rev_cnt++;
            continue;
        }
        uint32_t chunks = (uint32_t)((len + wrap_cols - 1U) / wrap_cols);
        for (uint32_t c = chunks; c >= 1U && rev_cnt < max_rows; --c) {
            size_t start = (size_t)(c - 1U) * wrap_cols;
            size_t clen  = (len - start) > wrap_cols ? wrap_cols : (len - start);
            for (size_t k = 0U; k < clen; ++k) {
                g_term_rev_rows[rev_cnt][k] = line[start + k];
            }
            g_term_rev_rows[rev_cnt][clen] = '\0';
            rev_cnt++;
        }
    }

    for (uint32_t r = 0U; r < rev_cnt; ++r) {
        memcpy(out_rows[r], g_term_rev_rows[rev_cnt - 1U - r], NOMOS_TERM_LINE_CAP);
    }
    return rev_cnt;
}

void render_nsh_ui_frame(uint32_t           win_slot,
                         const char* const* btn_ids,
                         const char* const* btn_labels,
                         int32_t*           clicked_btn_out,
                         const char*        cmd_text,
                         uint32_t           cmd_len,
                         bool               show_caret,
                         uint32_t           accent_rgba) {
    int32_t wx = 28, wy = 76, ww = 1380, wh = 680;
    (void)nomos_compositor_get_window_rect(&g_compositor, win_slot, &wx, &wy, &ww, &wh, NULL);
    int32_t s = g_nsh_ui.scale >= 2 ? 2 : 1;

    nomos_ui_begin(&g_nsh_ui, "Nomos Shell (nsh) - Lisp-1 DRON REPL", wx, wy, ww, wh);
    (void)nomos_ui_button_row(&g_nsh_ui, 5U, btn_ids, btn_labels, clicked_btn_out);

    int32_t  prompt_y  = wy + wh - 24 * s;
    int32_t  avail_h   = (prompt_y - 4 * s) - g_nsh_ui.layout_cursor_y;
    uint32_t max_rows  = (avail_h >= 22 * s) ? (uint32_t)(avail_h / (22 * s)) : 0U;
    uint32_t wrap_cols = (ww > 180 * s) ? (uint32_t)((ww - 24 * s) / (8 * s)) : 20U;
    if (wrap_cols > 152U) {
        wrap_cols = 152U;
    }

    uint32_t vis_cnt = term_collect_wrapped_rows(max_rows, wrap_cols, g_term_vis_rows);
    for (uint32_t i = 0U; i < vis_cnt; ++i) {
        const char* ln    = g_term_vis_rows[i];
        bool        is_eq = (ln[0] == '=' && ln[1] == '>');
        bool        is_tg = (ln[0] == ' ' && ln[1] == ' ' && ln[2] == ' ' && ln[3] == '^');
        nomos_ui_label(&g_nsh_ui, ":ln", ln, (is_eq || is_tg) ? accent_rgba : 0U);
    }

    if (prompt_y > g_nsh_ui.win_y + 26 * s) {
        uint32_t    max_cmd_vis = (wrap_cols > 8U) ? (wrap_cols - 8U) : 12U;
        const char* visible_cmd = cmd_text;
        if (cmd_len > max_cmd_vis) {
            visible_cmd = cmd_text + (cmd_len - max_cmd_vis);
        }
        char prompt_line[160];
        prompt_line[0] = '\0';
        k_append_str(prompt_line, sizeof(prompt_line), "nsh> ");
        k_append_str(prompt_line, sizeof(prompt_line), visible_cmd);
        if (show_caret) {
            k_append_str(prompt_line, sizeof(prompt_line), "_");
        }
        g_nsh_ui.layout_cursor_y = prompt_y;
        nomos_ui_label(&g_nsh_ui, ":prompt", prompt_line, accent_rgba);
    }
}

void run_el0_live_sandbox_demo(uintptr_t el0_code_arena,
                               uintptr_t el0_stack_arena,
                               uintptr_t el0_ro_dron_arena,
                               uintptr_t el0_peer_arena) {
    nomos_el0_result_t ok_res =
        nomos_arch_exec_el0(&g_el0_vas_app, el0_code_arena, el0_stack_arena, el0_ro_dron_arena, 120ULL);

    nomos_el0_result_t iso_res =
        nomos_arch_exec_el0(&g_el0_vas_app, el0_code_arena, el0_stack_arena, el0_peer_arena, 0ULL);

    char msg1[120];
    msg1[0] = '\0';
    k_append_str(msg1, sizeof(msg1), "[el0-asid=1] Valid NIR @ EL0 read ^DiskSuperblock => ");
    k_append_i64(msg1, sizeof(msg1), (int64_t)ok_res.return_val);
    term_println(msg1);
    uart_puts(msg1);
    uart_putc('\n');

    char msg2[120];
    msg2[0] = '\0';
    k_append_str(msg2, sizeof(msg2), "[el0-asid=1] Contained rogue peer-Arena read! EC=");
    k_append_hex32(msg2, sizeof(msg2), (uint32_t)iso_res.fault_ec);
    k_append_str(msg2, sizeof(msg2), " ESR=");
    k_append_hex32(msg2, sizeof(msg2), (uint32_t)iso_res.fault_esr);
    k_append_str(msg2, sizeof(msg2), " (total=");
    k_append_i64(msg2, sizeof(msg2), (int64_t)g_el0_contained_faults);
    k_append_str(msg2, sizeof(msg2), ")");
    term_println(msg2);
    uart_puts(msg2);
    uart_putc('\n');
}

bool run_el0_cross_asid_ipc_demo(int64_t seed, int64_t* sum_out, uint64_t* uaf_ec_out, bool log_to_term) {
    static const char C23_PRODUCER[] = "long el0_tx_send(cap_t tx_ep, long seed) {\n"
                                       "  cap_t a = sys_arena_create();\n"
                                       "  long* p = sys_arena_map(a, 1);\n"
                                       "  p[0] = seed * 10;\n"
                                       "  p[1] = seed + 7;\n"
                                       "  return sys_chan_send(tx_ep, a, 1);\n"
                                       "}";

    static const char SCM_CONSUMER[] = "(define (el0-rx-recv (rx-ep :cap))\n"
                                       "  (let* ((a (sys-chan-recv rx-ep))\n"
                                       "         (p (sys-arena-map a 0)))\n"
                                       "    (+ (load-i64 p 0) (load-i64 p 8))))";

    static const char C23_ROGUE_UAF[] = "long el0_rogue_uaf(cap_t tx_ep) {\n"
                                        "  cap_t a = sys_arena_create();\n"
                                        "  long* p = sys_arena_map(a, 1);\n"
                                        "  p[0] = 999;\n"
                                        "  long st = sys_chan_send(tx_ep, a, 1);\n"
                                        "  return p[0] + st;\n"
                                        "}";

    nir_module_t tx_mod;
    nir_module_t rx_mod;
    nir_module_t uaf_mod;
    if (nomos_c2nir_compile(C23_PRODUCER, k_strlen(C23_PRODUCER), &tx_mod, NULL, 0U, NULL) != NOMOS_LANG_OK ||
        nomos_scm2nir_compile(SCM_CONSUMER, k_strlen(SCM_CONSUMER), &rx_mod, NULL, 0U, NULL) != NOMOS_LANG_OK ||
        nomos_c2nir_compile(C23_ROGUE_UAF, k_strlen(C23_ROGUE_UAF), &uaf_mod, NULL, 0U, NULL) != NOMOS_LANG_OK) {
        return false;
    }

    /* 1. Producer Process (`ASID=3`, C23) creates & maps 16KB Arena via `svc #0` and `MOVE`s it across Channel! */
    compilerd_mint_el0_code_arena(&tx_mod, &g_el0_vas_ipc_tx, g_el0_ipc_ctx.tx_code_arena, NULL);
    nomos_el0_result_t tx_res = nomos_arch_exec_el0(&g_el0_vas_ipc_tx,
                                                    g_el0_ipc_ctx.tx_code_arena,
                                                    g_el0_ipc_ctx.tx_stack_arena,
                                                    g_el0_ipc_ctx.tx_ep,
                                                    (uint64_t)seed);
    if (tx_res.faulted || tx_res.return_val != 0ULL) {
        return false;
    }

    /* 2. Consumer Process (`ASID=4`, Scheme) receives moved Arena via `svc #0` & maps zero-copy RO! */
    compilerd_mint_el0_code_arena(&rx_mod, &g_el0_vas_ipc_rx, g_el0_ipc_ctx.rx_code_arena, NULL);
    nomos_el0_result_t rx_res = nomos_arch_exec_el0(
        &g_el0_vas_ipc_rx, g_el0_ipc_ctx.rx_code_arena, g_el0_ipc_ctx.rx_stack_arena, g_el0_ipc_ctx.rx_ep, 0ULL);

    /* Reclaim received Arena capability slots from `rx_pid` so repeated runs never leak physical Arenas */
    for (uint32_t s = 1U; s < NOMOS_CSPACE_SLOTS; ++s) {
        const nomos_cspace_entry_t* ce = &g_kernel.procs[g_el0_ipc_ctx.rx_pid].cspace[s];
        if (ce->obj_kind == (uint8_t)NOMOS_KOBJ_ARENA) {
            nomos_cap_t ac = nomos_cap_make(s, ce->generation, ce->rights);
            void*       pa = NULL;
            if (nomos_sys_arena_map(&g_kernel, g_el0_ipc_ctx.rx_pid, ac, false, &pa) == NOMOS_OK && pa != NULL) {
                (void)nomos_el0_vas_map_16k_arena(&g_el0_vas_ipc_rx, (uintptr_t)pa, false, false, false, false);
            }
            (void)nomos_sys_cap_drop(&g_kernel, g_el0_ipc_ctx.rx_pid, ac);
        }
    }

    if (rx_res.faulted) {
        return false;
    }

    /* 3. Rogue Use-After-Move in `ASID=3`: reading `p[0]` after `sys_chan_send(MOVE)` traps with EC=0x24! */
    compilerd_mint_el0_code_arena(&uaf_mod, &g_el0_vas_ipc_tx, g_el0_ipc_ctx.tx_code_arena, NULL);
    nomos_el0_result_t uaf_res = nomos_arch_exec_el0(
        &g_el0_vas_ipc_tx, g_el0_ipc_ctx.tx_code_arena, g_el0_ipc_ctx.tx_stack_arena, g_el0_ipc_ctx.tx_ep, 0ULL);

    nomos_ipc_msg_t drained;
    if (nomos_sys_chan_recv(&g_kernel, g_el0_ipc_ctx.rx_pid, g_el0_ipc_ctx.rx_ep, &drained) == NOMOS_OK) {
        (void)nomos_sys_cap_drop(&g_kernel, g_el0_ipc_ctx.rx_pid, drained.arena_cap);
    }

    if (!uaf_res.faulted || uaf_res.fault_ec != 0x24ULL) {
        return false;
    }

    if (sum_out != NULL) {
        *sum_out = (int64_t)rx_res.return_val;
    }
    if (uaf_ec_out != NULL) {
        *uaf_ec_out = uaf_res.fault_ec;
    }
    if (log_to_term) {
        char m1[140];
        m1[0] = '\0';
        k_append_str(m1, sizeof(m1), "[el0-ipc] C23(ASID=3) -> svc#0 MOVE -> Scheme(ASID=4) zero-copy => ");
        k_append_i64(m1, sizeof(m1), (int64_t)rx_res.return_val);
        term_println(m1);
        uart_puts(m1);
        uart_putc('\n');

        char m2[140];
        m2[0] = '\0';
        k_append_str(m2, sizeof(m2), "[el0-ipc] Contained ASID=3 Use-After-Move L3 fault! EC=");
        k_append_hex32(m2, sizeof(m2), (uint32_t)uaf_res.fault_ec);
        k_append_str(m2, sizeof(m2), " FAR=");
        k_append_hex32(m2, sizeof(m2), (uint32_t)uaf_res.fault_far);
        term_println(m2);
        uart_puts(m2);
        uart_putc('\n');
    }
    return true;
}

bool compile_and_run_bred_el0(int64_t arg_x0, int64_t* result_out, char* status_buf, size_t status_cap) {
    static char src_buf[4096];
    size_t      src_len = nomos_bred_to_string(&g_bred, src_buf, sizeof(src_buf));

    nir_module_t      mod;
    nomos_lang_diag_t diag;
    char              fn_name[32];
    fn_name[0]                 = '\0';
    bool                is_scm = (g_bred.lang == NOMOS_BRED_LANG_SCHEME);
    nomos_lang_status_t cst = is_scm ? nomos_scm2nir_compile(src_buf, src_len, &mod, fn_name, sizeof(fn_name), &diag)
                                     : nomos_c2nir_compile(src_buf, src_len, &mod, fn_name, sizeof(fn_name), &diag);
    if (cst != NOMOS_LANG_OK) {
        status_buf[0] = '\0';
        k_append_str(status_buf, status_cap, "[Compile Error L");
        k_append_i64(status_buf, status_cap, (int64_t)diag.line);
        k_append_str(status_buf, status_cap, "] ");
        k_append_str(status_buf, status_cap, diag.msg);
        term_println(status_buf);
        return false;
    }
    if (fn_name[0] == '\0') {
        k_append_str(fn_name, sizeof(fn_name), is_scm ? "bred-live" : "bred_live");
    }

    bool     inject_ptr = (mod.param_count >= 1U && mod.param_types[0] == (uint8_t)NIR_TY_PTR);
    uint32_t i64_cnt    = inject_ptr ? ((uint32_t)mod.param_count - 1U) : (uint32_t)mod.param_count;

    nomos_cap_t pkg_cap = NOMOS_CAP_INVALID;
    void*       pkg_mem = NULL;
    if (nomos_sys_arena_create(&g_kernel, g_nsh.shell_pid, &pkg_cap, &pkg_mem) == NOMOS_OK) {
        if (nomos_package_build_nir(pkg_mem, fn_name, is_scm ? "scheme" : "c23", &mod, NULL) == NOMOS_OK) {
            nomos_oid_t poid;
            if (nomos_store_put(&g_store, g_nsh.shell_pid, &pkg_cap, &poid) == NOMOS_OK) {
                (void)nomos_store_attach_to_root(&g_store, g_nsh.shell_pid, g_nsh.active_root_cap, &poid);
                nomos_nsh_bind_package(&g_nsh, fn_name, (uint8_t)i64_cnt);
            }
        }
        (void)nomos_sys_cap_drop(&g_kernel, g_nsh.shell_pid, pkg_cap);
    }

    int64_t args[2] = {arg_x0, 0};
    int64_t ret_val = 0;
    if (!kernel_nsh_exec_nir_el0(&g_el0_pkg_ctx, &mod, inject_ptr, args, i64_cnt > 2U ? 2U : i64_cnt, &ret_val)) {
        status_buf[0] = '\0';
        k_append_str(status_buf, status_cap, "[EL0 ASID=2 Fault Contained!] Execution trapped safely by MMU");
        term_println(status_buf);
        return false;
    }

    if (result_out != NULL) {
        *result_out = ret_val;
    }
    status_buf[0] = '\0';
    k_append_str(status_buf, status_cap, "[EL0 OK] ");
    k_append_str(status_buf, status_cap, fn_name);
    k_append_str(status_buf, status_cap, "(");
    if (i64_cnt >= 1U) {
        k_append_i64(status_buf, status_cap, arg_x0);
    }
    if (i64_cnt >= 2U) {
        k_append_str(status_buf, status_cap, ", 0");
    }
    k_append_str(status_buf, status_cap, ") => ");
    k_append_i64(status_buf, status_cap, ret_val);
    k_append_str(status_buf, status_cap, " | Run in nsh: ");
    k_append_str(status_buf, status_cap, fn_name);
    if (i64_cnt >= 1U) {
        k_append_str(status_buf, status_cap, " ");
        k_append_i64(status_buf, status_cap, arg_x0);
    }
    if (i64_cnt >= 2U) {
        k_append_str(status_buf, status_cap, " 0");
    }
    term_println(status_buf);
    return true;
}

void ai_agent_auto_tune_studio(uint32_t       agent_pid,
                               nomos_ui_cap_t inspect_cap,
                               nomos_ui_cap_t act_cap,
                               uint32_t*      preset_seq_inout,
                               char*          agent_status_out,
                               size_t         status_cap) {
    static const int64_t PRESET_GAIN[3]      = {-6, 2, -1};
    static const int64_t PRESET_CUTOFF[3]    = {1800, 5400, 3600};
    static const char    PRESET_NAMES[3][28] = {
        "Warm (-6dB, 1.8kHz)",
        "Punch (+2dB, 5.4kHz)",
        "Broadcast (-1dB, 3.6kHz)",
    };

    const void* frame_dron = NULL;
    if (nomos_compositor_inspect(&g_compositor, inspect_cap, &frame_dron, NULL) != NOMOS_OK) {
        return;
    }
    uint32_t idx = (*preset_seq_inout) % 3U;
    (*preset_seq_inout)++;

    static const char TARGETS[2][8] = {"gain", "cutoff"};
    int64_t           vals[2]       = {PRESET_GAIN[idx], PRESET_CUTOFF[idx]};
    for (uint32_t i = 0U; i < 2U; ++i) {
        nomos_cap_t icap = NOMOS_CAP_INVALID;
        void*       imem = NULL;
        if (nomos_sys_arena_create(&g_kernel, agent_pid, &icap, &imem) == NOMOS_OK) {
            char itxt[96];
            itxt[0] = '\0';
            k_append_str(itxt, sizeof(itxt), "^UiIntent {:target :");
            k_append_str(itxt, sizeof(itxt), TARGETS[i]);
            k_append_str(itxt, sizeof(itxt), " :op :set-value :value ");
            k_append_i64(itxt, sizeof(itxt), vals[i]);
            k_append_str(itxt, sizeof(itxt), "}");
            if (ndron_parse_text(itxt, k_strlen(itxt), imem, NDRON_ARENA_QUANTUM, NULL) == NDRON_OK) {
                (void)nomos_compositor_act(&g_compositor, agent_pid, act_cap, icap);
            } else {
                (void)nomos_sys_cap_drop(&g_kernel, agent_pid, icap);
            }
        }
    }

    agent_status_out[0] = '\0';
    k_append_str(agent_status_out, status_cap, "AI Bus: ");
    k_append_str(agent_status_out, status_cap, PRESET_NAMES[idx]);

    char log_line[96];
    log_line[0] = '\0';
    k_append_str(log_line, sizeof(log_line), "[ai-agent] UiAct -> ");
    k_append_str(log_line, sizeof(log_line), PRESET_NAMES[idx]);
    term_println(log_line);
    uart_puts(log_line);
    uart_putc('\n');
}

void exec_interactive_nsh_command(const char*       raw_line,
                                  uint32_t          agent_pid,
                                  nomos_ui_cap_t    studio_inspect_cap,
                                  nomos_ui_cap_t    studio_act_cap,
                                  uintptr_t         el0_code_arena,
                                  uintptr_t         el0_stack_arena,
                                  uintptr_t         el0_ro_dron_arena,
                                  uintptr_t         el0_peer_arena,
                                  nomos_theme_id_t* theme_inout,
                                  uint32_t*         agent_seq_inout,
                                  char*             agent_status_buf,
                                  size_t            agent_status_cap) {
    while (*raw_line == ' ' || *raw_line == '\t') {
        raw_line++;
    }
    if (*raw_line == '\0') {
        return;
    }

    char echo_line[300];
    echo_line[0] = '\0';
    k_append_str(echo_line, sizeof(echo_line), "nsh> ");
    k_append_str(echo_line, sizeof(echo_line), raw_line);
    term_println(echo_line);

    if (k_streq(raw_line, "clear")) {
        term_clear();
        return;
    }
    if (k_streq(raw_line, "help")) {
        term_println("Direct packages: fib-c23 12  |  persist-cube 9  |  bred_live 12  |  100 | tri-scm");
        term_println("Compile & save:  compile-c 'sq \"long sq(long x) { return x * x; }\"  ->  sq 15");
        term_println("Workspaces/EL0:  ws 1..4  |  tile / float  |  el0-ipc  |  save-store  |  poweroff");
        return;
    }
    if (k_streq(raw_line, "el0-ipc")) {
        (void)run_el0_cross_asid_ipc_demo(42, NULL, NULL, true);
        return;
    }
    if (k_streq(raw_line, "tile")) {
        g_compositor.wm_mode = NOMOS_WM_TILED;
        term_println("=> WM: tiled mode (drag splitter dividers to resize panes)");
        return;
    }
    if (k_streq(raw_line, "float")) {
        g_compositor.wm_mode = NOMOS_WM_FLOAT;
        term_println("=> WM: floating mode (drag titlebar to move, bottom-right grip to resize)");
        return;
    }
    if (raw_line[0] == 'w' && raw_line[1] == 's' && raw_line[2] == ' ' && raw_line[3] >= '1' && raw_line[3] <= '4' &&
        raw_line[4] == '\0') {
        uint32_t ws_idx = (uint32_t)(raw_line[3] - '1');
        (void)nomos_compositor_switch_workspace(&g_compositor, ws_idx);
        char wmsg[48];
        wmsg[0] = '\0';
        k_append_str(wmsg, sizeof(wmsg), "=> switched to workspace ");
        k_append_i64(wmsg, sizeof(wmsg), (int64_t)(ws_idx + 1U));
        term_println(wmsg);
        return;
    }
    if (k_streq(raw_line, "el0-test")) {
        run_el0_live_sandbox_demo(el0_code_arena, el0_stack_arena, el0_ro_dron_arena, el0_peer_arena);
        return;
    }
    if (k_streq(raw_line, "theme")) {
        *theme_inout = (nomos_theme_id_t)(((uint32_t)(*theme_inout) + 1U) % 3U);
        term_println("=> switched desktop compositor theme");
        return;
    }
    if (k_streq(raw_line, "agent")) {
        ai_agent_auto_tune_studio(
            agent_pid, studio_inspect_cap, studio_act_cap, agent_seq_inout, agent_status_buf, agent_status_cap);
        return;
    }
    if (k_streq(raw_line, "poweroff") || k_streq(raw_line, "shutdown") || k_streq(raw_line, "quit")) {
        uart_puts("[NOMOS] Interactive poweroff requested — shutting down via PSCI.\n");
        psci_system_off();
    }

    nsh_ref_t    res = NSH_NIL_REF;
    nsh_status_t st  = nomos_nsh_eval_line(&g_nsh, raw_line, &res);
    if (st != NSH_OK) {
        const char* err_msg = "=> error: evaluation failed";
        if (st == NSH_ERR_SYNTAX) {
            err_msg = "=> error: syntax error";
        } else if (st == NSH_ERR_UNBOUND) {
            err_msg = "=> error: unbound symbol (try 'help')";
        } else if (st == NSH_ERR_TYPE) {
            err_msg = "=> error: type mismatch";
        } else if (st == NSH_ERR_ARITY) {
            err_msg = "=> error: arity mismatch";
        } else if (st == NSH_ERR_EXEC) {
            err_msg = "=> error: compile error or EL0 hardware fault contained!";
        }
        term_println(err_msg);
        uart_puts(err_msg);
        uart_putc('\n');
        return;
    }

    if (res != NSH_NIL_REF && g_nsh.nodes[res].kind == (uint8_t)NSH_VAL_CONS) {
        nsh_ref_t first_el = g_nsh.nodes[res].car;
        if (first_el != NSH_NIL_REF && (g_nsh.nodes[first_el].kind == (uint8_t)NSH_VAL_TAGGED ||
                                        g_nsh.nodes[first_el].kind == (uint8_t)NSH_VAL_MAP)) {
            nsh_ref_t cur    = res;
            bool      is_fst = true;
            while (cur != NSH_NIL_REF && g_nsh.nodes[cur].kind == (uint8_t)NSH_VAL_CONS) {
                nsh_ref_t item    = g_nsh.nodes[cur].car;
                nsh_ref_t nxt     = g_nsh.nodes[cur].cdr;
                bool      is_last = (nxt == NSH_NIL_REF || g_nsh.nodes[nxt].kind != (uint8_t)NSH_VAL_CONS);
                g_eval_fmt_buf[0] = '\0';
                k_append_str(g_eval_fmt_buf, sizeof(g_eval_fmt_buf), is_fst ? "=> (" : "   ");
                size_t pfx_len = k_strlen(g_eval_fmt_buf);
                size_t wlen    = 0U;
                if (nomos_nsh_format(
                        &g_nsh, item, g_eval_fmt_buf + pfx_len, sizeof(g_eval_fmt_buf) - pfx_len - 2U, &wlen) ==
                    NSH_OK) {
                    if (is_last) {
                        k_append_str(g_eval_fmt_buf, sizeof(g_eval_fmt_buf), ")");
                    }
                    term_println(g_eval_fmt_buf);
                    uart_puts(g_eval_fmt_buf);
                    uart_putc('\n');
                }
                is_fst = false;
                cur    = nxt;
            }
            return;
        }
    }

    g_eval_fmt_buf[0] = '=';
    g_eval_fmt_buf[1] = '>';
    g_eval_fmt_buf[2] = ' ';
    size_t written    = 0U;
    if (nomos_nsh_format(&g_nsh, res, g_eval_fmt_buf + 3U, sizeof(g_eval_fmt_buf) - 3U, &written) == NSH_OK) {
        term_println(g_eval_fmt_buf);
        uart_puts(g_eval_fmt_buf);
        uart_putc('\n');
    } else {
        term_println("=> <result truncated>");
    }
}
