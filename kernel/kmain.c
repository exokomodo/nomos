/**
 * Nomos Bare-Metal aarch64 Microkernel (M1 + M2 Hardware Bring-Up):
 *  - Stage-1 EL1 MMU Page Tables (Normal WB RAM + Device-nGnRnE MMIO + 4KB L3 fine protection)
 *  - VBAR_EL1 Exception Vectors (`svc #0` syscall trap + hardware MMU W^X & Arena unmap traps)
 *  - Cooperative/Preemptible Kernel Thread Context Switching across isolated 16 KB stacks
 *  - In-OS `compilerd`: verifies `.nir` bytecode & mints hardware-enforced W^X `R-X` CodeArenas
 *  - Portable `.nir` Bytecode VirtIO-MMIO Drivers (`virtio-blk` DMA Sector-0 DRON v2 superblock
 *    reader + `virtio-gpu` scanout discovery)
 */

#define NOMOS_FREESTANDING 1

#include <nomos/aot_arm64.h>
#include <nomos/ipc.h>
#include <nomos/ndron.h>
#include <nomos/nir.h>
#include <nomos/virtio_nir.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Embed freestanding C23 core modules directly for linker-free bare-metal compilation */
#include "../src/nomos/aot_arm64.c"
#include "../src/nomos/ipc.c"
#include "../src/nomos/ndron.c"
#include "../src/nomos/nir.c"
#include "../src/nomos/virtio_nir.c"
#include "arch_arm64.h"

/* QEMU virt machine physical MMIO map */
#define PL011_UART0_BASE 0x09000000UL
#define PL011_UARTDR 0x00U
#define PL011_UARTFR 0x18U
#define PL011_FR_TXFF (1U << 5)

#define QEMU_VIRTIO_MMIO_BASE 0x0A000000UL
#define QEMU_VIRTIO_MMIO_STRIDE 0x200UL
#define QEMU_VIRTIO_MMIO_SLOTS 32U

/* ARM PSCI v0.2+ SYSTEM_OFF function ID */
#define PSCI_0_2_FN_SYSTEM_OFF 0x84000008UL

/* 16 KB-aligned physical Arena slab pool (+1 pad slab for arbitrary UEFI 4KB load base) */
static uint8_t g_phys_arena_pool[17U * NDRON_ARENA_QUANTUM] __attribute__((aligned(NDRON_ARENA_QUANTUM)));

/*
 * 144 KB pool so we can runtime-align to 16 KB and pick a 64 KB sub-window guaranteed never
 * to straddle a 2 MB L2 boundary regardless of UEFI PE32+ load address:
 *   slot 0 (+0x0000) : W^X CodeArena for `virtio_probe.nir`
 *   slot 1 (+0x4000) : W^X CodeArena for `virtio_notify.nir`
 *   slot 2 (+0x8000) : Guard / Unmapped Arena for hardware MMU translation-fault verification
 */
static uint8_t g_fine_mmu_pool[9U * NDRON_ARENA_QUANTUM] __attribute__((aligned(NDRON_ARENA_QUANTUM)));

/* 64 KB 16-byte-aligned kernel boot stack */
uint8_t g_kernel_boot_stack[65536] __attribute__((aligned(16)));

extern __attribute__((visibility("hidden"))) uint8_t __bss_start[];
extern __attribute__((visibility("hidden"))) uint8_t __bss_end[];

static nomos_kernel_t    g_kernel __attribute__((aligned(16)));
static volatile uint64_t g_worker_thread_checksum = 0ULL;

/* Freestanding C23 compiler-required memory intrinsics */
void* memset(void* dst, int c, size_t n) {
    uint8_t* p = (uint8_t*)dst;
    for (size_t i = 0U; i < n; ++i) {
        p[i] = (uint8_t)c;
    }
    return dst;
}

void* memcpy(void* dst, const void* src, size_t n) {
    uint8_t*       d = (uint8_t*)dst;
    const uint8_t* s = (const uint8_t*)src;
    for (size_t i = 0U; i < n; ++i) {
        d[i] = s[i];
    }
    return dst;
}

void* memmove(void* dst, const void* src, size_t n) {
    uint8_t*       d = (uint8_t*)dst;
    const uint8_t* s = (const uint8_t*)src;
    if (d < s || d >= s + n) {
        for (size_t i = 0U; i < n; ++i) {
            d[i] = s[i];
        }
    } else {
        for (size_t i = n; i > 0U; --i) {
            d[i - 1U] = s[i - 1U];
        }
    }
    return dst;
}

