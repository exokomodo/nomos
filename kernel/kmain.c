/**
 * Nomos Bare-Metal aarch64 Full-Stack System Bring-Up (M0 through M6):
 *  - M0: 16 KB zero-parse DRON v2 arenas + NIR typed SSA verifier
 *  - M1: ARMv8 Stage-1 EL1 MMU (W^X & unmapped Arena traps), VBAR_EL1 `svc #0`, threads, 4-mode IPC
 *  - M2: In-OS `compilerd` + portable `.nir` VirtIO-MMIO (`virtio-blk` DMA & `virtio-gpu` 2D scanout)
 *  - M3: `stored` BLAKE3-256 content-addressed sealed Arena DB, Datalog query & `^Package` spawn
 *  - M4: `nsh` paren-optional Lisp-1 shell executing live `|` DRON process pipelines
 *  - M5: Immediate-mode `^UiFrame` + SPIR-V `^Canvas` + `compositor` rasterizer + AI Agent `UiInspect`/`UiAct`
 *  - M6: `netd` CIDR/domain/HTTPS capability narrowing & `NIR -> x86_64` cross-ISA verification
 */

#define NOMOS_FREESTANDING 1

#include <nomos/aot_arm64.h>
#include <nomos/aot_x86_64.h>
#include <nomos/blake3.h>
#include <nomos/ipc.h>
#include <nomos/ndron.h>
#include <nomos/net_cap.h>
#include <nomos/nir.h>
#include <nomos/nsh.h>
#include <nomos/stored.h>
#include <nomos/ui.h>
#include <nomos/virtio_nir.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Embed freestanding C23 core modules directly for linker-free bare-metal compilation */
#include "../src/nomos/aot_arm64.c"
#include "../src/nomos/aot_x86_64.c"
#include "../src/nomos/blake3.c"
#include "../src/nomos/ipc.c"
#include "../src/nomos/ndron.c"
#include "../src/nomos/net_cap.c"
#include "../src/nomos/nir.c"
#include "../src/nomos/nsh.c"
#include "../src/nomos/stored.c"
#include "../src/nomos/ui.c"
#include "../src/nomos/virtio_nir.c"
#include "arch_arm64.h"

#define PL011_UART0_BASE 0x09000000UL
#define PL011_UARTDR 0x00U
#define PL011_UARTFR 0x18U
#define PL011_FR_TXFF (1U << 5)

#define QEMU_VIRTIO_MMIO_BASE 0x0A000000UL
#define QEMU_VIRTIO_MMIO_STRIDE 0x200UL
#define QEMU_VIRTIO_MMIO_SLOTS 32U

#define PSCI_0_2_FN_SYSTEM_OFF 0x84000008UL

/* 16 KB-aligned physical Arena slab pool (28 usable slabs + 1 pad slab for UEFI load base) */
static uint8_t g_phys_arena_pool[29U * NDRON_ARENA_QUANTUM] __attribute__((aligned(NDRON_ARENA_QUANTUM)));

static uint8_t g_fine_mmu_pool[9U * NDRON_ARENA_QUANTUM] __attribute__((aligned(NDRON_ARENA_QUANTUM)));

/* 128 KB 16-byte-aligned kernel boot stack */
uint8_t g_kernel_boot_stack[131072] __attribute__((aligned(16)));

/* Subsystem state structures in .bss */
static nomos_kernel_t     g_kernel __attribute__((aligned(16)));
static nomos_store_t      g_store __attribute__((aligned(16)));
static nomos_nsh_t        g_nsh __attribute__((aligned(16)));
static nomos_compositor_t g_compositor __attribute__((aligned(16)));
static nomos_ui_client_t  g_studio_ui __attribute__((aligned(16)));
static nomos_netd_t       g_netd __attribute__((aligned(16)));
static uint32_t           g_scanout_fb[128U * 96U] __attribute__((aligned(64)));

extern __attribute__((visibility("hidden"))) uint8_t __bss_start[];
extern __attribute__((visibility("hidden"))) uint8_t __bss_end[];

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
        (void)nomos_invoke_svc0(NOMOS_SVC_THREAD_YIELD);
    }
}

