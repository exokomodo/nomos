#include <nomos/aot_arm64.h>
#include <nomos/virtio_nir.h>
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

static uint8_t g_mock_blk_sector7[512];

static int64_t mock_blk_notify_fn(uintptr_t mmio_base, int64_t qidx) {
    uint32_t* regs                      = (uint32_t*)mmio_base;
    regs[VIRTIO_MMIO_QUEUE_NOTIFY / 4U] = (uint32_t)qidx;
    uintptr_t dpa = ((uint64_t)regs[VIRTIO_MMIO_QUEUE_DESC_HIGH / 4U] << 32U) | regs[VIRTIO_MMIO_QUEUE_DESC_LOW / 4U];
    uintptr_t upa = ((uint64_t)regs[VIRTIO_MMIO_QUEUE_USED_HIGH / 4U] << 32U) | regs[VIRTIO_MMIO_QUEUE_USED_LOW / 4U];
    const virtq_desc_t*         desc = (const virtq_desc_t*)(uintptr_t)dpa;
    virtq_used_t*               used = (virtq_used_t*)(uintptr_t)upa;
    const virtio_blk_req_hdr_t* hdr  = (const virtio_blk_req_hdr_t*)(uintptr_t)desc[0].addr;
    uint8_t*                    buf  = (uint8_t*)(uintptr_t)desc[1].addr;
    uint8_t*                    st   = (uint8_t*)(uintptr_t)desc[2].addr;
    if (hdr->sector == 7ULL && hdr->type == VIRTIO_BLK_T_OUT && (desc[1].flags & VIRTQ_DESC_F_WRITE) == 0U) {
        memcpy(g_mock_blk_sector7, buf, 512U);
        *st = 0U;
    } else if (hdr->sector == 7ULL && hdr->type == VIRTIO_BLK_T_IN && (desc[1].flags & VIRTQ_DESC_F_WRITE) != 0U) {
        memcpy(buf, g_mock_blk_sector7, 512U);
        *st = 0U;
    } else {
        *st = 1U;
    }
    used->ring[0].id                        = 0U;
    used->ring[0].len                       = 513U;
    used->idx                               = 1U;
    regs[VIRTIO_MMIO_INTERRUPT_STATUS / 4U] = 1U;
    return 1;
}

static int64_t mock_notify_fn(uintptr_t mmio_base, int64_t qidx) {
    uint32_t* regs                      = (uint32_t*)mmio_base;
    regs[VIRTIO_MMIO_QUEUE_NOTIFY / 4U] = (uint32_t)qidx;
    return (int64_t)regs[VIRTIO_MMIO_INTERRUPT_STATUS / 4U];
}