int memcmp(const void* a, const void* b, size_t n) {
    const uint8_t* pa = (const uint8_t*)a;
    const uint8_t* pb = (const uint8_t*)b;
    for (size_t i = 0U; i < n; ++i) {
        if (pa[i] != pb[i]) {
            return (int)pa[i] - (int)pb[i];
        }
    }
    return 0;
}

inline static void mmio_write32(uintptr_t addr, uint32_t val) { *(volatile uint32_t*)addr = val; }

inline static uint32_t mmio_read32(uintptr_t addr) { return *(volatile uint32_t*)addr; }

static void uart_putc(char c) {
    if (c == '\n') {
        while ((mmio_read32(PL011_UART0_BASE + PL011_UARTFR) & PL011_FR_TXFF) != 0U) {
        }
        mmio_write32(PL011_UART0_BASE + PL011_UARTDR, (uint32_t)'\r');
    }
    while ((mmio_read32(PL011_UART0_BASE + PL011_UARTFR) & PL011_FR_TXFF) != 0U) {
    }
    mmio_write32(PL011_UART0_BASE + PL011_UARTDR, (uint32_t)(uint8_t)c);
}

static void uart_puts(const char* s) {
    while (*s != '\0') {
        uart_putc(*s++);
    }
}

static void uart_put_hex64(uint64_t v) {
    static const char HEX[] = "0123456789abcdef";
    uart_puts("0x");
    for (int shift = 60; shift >= 0; shift -= 4) {
        uart_putc(HEX[(v >> (unsigned)shift) & 0xFULL]);
    }
}

static void uart_put_u64(uint64_t v) {
    char   buf[24];
    size_t n = 0U;
    if (v == 0ULL) {
        uart_putc('0');
        return;
    }
    while (v > 0ULL) {
        buf[n++] = (char)('0' + (v % 10ULL));
        v /= 10ULL;
    }
    while (n > 0U) {
        uart_putc(buf[--n]);
    }
}

static __attribute__((noreturn)) void psci_system_off(void) {
    register uint64_t x0 __asm__("x0") = PSCI_0_2_FN_SYSTEM_OFF;
    __asm__ volatile("hvc #0" : : "r"(x0) : "memory");
    for (;;) {
        __asm__ volatile("wfi");
    }
}

void nomos_arch_report_fatal_fault(uint64_t ec, uint64_t esr, uint64_t elr, uint64_t far) {
    uart_puts("\n[NOMOS] FATAL EXCEPTION: EC=");
    uart_put_hex64(ec);
    uart_puts(" ESR=");
    uart_put_hex64(esr);
    uart_puts(" ELR=");
    uart_put_hex64(elr);
    uart_puts(" FAR=");
    uart_put_hex64(far);
    uart_putc('\n');
    psci_system_off();
}

static void k_panic(const char* msg) {
    uart_puts("[NOMOS] PANIC: ");
    uart_puts(msg);
    uart_putc('\n');
    psci_system_off();
}

#define KASSERT(cond, msg) \
    do {                   \
        if (!(cond))       \
            k_panic(msg);  \
    } while (0)

static void worker_strand_entry(void* arg) {
    uint64_t id = (uint64_t)(uintptr_t)arg;
    for (uint64_t step = 1ULL; step <= 3ULL; ++step) {
        g_worker_thread_checksum += id * 100ULL + step;
        /* Yield via hardware `svc #0` syscall trap into VBAR_EL1! */
        (void)nomos_invoke_svc0(NOMOS_SVC_THREAD_YIELD);
    }
}

/* Mints a strict hardware-MMU W^X (`RW-` -> `R-X`) 16 KB CodeArena from a verified NIR module */
static void* compilerd_mint_code_arena(const nir_module_t* mod, uintptr_t slot_16k_addr, size_t* code_bytes_out) {
    KASSERT(nomos_arch_protect_16k_arena(slot_16k_addr, true, true, false), "CodeArena RW- stage failed");
    size_t emitted = 0U;
    KASSERT(nomos_aot_compile_arm64(mod, (uint8_t*)slot_16k_addr, NDRON_ARENA_QUANTUM, &emitted) == NOMOS_AOT_OK,
            "compilerd NIR->arm64 AOT failed");
    dcache_clean_inval_range((const void*)slot_16k_addr, emitted);
    /* Flip hardware L3 PTEs to Read-Only + Executable (`R-X`, strict W^X!) */
    KASSERT(nomos_arch_protect_16k_arena(slot_16k_addr, true, false, true), "CodeArena R-X W^X transition failed");
    if (code_bytes_out != NULL) {
        *code_bytes_out = emitted;
    }
    return (void*)slot_16k_addr;
}

