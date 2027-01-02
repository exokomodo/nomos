#include <nomos/ui.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(cond)                                                                  \
    do {                                                                             \
        if (!(cond)) {                                                               \
            fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #cond); \
            exit(1);                                                                 \
        }                                                                            \
    } while (0)

static uint8_t g_m5_slabs[24U * NDRON_ARENA_QUANTUM] __attribute__((aligned(NDRON_ARENA_QUANTUM)));

/* Minimal valid SPIR-V 1.3 vertex/compute shader module header + OpCapability + OpMemoryModel + OpEntryPoint */
static const uint32_t VALID_SPIRV[] = {
    0x07230203U, /* Magic */
    0x00010300U, /* Version 1.3 */
    0x00000000U, /* Generator */
    0x00000008U, /* Bound = 8 */
    0x00000000U, /* Schema = 0 */
    (2U << 16U) | 17U,
    1U, /* OpCapability Shader */
    (3U << 16U) | 14U,
    0U,
    1U, /* OpMemoryModel Logical GLSL450 */
    (4U << 16U) | 15U,
    5U,
    1U,
    0x6E69616DU, /* OpEntryPoint GLCompute %1 "main" */
};

int main(void) {
    /* 1. SPIR-V verifier accepts valid SPIR-V 1.3 and rejects malformed/forged GPU blobs */
    CHECK(nomos_spirv_verify(VALID_SPIRV, sizeof(VALID_SPIRV) / sizeof(uint32_t)));
    uint32_t bad_spirv[8] = {0xDEADBEEFU, 0x00010300U, 0, 8, 0, (2U << 16U) | 17U, 1U, 0};
    CHECK(!nomos_spirv_verify(bad_spirv, 8U));

    /* 2. End-to-end App -> PublishSlot ^UiFrame -> Compositor -> AI Agent UiInspect & UiAct! */
    nomos_kernel_t k;
    uint32_t       init_pid = 0U;
    CHECK(nomos_kernel_init(&k, g_m5_slabs, 24U, &init_pid) == NOMOS_OK);

    uint32_t comp_pid  = 0U;
    uint32_t app_pid   = 0U;
    uint32_t agent_pid = 0U;
    CHECK(nomos_sys_spawn(&k, init_pid, "compositor", NOMOS_CAP_INVALID, NOMOS_XFER_MOVE, &comp_pid, NULL, NULL) ==
          NOMOS_OK);
    CHECK(nomos_sys_spawn(&k, init_pid, "studio-app", NOMOS_CAP_INVALID, NOMOS_XFER_MOVE, &app_pid, NULL, NULL) ==
          NOMOS_OK);
    CHECK(nomos_sys_spawn(&k, init_pid, "ai-agent", NOMOS_CAP_INVALID, NOMOS_XFER_MOVE, &agent_pid, NULL, NULL) ==
          NOMOS_OK);

    nomos_cap_t slot_w      = NOMOS_CAP_INVALID;
    nomos_cap_t slot_r_app  = NOMOS_CAP_INVALID;
    nomos_cap_t slot_r_comp = NOMOS_CAP_INVALID;
    CHECK(nomos_sys_slot_create(&k, app_pid, &slot_w, &slot_r_app) == NOMOS_OK);
    CHECK(nomos_sys_slot_share_reader(&k, app_pid, slot_r_app, comp_pid, &slot_r_comp) == NOMOS_OK);

    nomos_cap_t ev_comp_send = NOMOS_CAP_INVALID;
    nomos_cap_t ev_comp_b    = NOMOS_CAP_INVALID;
    nomos_cap_t ev_app_recv  = NOMOS_CAP_INVALID;
    CHECK(nomos_sys_chan_create(&k, comp_pid, 8U, &ev_comp_send, &ev_comp_b) == NOMOS_OK);
    CHECK(nomos_sys_chan_grant_ep(&k, comp_pid, ev_comp_b, app_pid, &ev_app_recv) == NOMOS_OK);

    nomos_compositor_t comp;
    nomos_compositor_init(&comp, &k, comp_pid);

    nomos_ui_cap_t agent_inspect_cap = 0ULL;
    nomos_ui_cap_t agent_act_cap     = 0ULL;
    CHECK(nomos_compositor_register_window(
              &comp, app_pid, slot_r_comp, ev_comp_send, &agent_inspect_cap, &agent_act_cap) == NOMOS_OK);

    /* App renders Frame 1 in immediate mode */
    nomos_ui_client_t ui;
    nomos_ui_client_init(&ui, &k, app_pid, slot_w, ev_app_recv);
    int64_t gain_db = -18;

    nomos_ui_begin(&ui, "Signal Studio", 16, 16, 200, 180);
    CHECK(!nomos_ui_button(&ui, ":export", "Export Mix"));
    CHECK(!nomos_ui_slider(&ui, ":gain", "Gain (dB)", &gain_db, -60, 6));
    nomos_ui_text_editor(&ui, ":notes", 0U, 42);
    CHECK(nomos_ui_canvas_spirv(&ui, ":spectrum", 184, 40, VALID_SPIRV, sizeof(VALID_SPIRV) / 4U, 0xFF2060A0U) ==
          NOMOS_OK);
    uint64_t fgen = 0ULL;
    CHECK(nomos_ui_end(&ui, &fgen) == NOMOS_OK && fgen == 1ULL);

    /* AI Agent inspects live ^UiFrame semantic DRON v2 tree with zero screen-scraping */
    const void* inspected_dron = NULL;
    uint64_t    seen_gen       = 0ULL;
    CHECK(nomos_compositor_inspect(&comp, agent_inspect_cap, &inspected_dron, &seen_gen) == NOMOS_OK);
    CHECK(seen_gen == 1ULL);
    const ndron_val_t* widgets =
        ndron_map_get_kw(inspected_dron, ndron_tagged_inner(ndron_root(inspected_dron)), ":widgets");
    CHECK(widgets != NULL && widgets->sym_or_len == 4U);

    /* Inspect-only capability CANNOT dispatch UiAct actions! */
    nomos_cap_t intent1_cap = NOMOS_CAP_INVALID;
    void*       intent1_mem = NULL;
    CHECK(nomos_sys_arena_create(&k, agent_pid, &intent1_cap, &intent1_mem) == NOMOS_OK);
    const char* set_gain_txt = "^UiIntent {:target :gain :op :set-value :value -3}";
    CHECK(ndron_parse_text(set_gain_txt, strlen(set_gain_txt), intent1_mem, NDRON_ARENA_QUANTUM, NULL) == NDRON_OK);
    CHECK(nomos_compositor_act(&comp, agent_pid, agent_inspect_cap, intent1_cap) == NOMOS_ERR_CAP_RIGHTS);

    /* Full `agent_act_cap` dispatches `:set-value -3` and `:invoke :export` cleanly! */
    CHECK(nomos_compositor_act(&comp, agent_pid, agent_act_cap, intent1_cap) == NOMOS_OK);

    nomos_cap_t intent2_cap = NOMOS_CAP_INVALID;
    void*       intent2_mem = NULL;
    CHECK(nomos_sys_arena_create(&k, agent_pid, &intent2_cap, &intent2_mem) == NOMOS_OK);
    const char* click_txt = "^UiIntent {:target :export :op :invoke}";
    CHECK(ndron_parse_text(click_txt, strlen(click_txt), intent2_mem, NDRON_ARENA_QUANTUM, NULL) == NDRON_OK);
    CHECK(nomos_compositor_act(&comp, agent_pid, agent_act_cap, intent2_cap) == NOMOS_OK);

    /* App ticks Frame 2: immediate-mode widgets react deterministically to AI Agent intents! */
    nomos_ui_begin(&ui, "Signal Studio", 16, 16, 200, 180);
    bool export_clicked = nomos_ui_button(&ui, ":export", "Export Mix");
    bool gain_changed   = nomos_ui_slider(&ui, ":gain", "Gain (dB)", &gain_db, -60, 6);
    CHECK(export_clicked);
    CHECK(gain_changed && gain_db == -3);
    CHECK(nomos_ui_end(&ui, &fgen) == NOMOS_OK && fgen == 2ULL);

    /* Compositor rasterizes RGBA8888 desktop + window + widgets */
    uint32_t fb[240 * 220];
    uint32_t drawn = 0U;
    CHECK(nomos_compositor_render_rgba(&comp, NOMOS_THEME_PAPER, fb, 240U, 220U, &drawn) == NOMOS_OK);
    CHECK(drawn == 2U);
    CHECK(fb[0] == nomos_ui_get_theme(NOMOS_THEME_PAPER).desktop_bg);
    CHECK(fb[20 * 240 + 20] == nomos_ui_get_theme(NOMOS_THEME_PAPER).header_bg);

    printf("All M5 semantic compositor, SPIR-V ^Canvas, and AI Agent UiInspect/UiAct tests passed.\n");
    return 0;
}
