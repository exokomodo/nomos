#include <nomos/ipc.h>
#include <nomos/ndron.h>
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

static uint8_t g_test_slabs[24U * NDRON_ARENA_QUANTUM] __attribute__((aligned(NDRON_ARENA_QUANTUM)));

int main(void) {
    nomos_kernel_t k;
    uint32_t       init_pid = 0U;
    CHECK(nomos_kernel_init(&k, g_test_slabs, 24U, &init_pid) == NOMOS_OK);
    CHECK(init_pid == 1U);

    /* 1. Capability attenuation cannot escalate privileges */
    nomos_cap_t a0     = NOMOS_CAP_INVALID;
    void*       a0_ptr = NULL;
    CHECK(nomos_sys_arena_create(&k, init_pid, &a0, &a0_ptr) == NOMOS_OK);
    nomos_cap_t ro_a0 = NOMOS_CAP_INVALID;
    CHECK(nomos_sys_cap_derive(&k, init_pid, a0, NOMOS_RIGHT_READ, &ro_a0) == NOMOS_OK);

    void* tmp_ptr = NULL;
    CHECK(nomos_sys_arena_map(&k, init_pid, ro_a0, false, &tmp_ptr) == NOMOS_OK);
    CHECK(nomos_sys_arena_map(&k, init_pid, ro_a0, true, &tmp_ptr) == NOMOS_ERR_CAP_RIGHTS);
    nomos_cap_t escalated = NOMOS_CAP_INVALID;
    CHECK(nomos_sys_cap_derive(&k, init_pid, ro_a0, NOMOS_RIGHT_WRITE, &escalated) == NOMOS_ERR_CAP_RIGHTS);

    /* 2. Spawn two isolated peers via nomos_sys_spawn (no fork!) and test deadlock-free MOVE */
    uint32_t pid_a = 0U;
    uint32_t pid_b = 0U;
    CHECK(nomos_sys_spawn(&k, init_pid, "proc-a", NOMOS_CAP_INVALID, NOMOS_XFER_MOVE, &pid_a, NULL, NULL) == NOMOS_OK);
    CHECK(nomos_sys_spawn(&k, init_pid, "proc-b", NOMOS_CAP_INVALID, NOMOS_XFER_MOVE, &pid_b, NULL, NULL) == NOMOS_OK);

    nomos_cap_t ch0 = NOMOS_CAP_INVALID;
    nomos_cap_t ch1 = NOMOS_CAP_INVALID;
    CHECK(nomos_sys_chan_create(&k, init_pid, 4U, &ch0, &ch1) == NOMOS_OK);
    nomos_cap_t ep_a = NOMOS_CAP_INVALID;
    nomos_cap_t ep_b = NOMOS_CAP_INVALID;
    CHECK(nomos_sys_chan_grant_ep(&k, init_pid, ch0, pid_a, &ep_a) == NOMOS_OK);
    CHECK(nomos_sys_chan_grant_ep(&k, init_pid, ch1, pid_b, &ep_b) == NOMOS_OK);

    nomos_cap_t msg_ab = NOMOS_CAP_INVALID;
    void*       ptr_ab = NULL;
    CHECK(nomos_sys_arena_create(&k, pid_a, &msg_ab, &ptr_ab) == NOMOS_OK);
    CHECK(ndron_parse_text("{:from a :seq 1}", 16U, ptr_ab, NDRON_ARENA_QUANTUM, NULL) == NDRON_OK);

    nomos_cap_t msg_ba = NOMOS_CAP_INVALID;
    void*       ptr_ba = NULL;
    CHECK(nomos_sys_arena_create(&k, pid_b, &msg_ba, &ptr_ba) == NOMOS_OK);
    CHECK(ndron_parse_text("{:from b :seq 2}", 16U, ptr_ba, NDRON_ARENA_QUANTUM, NULL) == NDRON_OK);

    /* Both sides send BEFORE either receives -> zero rendezvous deadlock! */
    CHECK(nomos_sys_chan_send(&k, pid_a, ep_a, msg_ab, NOMOS_XFER_MOVE, NULL, 0U) == NOMOS_OK);
    CHECK(nomos_sys_chan_send(&k, pid_b, ep_b, msg_ba, NOMOS_XFER_MOVE, NULL, 0U) == NOMOS_OK);

    /* Both moved sender handles are immediately revoked */
    CHECK(nomos_sys_arena_map(&k, pid_a, msg_ab, false, &tmp_ptr) == NOMOS_ERR_CAP_INVALID);
    CHECK(nomos_sys_arena_map(&k, pid_b, msg_ba, false, &tmp_ptr) == NOMOS_ERR_CAP_INVALID);

    nomos_ipc_msg_t rx_a;
    nomos_ipc_msg_t rx_b;
    CHECK(nomos_sys_chan_recv(&k, pid_a, ep_a, &rx_a) == NOMOS_OK);
    CHECK(nomos_sys_chan_recv(&k, pid_b, ep_b, &rx_b) == NOMOS_OK);
    CHECK(ndron_map_get_kw(rx_a.arena_ro_ptr, ndron_root(rx_a.arena_ro_ptr), ":seq")->as.i64 == 2);
    CHECK(ndron_map_get_kw(rx_b.arena_ro_ptr, ndron_root(rx_b.arena_ro_ptr), ":seq")->as.i64 == 1);

    /* 3. Seal & Share: exact same physical 16 KB RAM shared RO across processes */
    CHECK(nomos_sys_arena_seal(&k, pid_a, &rx_a.arena_cap) == NOMOS_OK);
    CHECK((ndron_header(rx_a.arena_ro_ptr)->flags & NDRON_FLAG_SEALED) != 0U);
    CHECK(nomos_sys_chan_send(&k, pid_a, ep_a, rx_a.arena_cap, NOMOS_XFER_SHARE, NULL, 0U) == NOMOS_OK);
    nomos_ipc_msg_t shared_rx;
    CHECK(nomos_sys_chan_recv(&k, pid_b, ep_b, &shared_rx) == NOMOS_OK);
    CHECK(shared_rx.arena_ro_ptr == rx_a.arena_ro_ptr);
    CHECK(shared_rx.arena_rw_ptr == NULL);

    /* 4. Triple-buffered PublishSlot (1 Writer Cap -> Compositor + AI Agent Reader Caps) */
    uint32_t agent_pid = 0U;
    CHECK(nomos_sys_spawn(&k, init_pid, "ai-agent", NOMOS_CAP_INVALID, NOMOS_XFER_MOVE, &agent_pid, NULL, NULL) ==
          NOMOS_OK);

    nomos_cap_t ui_w   = NOMOS_CAP_INVALID;
    nomos_cap_t ui_r_a = NOMOS_CAP_INVALID;
    CHECK(nomos_sys_slot_create(&k, pid_a, &ui_w, &ui_r_a) == NOMOS_OK);

    nomos_cap_t ui_r_comp  = NOMOS_CAP_INVALID;
    nomos_cap_t ui_r_agent = NOMOS_CAP_INVALID;
    CHECK(nomos_sys_slot_share_reader(&k, pid_a, ui_r_a, pid_b, &ui_r_comp) == NOMOS_OK);
    CHECK(nomos_sys_slot_share_reader(&k, pid_a, ui_r_a, agent_pid, &ui_r_agent) == NOMOS_OK);

    for (int frame = 1; frame <= 4; ++frame) {
        void* stage = NULL;
        CHECK(nomos_sys_slot_staging_ptr(&k, pid_a, ui_w, &stage) == NOMOS_OK);
        char dron_txt[128];
        int  n = snprintf(dron_txt, sizeof(dron_txt), "^UiFrame {:id :save :role :button :frame %d}", frame);
        CHECK(ndron_parse_text(dron_txt, (size_t)n, stage, NDRON_ARENA_QUANTUM, NULL) == NDRON_OK);
        uint64_t gen = 0ULL;
        CHECK(nomos_sys_slot_publish(&k, pid_a, ui_w, &gen) == NOMOS_OK);
        CHECK(gen == (uint64_t)frame);

        const void* comp_snap  = NULL;
        const void* agent_snap = NULL;
        uint64_t    agent_gen  = 0ULL;
        CHECK(nomos_sys_slot_read_latest(&k, pid_b, ui_r_comp, &comp_snap, NULL) == NOMOS_OK);
        CHECK(nomos_sys_slot_read_latest(&k, agent_pid, ui_r_agent, &agent_snap, &agent_gen) == NOMOS_OK);
        CHECK(comp_snap == agent_snap && agent_gen == (uint64_t)frame);
        const ndron_val_t* f_map = ndron_tagged_inner(ndron_root(agent_snap));
        CHECK(ndron_map_get_kw(agent_snap, f_map, ":frame")->as.i64 == frame);
    }

    /* 5. PodRing enforces POD-only law */
    nomos_cap_t ring_w = NOMOS_CAP_INVALID;
    nomos_cap_t ring_r = NOMOS_CAP_INVALID;
    CHECK(nomos_sys_pod_ring_create(&k, pid_a, &ring_w, &ring_r) == NOMOS_OK);

    const void* non_pod_ui = NULL;
    CHECK(nomos_sys_slot_read_latest(&k, pid_a, ui_r_a, &non_pod_ui, NULL) == NOMOS_OK);
    CHECK(nomos_sys_pod_ring_push_dron(&k, pid_a, ring_w, non_pod_ui, NULL) == NOMOS_ERR_NOT_POD);

    uint8_t pod_sample[128] __attribute__((aligned(8)));
    CHECK(ndron_parse_text("0.75", 4U, pod_sample, sizeof(pod_sample), NULL) == NDRON_OK);
    uint64_t pseq = 0ULL;
    CHECK(nomos_sys_pod_ring_push_dron(&k, pid_a, ring_w, pod_sample, &pseq) == NOMOS_OK);
    CHECK(pseq == 1ULL);

    const void* pod_out = NULL;
    CHECK(nomos_sys_pod_ring_read_latest(&k, pid_a, ring_r, &pod_out, &pseq) == NOMOS_OK);
    CHECK(ndron_root(pod_out)->as.f64 > 0.74 && ndron_root(pod_out)->as.f64 < 0.76);

    printf("All Nomos CSpace capability & four-mode Arena IPC tests passed.\n");
    return 0;
}