void nomos_kmain(void);

__asm__(".section .text.boot,\"ax\"\n"
        ".global _nomos_boot_entry\n"
        "_nomos_boot_entry:\n"
        "    msr daifset, #0xf\n"
        "    mrs x9, CurrentEL\n"
        "    lsr x9, x9, #2\n"
        "    cmp x9, #1\n"
        "    b.ne 1f\n"
        "    mov x10, #(3 << 20)\n"
        "    msr cpacr_el1, x10\n"
        "    isb\n"
        "1:\n"
        "    adrp x11, __bss_start\n"
        "    add  x11, x11, :lo12:__bss_start\n"
        "    adrp x12, __bss_end\n"
        "    add  x12, x12, :lo12:__bss_end\n"
        "2:\n"
        "    cmp  x11, x12\n"
        "    b.hs 3f\n"
        "    str  xzr, [x11], #8\n"
        "    b    2b\n"
        "3:\n"
        "    adrp x13, g_kernel_boot_stack\n"
        "    add  x13, x13, :lo12:g_kernel_boot_stack\n"
        "    add  x13, x13, #65536\n"
        "    mov  sp, x13\n"
        "    bl   nomos_kmain\n"
        "4:\n"
        "    wfi\n"
        "    b    4b\n");

void nomos_kmain(void) {
    uint64_t current_el = 0ULL;
    uint64_t midr       = 0ULL;
    __asm__ volatile("mrs %0, CurrentEL" : "=r"(current_el));
    __asm__ volatile("mrs %0, MIDR_EL1" : "=r"(midr));

    uart_puts("\n============================================================\n");
    uart_puts("[NOMOS] Nomos C23 Microkernel v0.2.0 (MIT-0 ExoKomodo)\n");
    uart_puts("[NOMOS] Arch: aarch64 | EL=");
    uart_put_u64((current_el >> 2U) & 3ULL);
    uart_puts(" | MIDR=");
    uart_put_hex64(midr);
    uart_puts(" | ArenaQuantum=16384B\n");

    /* Runtime-align to 16 KB and pick a 64 KB window inside g_fine_mmu_pool inside one 2 MB L2 slice */
    uintptr_t p0 =
        ((uintptr_t)g_fine_mmu_pool + (NDRON_ARENA_QUANTUM - 1UL)) & ~(uintptr_t)(NDRON_ARENA_QUANTUM - 1UL);
    uintptr_t fine_base =
        ((p0 >> 21U) == ((p0 + 3UL * NDRON_ARENA_QUANTUM - 1UL) >> 21U)) ? p0 : (p0 + 4UL * NDRON_ARENA_QUANTUM);
    uintptr_t code_slot_probe  = fine_base;
    uintptr_t code_slot_notify = fine_base + NDRON_ARENA_QUANTUM;
    uintptr_t guard_arena_addr = fine_base + 2UL * NDRON_ARENA_QUANTUM;

    /* 1. Enable ARMv8 Stage-1 EL1 MMU + VBAR_EL1 Exception Vectors */
    KASSERT(nomos_arch_init_vectors_and_mmu(
                fine_base, __bss_start, __bss_end, g_kernel_boot_stack, sizeof(g_kernel_boot_stack)),
            "ARMv8 EL1 MMU init failed");

    /* Verify hardware `svc #0` syscall dispatch & ARM Generic Timer */
    uint64_t t0 = nomos_invoke_svc0(NOMOS_SVC_GET_TIMER_TICKS);
    uint64_t hz = nomos_arch_timer_freq();
    KASSERT(hz > 0ULL, "CNTFRQ_EL0 returned 0");

    /* Verify hardware MMU Translation Fault when reading an unmapped 16 KB Arena! */
    KASSERT(nomos_arch_protect_16k_arena(guard_arena_addr, false, false, false), "unmap guard arena failed");
    g_expect_mmu_fault           = true;
    volatile uint64_t dummy_read = *(volatile uint64_t*)guard_arena_addr;
    (void)dummy_read;
    KASSERT(g_mmu_fault_count == 1ULL && g_last_fault_far == guard_arena_addr,
            "MMU failed to trap unmapped 16KB Arena access!");
    /* Restore RW mapping after proving hardware translation fault isolation */
    KASSERT(nomos_arch_protect_16k_arena(guard_arena_addr, true, true, false), "remap guard arena failed");

    uart_puts("[NOMOS] MMU & VBAR_EL1 ON: 39-bit Stage-1 | TimerHz=");
    uart_put_u64(hz);
    uart_puts(" | Unmapped Arena Hardware Fault Verified\n");

    /* 2. Verify Multi-Thread Context Switching over `svc #0` syscalls */
    uint32_t th1 = nomos_kthread_spawn(worker_strand_entry, (void*)(uintptr_t)1ULL);
    uint32_t th2 = nomos_kthread_spawn(worker_strand_entry, (void*)(uintptr_t)2ULL);
    KASSERT(th1 != 0U && th2 != 0U, "kthread spawn failed");
    while (!g_kthreads[th1].finished || !g_kthreads[th2].finished) {
        (void)nomos_invoke_svc0(NOMOS_SVC_THREAD_YIELD);
    }
    /* (101+102+103) + (201+202+203) = 306 + 606 = 912 */
    KASSERT(g_worker_thread_checksum == 912ULL, "kthread context switch checksum mismatch");
    uint64_t svc_total = nomos_invoke_svc0(NOMOS_SVC_GET_SVC_COUNT);
    uart_puts("[NOMOS] Scheduler & SVC #0 OK: 2 isolated worker threads completed | SVCs=");
    uart_put_u64(svc_total);
    uart_putc('\n');

    /* 3. Initialize CSpace, 16 KB Arenas, Async Channels, PublishSlot & PodRing */
    uint32_t init_pid      = 0U;
    void*    aligned_slabs = (void*)(((uintptr_t)g_phys_arena_pool + (NDRON_ARENA_QUANTUM - 1UL)) &
                                     ~(uintptr_t)(NDRON_ARENA_QUANTUM - 1UL));
    KASSERT(nomos_kernel_init(&g_kernel, aligned_slabs, 16U, &init_pid) == NOMOS_OK, "nomos_kernel_init failed");

    nomos_cap_t boot_cap = NOMOS_CAP_INVALID;
    void*       boot_mem = NULL;
    KASSERT(nomos_sys_arena_create(&g_kernel, init_pid, &boot_cap, &boot_mem) == NOMOS_OK, "boot arena alloc failed");
    static const char BOOT_DRON[] = "^BootManifest {:os \"nomos\" :quantum 16384 :compositor #t :shell nsh}";
    uint32_t          dron_bytes  = 0U;
    KASSERT(ndron_parse_text(BOOT_DRON, sizeof(BOOT_DRON) - 1U, boot_mem, NDRON_ARENA_QUANTUM, &dron_bytes) ==
                NDRON_OK,
            "ndron_parse_text failed");
    KASSERT(nomos_sys_arena_seal(&g_kernel, init_pid, &boot_cap) == NOMOS_OK, "arena seal failed");

    uint32_t comp_pid = 0U;
    uint32_t nsh_pid  = 0U;
    uint32_t drv_pid  = 0U;
    KASSERT(nomos_sys_spawn(&g_kernel, init_pid, "compositor", boot_cap, NOMOS_XFER_SHARE, &comp_pid, NULL, NULL) ==
                NOMOS_OK,
            "spawn compositor failed");
    KASSERT(nomos_sys_spawn(&g_kernel, init_pid, "nsh", boot_cap, NOMOS_XFER_SHARE, &nsh_pid, NULL, NULL) == NOMOS_OK,
            "spawn nsh failed");
    KASSERT(nomos_sys_spawn(&g_kernel, init_pid, "virtio-drv", boot_cap, NOMOS_XFER_SHARE, &drv_pid, NULL, NULL) ==
                NOMOS_OK,
            "spawn virtio-drv failed");

    /* Verify MOVE, PublishSlot, and PodRing invariants */
    nomos_cap_t ep_a = NOMOS_CAP_INVALID;
    nomos_cap_t ep_b = NOMOS_CAP_INVALID;
    KASSERT(nomos_sys_chan_create(&g_kernel, init_pid, 4U, &ep_a, &ep_b) == NOMOS_OK, "chan");
    nomos_cap_t nsh_ep  = NOMOS_CAP_INVALID;
    nomos_cap_t comp_ep = NOMOS_CAP_INVALID;
    KASSERT(nomos_sys_chan_grant_ep(&g_kernel, init_pid, ep_a, nsh_pid, &nsh_ep) == NOMOS_OK, "ep");
    KASSERT(nomos_sys_chan_grant_ep(&g_kernel, init_pid, ep_b, comp_pid, &comp_ep) == NOMOS_OK, "ep");

    nomos_cap_t msg_cap = NOMOS_CAP_INVALID;
    void*       msg_mem = NULL;
    KASSERT(nomos_sys_arena_create(&g_kernel, nsh_pid, &msg_cap, &msg_mem) == NOMOS_OK, "arena");
    static const char CMD_DRON[] = "^SpawnWindow {:title \"nsh\" :width 1280 :height 800}";
    KASSERT(ndron_parse_text(CMD_DRON, sizeof(CMD_DRON) - 1U, msg_mem, NDRON_ARENA_QUANTUM, NULL) == NDRON_OK,
            "cmd dron");
    KASSERT(nomos_sys_chan_send(&g_kernel, nsh_pid, nsh_ep, msg_cap, NOMOS_XFER_MOVE, NULL, 0U) == NOMOS_OK,
            "move send");
    void* stale_ptr = NULL;
    KASSERT(nomos_sys_arena_map(&g_kernel, nsh_pid, msg_cap, false, &stale_ptr) == NOMOS_ERR_CAP_INVALID,
            "stale cap not revoked");
    nomos_ipc_msg_t rx_msg;
    KASSERT(nomos_sys_chan_recv(&g_kernel, comp_pid, comp_ep, &rx_msg) == NOMOS_OK, "recv");
    KASSERT(
        ndron_map_get_kw(rx_msg.arena_ro_ptr, ndron_tagged_inner(ndron_root(rx_msg.arena_ro_ptr)), ":width")->as.i64 ==
            1280,
        "dron width");

    nomos_cap_t ui_wcap = NOMOS_CAP_INVALID;
    nomos_cap_t ui_rcap = NOMOS_CAP_INVALID;
    KASSERT(nomos_sys_slot_create(&g_kernel, nsh_pid, &ui_wcap, &ui_rcap) == NOMOS_OK, "slot");
    void* stage_ptr = NULL;
    KASSERT(nomos_sys_slot_staging_ptr(&g_kernel, nsh_pid, ui_wcap, &stage_ptr) == NOMOS_OK, "stg");
    static const char UI_FRAME[] = "^UiFrame {:id :root :role :window :fps 120}";
    KASSERT(ndron_parse_text(UI_FRAME, sizeof(UI_FRAME) - 1U, stage_ptr, NDRON_ARENA_QUANTUM, NULL) == NDRON_OK,
            "ui parse");
    uint64_t ui_gen = 0ULL;
    KASSERT(nomos_sys_slot_publish(&g_kernel, nsh_pid, ui_wcap, &ui_gen) == NOMOS_OK, "pub");
    const void* ui_snap = NULL;
    KASSERT(nomos_sys_slot_read_latest(&g_kernel, nsh_pid, ui_rcap, &ui_snap, NULL) == NOMOS_OK, "rd");

    nomos_cap_t pod_w = NOMOS_CAP_INVALID;
    nomos_cap_t pod_r = NOMOS_CAP_INVALID;
    KASSERT(nomos_sys_pod_ring_create(&g_kernel, comp_pid, &pod_w, &pod_r) == NOMOS_OK, "pod");
    KASSERT(nomos_sys_pod_ring_push_dron(&g_kernel, comp_pid, pod_w, ui_snap, NULL) == NOMOS_ERR_NOT_POD,
            "PodRing failed to reject non-POD!");

    /* 4. M2 In-OS `compilerd`: Verify & AOT-Compile Portable `.nir` VirtIO Bytecode Drivers! */
    nir_module_t probe_nir;
    nir_module_t notify_nir;
    KASSERT(nomos_build_virtio_probe_nir(&probe_nir) == NIR_OK, "build probe_nir failed");
    KASSERT(nomos_build_virtio_notify_nir(&notify_nir) == NIR_OK, "build notify_nir failed");

    size_t                  probe_code_bytes  = 0U;
    size_t                  notify_code_bytes = 0U;
    nomos_virtio_probe_fn_t aot_probe =
        (nomos_virtio_probe_fn_t)compilerd_mint_code_arena(&probe_nir, code_slot_probe, &probe_code_bytes);
    nomos_virtio_notify_fn_t aot_notify =
        (nomos_virtio_notify_fn_t)compilerd_mint_code_arena(&notify_nir, code_slot_notify, &notify_code_bytes);

    /* Prove hardware W^X: writing to the R-X minted CodeArena MUST trigger an MMU Permission Fault! */
    g_expect_mmu_fault                   = true;
    *(volatile uint32_t*)code_slot_probe = 0xDEADBEEFU;
    KASSERT(g_mmu_fault_count == 2ULL && g_last_fault_far == code_slot_probe,
            "Hardware W^X failed to block write to R-X CodeArena!");

    uart_puts("[NOMOS] compilerd W^X AOT OK: virtio_probe.nir (");
    uart_put_u64(probe_code_bytes);
    uart_puts("B) + virtio_notify.nir (");
    uart_put_u64(notify_code_bytes);
    uart_puts("B) minted R-X\n");

    /* 5. Scan QEMU VirtIO-MMIO bus (0x0a000000..0x0a003e00) using AOT-compiled .nir driver! */
    uintptr_t blk_mmio   = 0UL;
    uint32_t  blk_ver    = 0U;
    uint32_t  gpu_count  = 0U;
    uint32_t  discovered = 0U;

    for (uint32_t slot = 0U; slot < QEMU_VIRTIO_MMIO_SLOTS; ++slot) {
        uintptr_t slot_base = QEMU_VIRTIO_MMIO_BASE + (uintptr_t)slot * QEMU_VIRTIO_MMIO_STRIDE;
        int64_t   packed    = aot_probe(slot_base);
        if (packed != 0) {
            uint32_t ver    = (uint32_t)((uint64_t)packed >> 16U);
            uint32_t dev_id = (uint32_t)((uint64_t)packed & 0xFFFFULL);
            discovered++;
            if (dev_id == VIRTIO_DEV_BLK && blk_mmio == 0UL) {
                blk_mmio = slot_base;
                blk_ver  = ver;
            } else if (dev_id == VIRTIO_DEV_GPU) {
                gpu_count++;
            }
        }
    }

    uart_puts("[NOMOS] VirtIO-MMIO Bus Scan (.nir driver): devices=");
    uart_put_u64(discovered);
    uart_puts(" | virtio-gpu=");
    uart_put_u64(gpu_count);
    uart_puts(" | virtio-blk=");
    uart_put_u64(blk_mmio != 0UL ? 1ULL : 0ULL);
    uart_putc('\n');

    /* If virtio-blk is attached, DMA-read Sector 0 DRON v2 DiskSuperblock into a 16 KB Arena! */
    if (blk_mmio != 0UL) {
        nomos_cap_t dma_cap   = NOMOS_CAP_INVALID;
        void*       dma_arena = NULL;
        KASSERT(nomos_sys_arena_create(&g_kernel, drv_pid, &dma_cap, &dma_arena) == NOMOS_OK,
                "dma arena alloc failed");

        nomos_cap_t sb_cap   = NOMOS_CAP_INVALID;
        void*       sb_arena = NULL;
        KASSERT(nomos_sys_arena_create(&g_kernel, drv_pid, &sb_cap, &sb_arena) == NOMOS_OK,
                "superblock arena alloc failed");

        KASSERT(nomos_virtio_blk_read_sector(blk_mmio, blk_ver, dma_arena, 0ULL, sb_arena, aot_notify),
                "virtio-blk DMA sector 0 read failed");
        KASSERT(ndron_validate(sb_arena, 512U) == NDRON_OK, "disk superblock DRON v2 invalid");

        const ndron_val_t* sb_root  = ndron_root(sb_arena);
        uint32_t           tag_len  = 0U;
        const char*        tag_name = ndron_sym_lookup(sb_arena, sb_root->sym_or_len, &tag_len);
        const ndron_val_t* ver_val  = ndron_map_get_kw(sb_arena, ndron_tagged_inner(sb_root), ":version");
        KASSERT(tag_name != NULL && ver_val != NULL && ver_val->as.i64 == 2027, "disk superblock schema mismatch");

        uart_puts("[NOMOS] virtio-blk DMA OK: zero-parse ^");
        uart_puts(tag_name);
        uart_puts(" {:version ");
        uart_put_u64((uint64_t)ver_val->as.i64);
        uart_puts("} loaded into 16KB Arena\n");
    }

    uint64_t elapsed_ticks = nomos_arch_timer_ticks() - t0;
    uart_puts("[NOMOS] SELF-TEST PASS: MMU + W^X + Threads + CSpace + DRON v2 + NIR VirtIO OK (");
    uart_put_u64(elapsed_ticks);
    uart_puts(" ticks)\n");
    uart_puts("[NOMOS] BOOT OK — Powering off cleanly via PSCI SYSTEM_OFF.\n");
    uart_puts("============================================================\n");
    psci_system_off();
}