int main(void) {
    nir_module_t probe_ir;
    nir_module_t notify_ir;
    CHECK(nomos_build_virtio_probe_nir(&probe_ir) == NIR_OK);
    CHECK(nomos_build_virtio_notify_nir(&notify_ir) == NIR_OK);

    /* Ensure .nir driver packages round-trip through binary wire serialization */
    uint8_t wire[4096];
    size_t  wire_len = 0U;
    CHECK(nir_serialize(&probe_ir, wire, sizeof(wire), &wire_len) == NIR_OK);

    nir_module_t decoded_probe;
    CHECK(nir_deserialize(wire, wire_len, &decoded_probe) == NIR_OK);

    /* Verify ARM64 AOT compilation succeeds on every host architecture */
    uint8_t arm64_code[4096];
    size_t  code_bytes = 0U;
    CHECK(nomos_aot_compile_arm64(&decoded_probe, arm64_code, sizeof(arm64_code), &code_bytes) == NOMOS_AOT_OK);
    CHECK(code_bytes > 0U && (code_bytes % 4U) == 0U);

    /* Verify M7 VirtIO-Input eventq driver & US-QWERTY / Tablet HID translator on all hosts */
    uint8_t  input_dma[16384] __attribute__((aligned(4096)));
    uint32_t input_mmio[64];
    memset(input_mmio, 0, sizeof(input_mmio));
    input_mmio[VIRTIO_MMIO_QUEUE_NUM_MAX / 4U] = 64U;

    nomos_virtio_input_dev_t idev;
    CHECK(nomos_virtio_input_init(&idev, (uintptr_t)input_mmio, 2U, input_dma, mock_notify_fn));
    CHECK(idev.qsize == 64U);

    /* Simulate QEMU posting a tablet move + left click + Shift+'9' ('(') + 'p' + 's' + ')' + Enter */
    virtio_input_event_t* ev_ring  = (virtio_input_event_t*)(void*)(input_dma + 0x2000U);
    uint16_t*             used_idx = (uint16_t*)(void*)(input_dma + 0x1002U);
    virtq_used_elem_t*    used_el  = (virtq_used_elem_t*)(void*)(input_dma + 0x1004U);

    ev_ring[0] = (virtio_input_event_t){NOMOS_EV_ABS, NOMOS_ABS_X, 16384U};
    ev_ring[1] = (virtio_input_event_t){NOMOS_EV_ABS, NOMOS_ABS_Y, 8192U};
    ev_ring[2] = (virtio_input_event_t){NOMOS_EV_KEY, NOMOS_BTN_LEFT, 1U};
    ev_ring[3] = (virtio_input_event_t){NOMOS_EV_KEY, 42U /* LEFTSHIFT */, 1U};
    ev_ring[4] = (virtio_input_event_t){NOMOS_EV_KEY, 10U /* '9' -> '(' */, 1U};
    ev_ring[5] = (virtio_input_event_t){NOMOS_EV_KEY, 42U /* LEFTSHIFT */, 0U};
    ev_ring[6] = (virtio_input_event_t){NOMOS_EV_KEY, 25U /* 'p' */, 1U};
    ev_ring[7] = (virtio_input_event_t){NOMOS_EV_KEY, 31U /* 's' */, 1U};
    ev_ring[8] = (virtio_input_event_t){NOMOS_EV_KEY, 28U /* ENTER */, 1U};
    for (uint32_t i = 0U; i < 9U; ++i) {
        used_el[i].id  = i;
        used_el[i].len = sizeof(virtio_input_event_t);
    }
    *used_idx = 9U;

    nomos_hid_state_t hid;
    nomos_hid_init(&hid, 800, 600);
    nomos_hid_begin_frame(&hid);

    virtio_input_event_t polled;
    uint32_t             cnt = 0U;
    while (nomos_virtio_input_poll(&idev, &polled)) {
        nomos_hid_process_event(&hid, &polled);
        cnt++;
    }
    CHECK(cnt == 9U);
    CHECK(hid.cursor_x >= 399 && hid.cursor_x <= 400);
    CHECK(hid.cursor_y >= 149 && hid.cursor_y <= 150);
    CHECK(hid.left_down && hid.left_just_pressed);

    char out_chars[8] = {0};
    for (int i = 0; i < 4; ++i) {
        CHECK(nomos_hid_pop_char(&hid, &out_chars[i]));
    }
    CHECK(strcmp(out_chars, "(ps\n") == 0);

    /* Verify M11 `nomos_virtio_blk_write_sector` (VIRTIO_BLK_T_OUT) + `read_sector` round-trip */
    uint8_t  blk_dma[16384] __attribute__((aligned(4096)));
    uint32_t blk_mmio[64];
    memset(blk_mmio, 0, sizeof(blk_mmio));
    blk_mmio[VIRTIO_MMIO_QUEUE_NUM_MAX / 4U] = 16U;

    uint8_t tx_sector[512];
    uint8_t rx_sector[512];
    for (size_t i = 0U; i < 512U; ++i) {
        tx_sector[i] = (uint8_t)((i * 37U + 11U) & 0xFFU);
    }
    memset(rx_sector, 0, sizeof(rx_sector));
    CHECK(nomos_virtio_blk_write_sector((uintptr_t)blk_mmio, 2U, blk_dma, 7ULL, tx_sector, mock_blk_notify_fn));
    CHECK(nomos_virtio_blk_read_sector((uintptr_t)blk_mmio, 2U, blk_dma, 7ULL, rx_sector, mock_blk_notify_fn));
    CHECK(memcmp(tx_sector, rx_sector, 512U) == 0);

#if defined(__aarch64__)
    /* Execute AOT-compiled .nir VirtIO probe against simulated MMIO register banks */
    nomos_code_arena_t probe_arena;
    nomos_code_arena_t notify_arena;
    CHECK(nomos_aot_mint_wx_arm64(&decoded_probe, &probe_arena) == NOMOS_AOT_OK);
    CHECK(nomos_aot_mint_wx_arm64(&notify_ir, &notify_arena) == NOMOS_AOT_OK);

    nomos_virtio_probe_fn_t  probe_fn  = (nomos_virtio_probe_fn_t)probe_arena.rx_base;
    nomos_virtio_notify_fn_t notify_fn = (nomos_virtio_notify_fn_t)notify_arena.rx_base;

    uint32_t mmio_regs[64];
    memset(mmio_regs, 0, sizeof(mmio_regs));

    /* Empty/non-VirtIO slot returns 0 */
    CHECK(probe_fn((uintptr_t)mmio_regs) == 0);

    /* Populated VirtIO-Blk v2 slot returns (2 << 16) | VIRTIO_DEV_BLK and sets ACK|DRIVER (3) */
    mmio_regs[VIRTIO_MMIO_MAGIC_VALUE / 4U] = VIRTIO_MAGIC_LE;
    mmio_regs[VIRTIO_MMIO_VERSION / 4U]     = 2U;
    mmio_regs[VIRTIO_MMIO_DEVICE_ID / 4U]   = VIRTIO_DEV_BLK;
    mmio_regs[VIRTIO_MMIO_STATUS / 4U]      = 0xFFU;

    int64_t id = probe_fn((uintptr_t)mmio_regs);
    CHECK(id == ((2LL << 16) | VIRTIO_DEV_BLK));
    CHECK(mmio_regs[VIRTIO_MMIO_STATUS / 4U] == (VIRTIO_STATUS_ACKNOWLEDGE | VIRTIO_STATUS_DRIVER));

    /* Queue notify rings QUEUE_NOTIFY (0x050) and returns INTERRUPT_STATUS (0x060) */
    mmio_regs[VIRTIO_MMIO_INTERRUPT_STATUS / 4U] = 1U;
    CHECK(notify_fn((uintptr_t)mmio_regs, 0) == 1);
    CHECK(mmio_regs[VIRTIO_MMIO_QUEUE_NOTIFY / 4U] == 0U);

    nomos_aot_free_code_arena(&probe_arena);
    nomos_aot_free_code_arena(&notify_arena);
#endif

    printf("All M2 & M7 portable NIR VirtIO bytecode driver + HID input tests passed.\n");
    return 0;
}