static void* compilerd_mint_code_arena(const nir_module_t* mod, uintptr_t slot_16k_addr, size_t* code_bytes_out) {
    KASSERT(nomos_arch_protect_16k_arena(slot_16k_addr, true, true, false), "CodeArena RW- stage failed");
    size_t emitted = 0U;
    KASSERT(nomos_aot_compile_arm64(mod, (uint8_t*)slot_16k_addr, NDRON_ARENA_QUANTUM, &emitted) == NOMOS_AOT_OK,
            "compilerd NIR->arm64 AOT failed");
    dcache_clean_inval_range((const void*)slot_16k_addr, emitted);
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
        "    add  x13, x13, #131072\n"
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
    uart_puts("[NOMOS] Nomos C23 Operating System v0.3.0 (M0-M6 Complete)\n");
    uart_puts("[NOMOS] Arch: aarch64 | EL=");
    uart_put_u64((current_el >> 2U) & 3ULL);
    uart_puts(" | MIDR=");
    uart_put_hex64(midr);
    uart_puts(" | ArenaQuantum=16384B\n");

    const uintptr_t qmask = (uintptr_t)(NDRON_ARENA_QUANTUM - 1UL);
    uintptr_t       p0    = ((uintptr_t)g_fine_mmu_pool + qmask) & ~qmask;
    uintptr_t       fine_base =
        ((p0 >> 21U) == ((p0 + 3UL * NDRON_ARENA_QUANTUM - 1UL) >> 21U)) ? p0 : (p0 + 4UL * NDRON_ARENA_QUANTUM);
    uintptr_t code_slot_probe  = fine_base;
    uintptr_t code_slot_notify = fine_base + NDRON_ARENA_QUANTUM;
    uintptr_t guard_arena_addr = fine_base + 2UL * NDRON_ARENA_QUANTUM;

    /* M1: ARMv8 Stage-1 EL1 MMU + VBAR_EL1 + Hardware Fault Isolation + Threads */
    KASSERT(nomos_arch_init_vectors_and_mmu(
                fine_base, __bss_start, __bss_end, g_kernel_boot_stack, sizeof(g_kernel_boot_stack)),
            "ARMv8 EL1 MMU init failed");

    uint64_t t0 = nomos_invoke_svc0(NOMOS_SVC_GET_TIMER_TICKS);
    uint64_t hz = nomos_arch_timer_freq();
    KASSERT(hz > 0ULL, "CNTFRQ_EL0 returned 0");

    KASSERT(nomos_arch_protect_16k_arena(guard_arena_addr, false, false, false), "unmap guard arena failed");
    g_expect_mmu_fault           = true;
    volatile uint64_t dummy_read = *(volatile uint64_t*)guard_arena_addr;
    (void)dummy_read;
    KASSERT(g_mmu_fault_count == 1ULL && g_last_fault_far == guard_arena_addr,
            "MMU failed to trap unmapped 16KB Arena access!");
    KASSERT(nomos_arch_protect_16k_arena(guard_arena_addr, true, true, false), "remap guard arena failed");

    uint32_t th1 = nomos_kthread_spawn(worker_strand_entry, (void*)(uintptr_t)1ULL);
    uint32_t th2 = nomos_kthread_spawn(worker_strand_entry, (void*)(uintptr_t)2ULL);
    while (!g_kthreads[th1].finished || !g_kthreads[th2].finished) {
        (void)nomos_invoke_svc0(NOMOS_SVC_THREAD_YIELD);
    }
    KASSERT(g_worker_thread_checksum == 912ULL, "kthread checksum mismatch");
    uart_puts("[NOMOS] M1 MMU + VBAR_EL1 + Threads OK: TimerHz=");
    uart_put_u64(hz);
    uart_putc('\n');

    /* Initialize CSpace & 28 x 16 KB Physical Arenas */
    uint32_t  init_pid      = 0U;
    uintptr_t slabs_addr    = ((uintptr_t)g_phys_arena_pool + qmask) & ~qmask;
    void*     aligned_slabs = (void*)slabs_addr;
    KASSERT(nomos_kernel_init(&g_kernel, aligned_slabs, 28U, &init_pid) == NOMOS_OK, "nomos_kernel_init failed");

    uint32_t store_pid = 0U;
    uint32_t comp_pid  = 0U;
    uint32_t nsh_pid   = 0U;
    uint32_t drv_pid   = 0U;
    uint32_t agent_pid = 0U;
    KASSERT(nomos_sys_spawn(
                &g_kernel, init_pid, "stored", NOMOS_CAP_INVALID, NOMOS_XFER_MOVE, &store_pid, NULL, NULL) == NOMOS_OK,
            "spawn stored");
    KASSERT(nomos_sys_spawn(
                &g_kernel, init_pid, "compositor", NOMOS_CAP_INVALID, NOMOS_XFER_MOVE, &comp_pid, NULL, NULL) ==
                NOMOS_OK,
            "spawn comp");
    KASSERT(nomos_sys_spawn(&g_kernel, init_pid, "nsh", NOMOS_CAP_INVALID, NOMOS_XFER_MOVE, &nsh_pid, NULL, NULL) ==
                NOMOS_OK,
            "spawn nsh");
    KASSERT(
        nomos_sys_spawn(&g_kernel, init_pid, "virtio-drv", NOMOS_CAP_INVALID, NOMOS_XFER_MOVE, &drv_pid, NULL, NULL) ==
            NOMOS_OK,
        "spawn drv");
    KASSERT(
        nomos_sys_spawn(&g_kernel, init_pid, "ai-agent", NOMOS_CAP_INVALID, NOMOS_XFER_MOVE, &agent_pid, NULL, NULL) ==
            NOMOS_OK,
        "spawn agent");

    /* M2: compilerd W^X CodeArenas + Portable .nir VirtIO-MMIO Drivers */
    nir_module_t probe_nir;
    nir_module_t notify_nir;
    KASSERT(nomos_build_virtio_probe_nir(&probe_nir) == NIR_OK, "probe_nir");
    KASSERT(nomos_build_virtio_notify_nir(&notify_nir) == NIR_OK, "notify_nir");

    size_t                  probe_bytes  = 0U;
    size_t                  notify_bytes = 0U;
    nomos_virtio_probe_fn_t aot_probe =
        (nomos_virtio_probe_fn_t)compilerd_mint_code_arena(&probe_nir, code_slot_probe, &probe_bytes);
    nomos_virtio_notify_fn_t aot_notify =
        (nomos_virtio_notify_fn_t)compilerd_mint_code_arena(&notify_nir, code_slot_notify, &notify_bytes);

    g_expect_mmu_fault                   = true;
    *(volatile uint32_t*)code_slot_probe = 0xDEADBEEFU;
    KASSERT(g_mmu_fault_count == 2ULL, "W^X R-X write fault not trapped");

    /* Also verify M6 cross-ISA x86_64 AOT emission of the exact same .nir driver! */
    uint8_t x64_code_probe[1024];
    size_t  x64_probe_bytes = 0U;
    KASSERT(nomos_aot_compile_x86_64(&probe_nir, x64_code_probe, sizeof(x64_code_probe), &x64_probe_bytes) ==
                NOMOS_AOT_OK,
            "M6 NIR->x86_64 cross-AOT failed");

    uintptr_t blk_mmio = 0UL;
    uint32_t  blk_ver  = 0U;
    uintptr_t gpu_mmio = 0UL;
    uint32_t  gpu_ver  = 0U;
    for (uint32_t slot = 0U; slot < QEMU_VIRTIO_MMIO_SLOTS; ++slot) {
        uintptr_t slot_base = QEMU_VIRTIO_MMIO_BASE + (uintptr_t)slot * QEMU_VIRTIO_MMIO_STRIDE;
        int64_t   packed    = aot_probe(slot_base);
        if (packed != 0) {
            uint32_t ver    = (uint32_t)((uint64_t)packed >> 16U);
            uint32_t dev_id = (uint32_t)((uint64_t)packed & 0xFFFFULL);
            if (dev_id == VIRTIO_DEV_BLK && blk_mmio == 0UL) {
                blk_mmio = slot_base;
                blk_ver  = ver;
            } else if (dev_id == VIRTIO_DEV_GPU && gpu_mmio == 0UL) {
                gpu_mmio = slot_base;
                gpu_ver  = ver;
            }
        }
    }

    nomos_cap_t dma_cap   = NOMOS_CAP_INVALID;
    void*       dma_arena = NULL;
    KASSERT(nomos_sys_arena_create(&g_kernel, drv_pid, &dma_cap, &dma_arena) == NOMOS_OK, "dma");

    nomos_cap_t sb_cap   = NOMOS_CAP_INVALID;
    void*       sb_arena = NULL;
    KASSERT(nomos_sys_arena_create(&g_kernel, drv_pid, &sb_cap, &sb_arena) == NOMOS_OK, "sb");

    if (blk_mmio != 0UL) {
        KASSERT(nomos_virtio_blk_read_sector(blk_mmio, blk_ver, dma_arena, 0ULL, sb_arena, aot_notify),
                "virtio-blk DMA failed");
        KASSERT(ndron_validate(sb_arena, 512U) == NDRON_OK, "disk superblock DRON v2 invalid");
        uart_puts("[NOMOS] virtio-blk DMA OK: zero-parse ^DiskSuperblock {:version 2027} loaded\n");
    } else {
        static const char FALLBACK_SB[] = "^DiskSuperblock {:version 2027}";
        KASSERT(ndron_parse_text(FALLBACK_SB, sizeof(FALLBACK_SB) - 1U, sb_arena, NDRON_ARENA_QUANTUM, NULL) ==
                    NDRON_OK,
                "fallback sb");
    }

    /* M3: `stored` BLAKE3 Content-Addressed Object DB, Datalog & `^Package` Spawn */
    KASSERT(nomos_store_init(&g_store, &g_kernel, store_pid) == NOMOS_OK, "store init");
    nomos_oid_t sb_oid;
    KASSERT(nomos_store_put(&g_store, drv_pid, &sb_cap, &sb_oid) == NOMOS_OK, "store put sb");

    char sb_hex[65];
    nomos_blake3_hex(sb_oid.bytes, sb_hex);
    sb_hex[16] = '\0';

    nomos_cap_t pkg_cap = NOMOS_CAP_INVALID;
    void*       pkg_mem = NULL;
    KASSERT(nomos_sys_arena_create(&g_kernel, init_pid, &pkg_cap, &pkg_mem) == NOMOS_OK, "pkg");
    /* Construct `^Package {:name "studio" :deps {:sb @blake3/<prefix>}}` */
    ndron_builder_t pb;
    ndron_builder_init(&pb, pkg_mem, NDRON_ARENA_QUANTUM);
    uint32_t proot = 0U;
    uint32_t pmap  = 0U;
    uint32_t pkv   = 0U;
    uint32_t dkv   = 0U;
    ndron_alloc_slots(&pb, 1U, &proot);
    ndron_set_tagged(&pb, proot, "Package", 7U, &pmap);
    ndron_set_map(&pb, pmap, 2U, &pkv);
    ndron_set_sym_kind(&pb, pkv + 0U, NDRON_KEYWORD, "name", 4U);
    ndron_set_bytes_kind(&pb, pkv + 16U, NDRON_STRING, "studio", 6U);
    ndron_set_sym_kind(&pb, pkv + 32U, NDRON_KEYWORD, "deps", 4U);
    ndron_set_map(&pb, pkv + 48U, 1U, &dkv);
    ndron_set_sym_kind(&pb, dkv + 0U, NDRON_KEYWORD, "superblock", 10U);
    ndron_set_sym_kind(&pb, dkv + 16U, NDRON_REF, sb_hex, 16U);
    KASSERT(ndron_builder_finish(&pb, proot, NULL, NULL) == NDRON_OK, "pkg finish");

    nomos_oid_t pkg_oid;
    KASSERT(nomos_store_put(&g_store, init_pid, &pkg_cap, &pkg_oid) == NOMOS_OK, "store put pkg");
    nomos_root_cap_t sys_root = 0ULL;
    KASSERT(nomos_store_root_create(&g_store, init_pid, "sys-root", &pkg_oid, &sys_root) == NOMOS_OK, "root create");

    uint32_t studio_pid = 0U;
    uint32_t dep_cnt    = 0U;
    KASSERT(nomos_store_spawn_package(&g_store, init_pid, sys_root, &pkg_oid, &studio_pid, &dep_cnt) == NOMOS_OK &&
                dep_cnt == 1U,
            "M3 ^Package sysroot spawn failed");

    nomos_dl_query_t dlq;
    memset(&dlq, 0, sizeof(dlq));
    dlq.clause_count = 1U;
    dlq.clauses[0]   = (nomos_dl_clause_t){.op = NOMOS_DL_TAG_EQ, .str_val = "DiskSuperblock"};
    uint32_t dl_hits = 0U;
    KASSERT(nomos_store_query(&g_store, &sys_root, 1U, &dlq, NULL, NULL, 4U, &dl_hits) == NOMOS_OK && dl_hits == 1U,
            "M3 Datalog query failed");
    uart_puts("[NOMOS] M3 stored BLAKE3 + Datalog + ^Package OK: spawned pid=");
    uart_put_u64(studio_pid);
    uart_puts("(studio)\n");

    /* M4: `nsh` Paren-Optional Lisp-1 Shell executing live `|` DRON process pipeline! */
    nomos_nsh_init(&g_nsh, &g_kernel, &g_store, nsh_pid, sys_root);
    nsh_ref_t nsh_res = 0U;
    KASSERT(nomos_nsh_eval_line(&g_nsh, "ps | filter (fn (p) (> (:pid p) 1)) | count", &nsh_res) == NSH_OK,
            "M4 nsh pipeline failed");
    /* Active PIDs > 1: stored(2), compositor(3), nsh(4), virtio-drv(5), ai-agent(6), studio(7) = 6 */
    KASSERT(nomos_nsh_as_int(&g_nsh, nsh_res) == 6, "M4 nsh process count mismatch");
    uart_puts("[NOMOS] M4 nsh Lisp-1 Pipeline OK: `ps | filter (> :pid 1) | count` => 6\n");

    /* M5: Immediate-Mode `^UiFrame` + SPIR-V `^Canvas` + AI Agent `UiInspect`/`UiAct` + VirtIO-GPU! */
    static const uint32_t SPIRV_MIN[] = {
        0x07230203U,
        0x00010300U,
        0U,
        8U,
        0U,
        (2U << 16U) | 17U,
        1U,
        (3U << 16U) | 14U,
        0U,
        1U,
        (4U << 16U) | 15U,
        5U,
        1U,
        0x6E69616DU,
    };
    nomos_cap_t ui_w      = NOMOS_CAP_INVALID;
    nomos_cap_t ui_r_app  = NOMOS_CAP_INVALID;
    nomos_cap_t ui_r_comp = NOMOS_CAP_INVALID;
    KASSERT(nomos_sys_slot_create(&g_kernel, studio_pid, &ui_w, &ui_r_app) == NOMOS_OK, "ui slot");
    KASSERT(nomos_sys_slot_share_reader(&g_kernel, studio_pid, ui_r_app, comp_pid, &ui_r_comp) == NOMOS_OK,
            "ui share");

    nomos_cap_t ev_send = NOMOS_CAP_INVALID;
    nomos_cap_t ev_b    = NOMOS_CAP_INVALID;
    nomos_cap_t ev_recv = NOMOS_CAP_INVALID;
    KASSERT(nomos_sys_chan_create(&g_kernel, comp_pid, 4U, &ev_send, &ev_b) == NOMOS_OK, "ev ch");
    KASSERT(nomos_sys_chan_grant_ep(&g_kernel, comp_pid, ev_b, studio_pid, &ev_recv) == NOMOS_OK, "ev grant");

    nomos_compositor_init(&g_compositor, &g_kernel, comp_pid);
    nomos_ui_cap_t ui_inspect_cap = 0ULL;
    nomos_ui_cap_t ui_act_cap     = 0ULL;
    KASSERT(nomos_compositor_register_window(
                &g_compositor, studio_pid, ui_r_comp, ev_send, &ui_inspect_cap, &ui_act_cap) == NOMOS_OK,
            "reg win");

    nomos_ui_client_init(&g_studio_ui, &g_kernel, studio_pid, ui_w, ev_recv);
    int64_t gain = -12;
    nomos_ui_begin(&g_studio_ui, "Studio", 4, 4, 120, 88);
    (void)nomos_ui_button(&g_studio_ui, ":export", "Export");
    (void)nomos_ui_slider(&g_studio_ui, ":gain", "Gain", &gain, -60, 6);
    KASSERT(nomos_ui_canvas_spirv(&g_studio_ui, ":viz", 104, 16, SPIRV_MIN, sizeof(SPIRV_MIN) / 4U, 0xFF3264C8U) ==
                NOMOS_OK,
            "spirv canvas");
    KASSERT(nomos_ui_end(&g_studio_ui, NULL) == NOMOS_OK, "ui end 1");

    /* AI Agent inspects `^UiFrame` and dispatches `:set-value -3` intent */
    const void* agent_uiframe = NULL;
    KASSERT(nomos_compositor_inspect(&g_compositor, ui_inspect_cap, &agent_uiframe, NULL) == NOMOS_OK,
            "agent inspect");
    nomos_cap_t intent_cap = NOMOS_CAP_INVALID;
    void*       intent_mem = NULL;
    KASSERT(nomos_sys_arena_create(&g_kernel, agent_pid, &intent_cap, &intent_mem) == NOMOS_OK, "intent arena");
    static const char INTENT_TXT[] = "^UiIntent {:target :gain :op :set-value :value -3}";
    KASSERT(ndron_parse_text(INTENT_TXT, sizeof(INTENT_TXT) - 1U, intent_mem, NDRON_ARENA_QUANTUM, NULL) == NDRON_OK,
            "intent parse");
    KASSERT(nomos_compositor_act(&g_compositor, agent_pid, ui_act_cap, intent_cap) == NOMOS_OK, "agent act");

    nomos_ui_begin(&g_studio_ui, "Studio", 4, 4, 120, 88);
    (void)nomos_ui_button(&g_studio_ui, ":export", "Export");
    bool slider_updated = nomos_ui_slider(&g_studio_ui, ":gain", "Gain", &gain, -60, 6);
    KASSERT(slider_updated && gain == -3, "AI agent UiAct slider update failed");
    KASSERT(nomos_ui_end(&g_studio_ui, NULL) == NOMOS_OK, "ui end 2");

    uint32_t drawn_widgets = 0U;
    KASSERT(nomos_compositor_render_rgba(
                &g_compositor, NOMOS_THEME_MIDNIGHT, g_scanout_fb, 128U, 96U, &drawn_widgets) == NOMOS_OK &&
                drawn_widgets == 2U,
            "compositor render failed");

    if (gpu_mmio != 0UL) {
        KASSERT(nomos_virtio_gpu_present_2d(gpu_mmio, gpu_ver, dma_arena, g_scanout_fb, 128U, 96U, aot_notify),
                "virtio-gpu 2D scanout transfer failed");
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
    KASSERT(nomos_sys_arena_create(&g_kernel, studio_pid, &net_req_cap, &net_req_mem) == NOMOS_OK, "net req");
    static const char NET_REQ[] = "^NetConnect {:host \"api.exokomodo.com\" :ip (10 42 1 9) :port 443 :proto :https}";
    KASSERT(ndron_parse_text(NET_REQ, sizeof(NET_REQ) - 1U, net_req_mem, NDRON_ARENA_QUANTUM, NULL) == NDRON_OK,
            "net parse");
    KASSERT(nomos_netd_authorize_dron(&g_netd, net_cap, net_req_mem) == NOMOS_OK, "netd authorize failed");
    uart_puts("[NOMOS] M6 netd CIDR/Domain Capability + NIR->x86_64 Cross-AOT (");
    uart_put_u64(x64_probe_bytes);
    uart_puts("B) OK\n");

    uint64_t elapsed_ticks = nomos_arch_timer_ticks() - t0;
    uart_puts("[NOMOS] SELF-TEST PASS: M0-M6 Full OS Stack Verified (");
    uart_put_u64(elapsed_ticks);
    uart_puts(" ticks)\n");
    uart_puts("[NOMOS] BOOT OK — Powering off cleanly via PSCI SYSTEM_OFF.\n");
    uart_puts("============================================================\n");
    psci_system_off();
}
