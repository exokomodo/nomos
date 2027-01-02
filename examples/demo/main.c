#include <nomos/aot_arm64.h>
#include <nomos/ipc.h>
#include <nomos/ndron.h>
#include <nomos/nir.h>
#include <stdio.h>
#include <string.h>

static uint8_t g_demo_slabs[16U * NDRON_ARENA_QUANTUM] __attribute__((aligned(NDRON_ARENA_QUANTUM)));

int main(void) {
    nomos_kernel_t kernel;
    uint32_t       init_pid = 0U;
    nomos_kernel_init(&kernel, g_demo_slabs, 16U, &init_pid);

    uint32_t app_pid   = 0U;
    uint32_t comp_pid  = 0U;
    uint32_t agent_pid = 0U;
    nomos_sys_spawn(&kernel, init_pid, "studio-app", NOMOS_CAP_INVALID, NOMOS_XFER_MOVE, &app_pid, NULL, NULL);
    nomos_sys_spawn(&kernel, init_pid, "compositor", NOMOS_CAP_INVALID, NOMOS_XFER_MOVE, &comp_pid, NULL, NULL);
    nomos_sys_spawn(&kernel, init_pid, "ai-agent", NOMOS_CAP_INVALID, NOMOS_XFER_MOVE, &agent_pid, NULL, NULL);

    nomos_cap_t ui_w       = NOMOS_CAP_INVALID;
    nomos_cap_t ui_r_app   = NOMOS_CAP_INVALID;
    nomos_cap_t ui_r_comp  = NOMOS_CAP_INVALID;
    nomos_cap_t ui_r_agent = NOMOS_CAP_INVALID;
    nomos_sys_slot_create(&kernel, app_pid, &ui_w, &ui_r_app);
    nomos_sys_slot_share_reader(&kernel, app_pid, ui_r_app, comp_pid, &ui_r_comp);
    nomos_sys_slot_share_reader(&kernel, app_pid, ui_r_app, agent_pid, &ui_r_agent);

    void* stage = NULL;
    nomos_sys_slot_staging_ptr(&kernel, app_pid, ui_w, &stage);
    const char* ui_dron     = "^UiFrame {:window \"Signal Studio\" :widgets ("
                              "  ^Button {:id :export :label \"Export Mix\"}"
                              "  ^Slider {:id :gain :value -6}"
                              ")}";
    uint32_t    arena_bytes = 0U;
    ndron_parse_text(ui_dron, strlen(ui_dron), stage, NDRON_ARENA_QUANTUM, &arena_bytes);

    uint64_t gen = 0ULL;
    nomos_sys_slot_publish(&kernel, app_pid, ui_w, &gen);

    const void* agent_view = NULL;
    nomos_sys_slot_read_latest(&kernel, agent_pid, ui_r_agent, &agent_view, &gen);

    char pretty[512];
    ndron_format_text(agent_view, pretty, sizeof(pretty), NULL);
    printf("[Nomos Demo] Agent inspected PublishSlot gen=%llu (%u B zero-parse DRON v2):\n  %s\n",
           (unsigned long long)gen,
           arena_bytes,
           pretty);

    return 0;
}
