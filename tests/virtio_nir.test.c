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

    printf("All M2 portable NIR VirtIO bytecode driver tests passed.\n");
    return 0;
}
