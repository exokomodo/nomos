/**
 * Nomos Bare-Metal aarch64 Boot Orchestrator (`kmain.c`, M0 - M12).
 *
 * Semantically factored across standalone freestanding translation units:
 *  - `kstring.h` / `.c`        : Freestanding C23 memory intrinsics & string/number formatting
 *  - `uart_pl011.h` / `.c`     : PL011 UART0 MMIO console, PSCI poweroff, & `KASSERT` panic handler
 *  - `mmu_arm64.h` / `.c`      : Stage-1 EL1/EL0 ASID page tables, W^X 16 KB Arenas, & `compilerd`
 *  - `trap_gic_arm64.h` / `.c` : `VBAR_EL1` vectors, `svc #0`, EL0 fault containment, & GICv2/v3 timer
 *  - `kthread.h` / `.c`        : AAPCS64 cooperative & hardware-preemptive kernel thread scheduler
 *  - `blk_persist.c`           : `virtio-blk` sector DMA & crash-safe `BLAKE3` store checkpoint glue
 *  - `term_repl.h` / `.c`      : Reflowing `nsh` scrollback, multi-line DRON printer, & `Bred -> EL0`
 *  - `desktop_session.h` / `.c`: 4-workspace tiling/floating WM bring-up & 60 Hz Retina desktop loop
 */

#include "desktop_session.h"
#include "kernel_state.h"
#include "kstring.h"
#include "kthread.h"
#include "mmu_arm64.h"
#include "term_repl.h"
#include "trap_gic_arm64.h"
#include "uart_pl011.h"

/* 16 KB-aligned physical Arena slab pool (80 usable slabs + 1 pad slab for UEFI load base) */
static uint8_t g_phys_arena_pool[81U * NDRON_ARENA_QUANTUM] __attribute__((aligned(NDRON_ARENA_QUANTUM)));

/* 34 x 16 KB fine-grained MMU pool (guarantees >= 16 contiguous 16 KB Arenas in one 2 MB L2 slice) */
static uint8_t g_fine_mmu_pool[34U * NDRON_ARENA_QUANTUM] __attribute__((aligned(NDRON_ARENA_QUANTUM)));

/* 128 KB 16-byte-aligned kernel boot stack */
uint8_t g_kernel_boot_stack[131072] __attribute__((aligned(16)));

extern uint8_t __bss_start[];
extern uint8_t __bss_end[];

static volatile uint64_t g_worker_thread_checksum = 0ULL;
static volatile uint32_t g_preempt_progress_a     = 0U;
static volatile uint32_t g_preempt_progress_b     = 0U;

static void worker_strand_entry(void* arg) {
    uint64_t id = (uint64_t)(uintptr_t)arg;
    for (uint64_t step = 1ULL; step <= 3ULL; ++step) {
        g_worker_thread_checksum += id * 100ULL + step;
        (void)nomos_invoke_svc0(NOMOS_SVC_THREAD_YIELD);
    }
}

static void preempt_spinner_entry(void* arg) {
    uint64_t           which    = (uint64_t)(uintptr_t)arg;
    volatile uint32_t* my_prog  = (which == 1ULL) ? &g_preempt_progress_a : &g_preempt_progress_b;
    uint64_t           seen_irq = g_timer_irq_count;
    for (uint32_t step = 1U; step <= 2U; ++step) {
        while (g_timer_irq_count == seen_irq) {
            __asm__ volatile("" : : : "memory");
        }
        seen_irq = g_timer_irq_count;
        *my_prog = step;
    }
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
    uart_puts("[NOMOS] Nomos C23 Operating System v0.6.0 (M0-M13 Persistent BLAKE3 OS)\n");
    uart_puts("[NOMOS] Arch: aarch64 | EL=");
    uart_put_u64((current_el >> 2U) & 3ULL);
    uart_puts(" | MIDR=");
    uart_put_hex64(midr);
    uart_puts(" | ArenaQuantum=16384B\n");

    const uintptr_t qmask               = (uintptr_t)(NDRON_ARENA_QUANTUM - 1UL);
    uintptr_t       p0                  = ((uintptr_t)g_fine_mmu_pool + qmask) & ~qmask;
    uintptr_t       fine_base           = ((p0 >> 21U) == ((p0 + 15UL * NDRON_ARENA_QUANTUM - 1UL) >> 21U))
                                              ? p0
                                              : ((p0 + (2UL << 20U)) & ~((2UL << 20U) - 1UL));
    uintptr_t       code_slot_probe     = fine_base + 0UL * NDRON_ARENA_QUANTUM;
    uintptr_t       code_slot_notify    = fine_base + 1UL * NDRON_ARENA_QUANTUM;
    uintptr_t       guard_arena_addr    = fine_base + 2UL * NDRON_ARENA_QUANTUM;
    uintptr_t       el0_code_arena      = fine_base + 3UL * NDRON_ARENA_QUANTUM;
    uintptr_t       el0_stack_arena     = fine_base + 4UL * NDRON_ARENA_QUANTUM;
    uintptr_t       el0_ro_dron_arena   = fine_base + 5UL * NDRON_ARENA_QUANTUM;
    uintptr_t       el0_peer_priv_arena = fine_base + 6UL * NDRON_ARENA_QUANTUM;
    uintptr_t       el0_pkg_code_arena  = fine_base + 7UL * NDRON_ARENA_QUANTUM;
    uintptr_t       el0_pkg_stack_arena = fine_base + 8UL * NDRON_ARENA_QUANTUM;
    uintptr_t       el0_pkg_heap_arena  = fine_base + 9UL * NDRON_ARENA_QUANTUM;
    uintptr_t       el0_pkg_guard_arena = fine_base + 10UL * NDRON_ARENA_QUANTUM;
    uintptr_t       el0_ipc_tx_code     = fine_base + 11UL * NDRON_ARENA_QUANTUM;
    uintptr_t       el0_ipc_tx_stack    = fine_base + 12UL * NDRON_ARENA_QUANTUM;
    uintptr_t       el0_ipc_rx_code     = fine_base + 13UL * NDRON_ARENA_QUANTUM;
    uintptr_t       el0_ipc_rx_stack    = fine_base + 14UL * NDRON_ARENA_QUANTUM;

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

    /* Initialize CSpace & 80 x 16 KB Physical Arenas */
    uint32_t  init_pid      = 0U;
    uintptr_t slabs_addr    = ((uintptr_t)g_phys_arena_pool + qmask) & ~qmask;
    void*     aligned_slabs = (void*)slabs_addr;
    KASSERT(nomos_kernel_init(&g_kernel, aligned_slabs, 80U, &init_pid) == NOMOS_OK, "nomos_kernel_init failed");

    uint32_t store_pid = 0U, comp_pid = 0U, nsh_pid = 0U, drv_pid = 0U, agent_pid = 0U;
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

    uint8_t x64_code_probe[1024];
    size_t  x64_probe_bytes = 0U;
    KASSERT(nomos_aot_compile_x86_64(&probe_nir, x64_code_probe, sizeof(x64_code_probe), &x64_probe_bytes) ==
                NOMOS_AOT_OK,
            "M6 NIR->x86_64 cross-AOT failed");

    uintptr_t blk_mmio                          = 0UL;
    uint32_t  blk_ver                           = 0U;
    uintptr_t gpu_mmio                          = 0UL;
    uint32_t  gpu_ver                           = 0U;
    uintptr_t input_mmios[NOMOS_MAX_INPUT_DEVS] = {0};
    uint32_t  input_vers[NOMOS_MAX_INPUT_DEVS]  = {0};
    uint32_t  input_dev_count                   = 0U;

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
            } else if (dev_id == VIRTIO_DEV_INPUT && input_dev_count < NOMOS_MAX_INPUT_DEVS) {
                input_mmios[input_dev_count] = slot_base;
                input_vers[input_dev_count]  = ver;
                input_dev_count++;
            }
        }
    }

    nomos_cap_t blk_dma_cap   = NOMOS_CAP_INVALID;
    void*       blk_dma_arena = NULL;
    KASSERT(nomos_sys_arena_create(&g_kernel, drv_pid, &blk_dma_cap, &blk_dma_arena) == NOMOS_OK, "blk dma");

    nomos_cap_t sb_cap   = NOMOS_CAP_INVALID;
    void*       sb_arena = NULL;
    KASSERT(nomos_sys_arena_create(&g_kernel, drv_pid, &sb_cap, &sb_arena) == NOMOS_OK, "sb");

    if (blk_mmio != 0UL) {
        KASSERT(nomos_virtio_blk_read_sector(blk_mmio, blk_ver, blk_dma_arena, 0ULL, sb_arena, aot_notify),
                "virtio-blk DMA failed");
        KASSERT(ndron_validate(sb_arena, 512U) == NDRON_OK, "disk superblock DRON v2 invalid");
        uart_puts("[NOMOS] virtio-blk DMA OK: zero-parse ^DiskSuperblock {:version 2027} loaded\n");
    } else {
        static const char FALLBACK_SB[] = "^DiskSuperblock {:version 2027}";
        KASSERT(ndron_parse_text(FALLBACK_SB, sizeof(FALLBACK_SB) - 1U, sb_arena, NDRON_ARENA_QUANTUM, NULL) ==
                    NDRON_OK,
                "fallback sb");
    }
    memcpy((void*)el0_ro_dron_arena, sb_arena, 512U);

    /* M3 & M11: `stored` BLAKE3 Content-Addressed DB + Cross-Reboot `virtio-blk` Journal Recovery! */
    KASSERT(nomos_store_init(&g_store, &g_kernel, store_pid) == NOMOS_OK, "store init");
    g_blk_ctx = (kernel_blk_ctx_t){
        .mmio_base  = blk_mmio,
        .mmio_ver   = blk_ver,
        .dma_arena  = blk_dma_arena,
        .aot_notify = aot_notify,
    };
    g_blk_io = (nomos_blk_io_t){
        .ctx           = &g_blk_ctx,
        .total_sectors = 1024ULL,
        .read_sector   = kernel_blk_read_cb,
        .write_sector  = kernel_blk_write_cb,
    };

    nomos_root_cap_t sys_root            = 0ULL;
    uint32_t         recovered_obj_count = 0U;
    bool             recovered_from_disk =
        (blk_mmio != 0UL &&
         nomos_store_load_block_device(&g_store, &g_blk_io, "sys-root", &sys_root, &recovered_obj_count) == NOMOS_OK);

    nomos_oid_t sb_oid;
    char        sb_hex[65];
    nomos_oid_t pkg_oid;

    if (recovered_from_disk) {
        (void)nomos_sys_cap_drop(&g_kernel, drv_pid, sb_cap);
        nomos_dl_query_t sbq;
        memset(&sbq, 0, sizeof(sbq));
        sbq.clause_count  = 1U;
        sbq.clauses[0].op = NOMOS_DL_TAG_EQ;
        memcpy(sbq.clauses[0].str_val, "DiskSuperblock", 15U);
        uint32_t sb_hits = 0U;
        KASSERT(nomos_store_query(&g_store, &sys_root, 1U, &sbq, &sb_oid, NULL, 1U, &sb_hits) == NOMOS_OK &&
                    sb_hits == 1U,
                "recovered DiskSuperblock query failed");
        nomos_blake3_hex(sb_oid.bytes, sb_hex);
        sb_hex[16] = '\0';

        nomos_dl_query_t pkq;
        memset(&pkq, 0, sizeof(pkq));
        pkq.clause_count  = 2U;
        pkq.clauses[0].op = NOMOS_DL_TAG_EQ;
        memcpy(pkq.clauses[0].str_val, "Package", 8U);
        pkq.clauses[1].op = NOMOS_DL_STR_EQ;
        memcpy(pkq.clauses[1].key, "name", 5U);
        memcpy(pkq.clauses[1].str_val, "studio", 7U);
        uint32_t pk_hits = 0U;
        KASSERT(nomos_store_query(&g_store, &sys_root, 1U, &pkq, &pkg_oid, NULL, 1U, &pk_hits) == NOMOS_OK &&
                    pk_hits >= 1U,
                "recovered studio ^Package query failed");
    } else {
        KASSERT(nomos_store_put(&g_store, drv_pid, &sb_cap, &sb_oid) == NOMOS_OK, "store put sb");
        (void)nomos_sys_cap_drop(&g_kernel, drv_pid, sb_cap);

        nomos_blake3_hex(sb_oid.bytes, sb_hex);
        sb_hex[16] = '\0';

        nomos_cap_t pkg_cap = NOMOS_CAP_INVALID;
        void*       pkg_mem = NULL;
        KASSERT(nomos_sys_arena_create(&g_kernel, init_pid, &pkg_cap, &pkg_mem) == NOMOS_OK, "pkg");
        ndron_builder_t pb;
        ndron_builder_init(&pb, pkg_mem, NDRON_ARENA_QUANTUM);
        uint32_t proot = 0U, pmap = 0U, pkv = 0U, dkv = 0U;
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

        KASSERT(nomos_store_put(&g_store, init_pid, &pkg_cap, &pkg_oid) == NOMOS_OK, "store put pkg");
        (void)nomos_sys_cap_drop(&g_kernel, init_pid, pkg_cap);
        KASSERT(nomos_store_root_create(&g_store, init_pid, "sys-root", &pkg_oid, &sys_root) == NOMOS_OK,
                "root create");
    }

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

    /* M8: True Hardware `EL0` Userspace Isolation (`ASID=1` `TTBR0_EL1`) & Preemptive GICv2/v3 Timer! */
    nomos_el0_vas_init(&g_el0_vas_app, 1U, studio_pid);
    KASSERT(nomos_el0_vas_map_16k_arena(&g_el0_vas_app, el0_stack_arena, true, true, true, false), "el0 stack");
    KASSERT(nomos_el0_vas_map_16k_arena(&g_el0_vas_app, el0_ro_dron_arena, true, true, false, false), "el0 ro dron");
    KASSERT(nomos_el0_vas_map_16k_arena(&g_el0_vas_app, el0_peer_priv_arena, false, false, false, false),
            "el0 peer unmap");
    *(volatile uint64_t*)el0_peer_priv_arena = 0xCAFEBABE12345678ULL;

    nir_module_t el0_reader_nir;
    build_el0_arena_reader_nir(&el0_reader_nir);
    size_t el0_code_bytes = 0U;
    compilerd_mint_el0_code_arena(&el0_reader_nir, &g_el0_vas_app, el0_code_arena, &el0_code_bytes);

    nomos_el0_result_t el0_ok =
        nomos_arch_exec_el0(&g_el0_vas_app, el0_code_arena, el0_stack_arena, el0_ro_dron_arena, 120ULL);
    KASSERT(!el0_ok.faulted && el0_ok.return_val == 4027ULL, "EL0 valid NIR execution failed");

    nomos_el0_result_t el0_peer_fault =
        nomos_arch_exec_el0(&g_el0_vas_app, el0_code_arena, el0_stack_arena, el0_peer_priv_arena, 0ULL);
    KASSERT(el0_peer_fault.faulted && el0_peer_fault.fault_ec == 0x24ULL &&
                el0_peer_fault.fault_far == el0_peer_priv_arena,
            "EL0 cross-process Arena Translation Fault not contained!");

    nomos_el0_result_t el0_kern_fault =
        nomos_arch_exec_el0(&g_el0_vas_app, el0_code_arena, el0_stack_arena, (uint64_t)(uintptr_t)&g_kernel, 0ULL);
    KASSERT(el0_kern_fault.faulted && el0_kern_fault.fault_ec == 0x24ULL &&
                el0_kern_fault.fault_far == (uint64_t)(uintptr_t)&g_kernel,
            "EL0 -> EL1 kernel memory Permission Fault not contained!");

    nomos_el0_result_t el0_priv_fault =
        nomos_arch_exec_el0(&g_el0_vas_app, el0_code_arena + 0x3FE0UL, el0_stack_arena, 0ULL, 0ULL);
    KASSERT(el0_priv_fault.faulted && (el0_priv_fault.fault_ec == 0x00ULL || el0_priv_fault.fault_ec == 0x18ULL),
            "EL0 privileged MRS CurrentEL trap not contained!");

    nomos_arch_init_gic_timer(hz, 250U);
    g_preempt_enabled = true;
    uint32_t pth_a    = nomos_kthread_spawn(preempt_spinner_entry, (void*)(uintptr_t)1ULL);
    uint32_t pth_b    = nomos_kthread_spawn(preempt_spinner_entry, (void*)(uintptr_t)2ULL);
    while (!g_kthreads[pth_a].finished || !g_kthreads[pth_b].finished) {
        __asm__ volatile("wfi");
    }
    g_preempt_enabled = false;
    KASSERT(g_preempt_progress_a == 2U && g_preempt_progress_b == 2U && g_timer_irq_count >= 2ULL &&
                g_preempt_switch_count >= 2ULL,
            "GIC Timer IRQ preemptive scheduling failed!");
    uart_puts("[NOMOS] M8 EL0 Isolation (ASID=1, 3 faults contained) + GICv");
    uart_put_u64(g_gic_version);
    uart_puts(" Preemptive Timer IRQs (");
    uart_put_u64(g_timer_irq_count);
    uart_puts(") OK\n");

    /* M4, M9 & M12: `nsh` Lisp-1 Shell + C23 & R7RS Scheme -> `.nir` -> `EL0` (`ASID=2`)! */
    nomos_el0_vas_init(&g_el0_vas_pkg, 2U, nsh_pid);
    KASSERT(nomos_el0_vas_map_16k_arena(&g_el0_vas_pkg, el0_pkg_stack_arena, true, true, true, false), "pkg stack");
    KASSERT(nomos_el0_vas_map_16k_arena(&g_el0_vas_pkg, el0_pkg_heap_arena, true, true, true, false), "pkg heap");
    KASSERT(nomos_el0_vas_map_16k_arena(&g_el0_vas_pkg, el0_pkg_guard_arena, false, false, false, false), "pkg guard");
    g_el0_pkg_ctx = (kernel_el0_pkg_ctx_t){
        .vas         = &g_el0_vas_pkg,
        .code_arena  = el0_pkg_code_arena,
        .stack_arena = el0_pkg_stack_arena,
        .heap_arena  = el0_pkg_heap_arena,
    };

    nomos_nsh_init(&g_nsh, &g_kernel, &g_store, nsh_pid, sys_root);
    nomos_nsh_set_nir_executor(&g_nsh, kernel_nsh_exec_nir_el0, &g_el0_pkg_ctx);
    nomos_nsh_set_persister(&g_nsh, kernel_persist_store_and_bred, NULL);
    nsh_ref_t nsh_res = 0U;
    KASSERT(nomos_nsh_eval_line(&g_nsh, "ps | filter (fn (p) (> (:pid p) 1)) | count", &nsh_res) == NSH_OK,
            "M4 nsh pipeline failed");
    KASSERT(nomos_nsh_as_int(&g_nsh, nsh_res) == 6, "M4 nsh process count mismatch");

    if (!recovered_from_disk) {
        KASSERT(nomos_nsh_eval_line(&g_nsh,
                                    "compile-c 'fib-c23 \"long fib(long n) { long a = 0; long b = 1; "
                                    "for (long i = 0; i < n; i++) { long t = a + b; a = b; b = t; } return a; }\"",
                                    &nsh_res) == NSH_OK,
                "M9 compile-c fib-c23 failed");
        KASSERT(nomos_nsh_eval_line(&g_nsh,
                                    "compile-scm 'tri-scm \"(define (tri n) (let loop ((i 1) (acc 0)) "
                                    "(if (> i n) acc (loop (+ i 1) (+ acc i)))))\"",
                                    &nsh_res) == NSH_OK,
                "M9 compile-scm tri-scm failed");
        KASSERT(nomos_nsh_eval_line(&g_nsh,
                                    "compile-c 'arena-probe \"long probe(long* mem, long idx) { "
                                    "mem[idx] = 777; return mem[idx]; }\"",
                                    &nsh_res) == NSH_OK,
                "M9 compile-c arena-probe failed");
        KASSERT(nomos_nsh_eval_line(
                    &g_nsh, "compile-c 'persist-cube \"long cube(long x) { return x * x * x; }\"", &nsh_res) == NSH_OK,
                "M11 compile-c persist-cube failed");
    }

    KASSERT(nomos_nsh_eval_line(&g_nsh, "fib-c23 12 | add 6", &nsh_res) == NSH_OK &&
                nomos_nsh_as_int(&g_nsh, nsh_res) == 150,
            "M12 direct fib-c23 failed");
    KASSERT(nomos_nsh_eval_line(&g_nsh, "100 | tri-scm", &nsh_res) == NSH_OK &&
                nomos_nsh_as_int(&g_nsh, nsh_res) == 5050,
            "M12 direct tri-scm failed");
    KASSERT(nomos_nsh_eval_line(&g_nsh, "arena-probe 128", &nsh_res) == NSH_OK &&
                nomos_nsh_as_int(&g_nsh, nsh_res) == 777,
            "M9 run-el0 in-bounds manual memory failed");
    uint64_t faults_before = g_el0_contained_faults;
    KASSERT(nomos_nsh_eval_line(&g_nsh, "arena-probe 2048", &nsh_res) == NSH_ERR_EXEC &&
                g_el0_contained_faults == faults_before + 1ULL,
            "M9 run-el0 OOB manual memory fault not contained by ASID=2 MMU!");
    KASSERT(nomos_nsh_eval_line(&g_nsh, "persist-cube 9", &nsh_res) == NSH_OK &&
                nomos_nsh_as_int(&g_nsh, nsh_res) == 729,
            "M11 persist-cube failed!");

    if (recovered_from_disk) {
        uart_puts("[NOMOS] M11 Cross-Reboot Recovery OK: BLAKE3-verified ");
        uart_put_u64(recovered_obj_count);
        uart_puts(" objects, persist-cube(9) @ EL0 => 729\n");
    }
    uart_puts("[NOMOS] M4/M9 nsh + C23/Scheme->NIR @ EL0 (ASID=2) OK: fib-c23(12)+6=150, tri-scm(100)=5050\n");

    /* M13: Cross-ASID (`ASID=3 -> ASID=4`) `EL0 <-> EL0` `svc #0` Capability Arena Move + UAF Trap! */
    uint32_t    ipc_tx_pid = 0U, ipc_rx_pid = 0U;
    nomos_cap_t ipc_tx_ep = NOMOS_CAP_INVALID, ipc_ch_b = NOMOS_CAP_INVALID, ipc_rx_ep = NOMOS_CAP_INVALID;
    KASSERT(nomos_sys_spawn(
                &g_kernel, init_pid, "el0-ipc-tx", NOMOS_CAP_INVALID, NOMOS_XFER_MOVE, &ipc_tx_pid, NULL, NULL) ==
                NOMOS_OK,
            "spawn el0-ipc-tx");
    KASSERT(nomos_sys_spawn(
                &g_kernel, init_pid, "el0-ipc-rx", NOMOS_CAP_INVALID, NOMOS_XFER_MOVE, &ipc_rx_pid, NULL, NULL) ==
                NOMOS_OK,
            "spawn el0-ipc-rx");
    KASSERT(nomos_sys_chan_create(&g_kernel, ipc_tx_pid, 4U, &ipc_tx_ep, &ipc_ch_b) == NOMOS_OK, "ipc chan");
    KASSERT(nomos_sys_chan_grant_ep(&g_kernel, ipc_tx_pid, ipc_ch_b, ipc_rx_pid, &ipc_rx_ep) == NOMOS_OK,
            "ipc chan grant");

    nomos_el0_vas_init(&g_el0_vas_ipc_tx, 3U, ipc_tx_pid);
    nomos_el0_vas_init(&g_el0_vas_ipc_rx, 4U, ipc_rx_pid);
    KASSERT(nomos_el0_vas_map_16k_arena(&g_el0_vas_ipc_tx, el0_ipc_tx_stack, true, true, true, false), "ipc tx stack");
    KASSERT(nomos_el0_vas_map_16k_arena(&g_el0_vas_ipc_rx, el0_ipc_rx_stack, true, true, true, false), "ipc rx stack");
    g_el0_ipc_ctx = (kernel_el0_ipc_ctx_t){
        .tx_pid         = ipc_tx_pid,
        .rx_pid         = ipc_rx_pid,
        .tx_ep          = ipc_tx_ep,
        .rx_ep          = ipc_rx_ep,
        .tx_code_arena  = el0_ipc_tx_code,
        .tx_stack_arena = el0_ipc_tx_stack,
        .rx_code_arena  = el0_ipc_rx_code,
        .rx_stack_arena = el0_ipc_rx_stack,
    };

    int64_t  ipc_sum    = 0;
    uint64_t ipc_uaf_ec = 0ULL;
    KASSERT(run_el0_cross_asid_ipc_demo(42, &ipc_sum, &ipc_uaf_ec, false) && ipc_sum == 469 && ipc_uaf_ec == 0x24ULL,
            "M13 EL0<->EL0 Cross-ASID svc#0 capability IPC / UAF trap failed!");
    uart_puts("[NOMOS] M13 EL0<->EL0 Cross-ASID (ASID=3->4) svc #0 Zero-Copy Arena Move + UAF Trap OK: 420+49=469\n");

    nomos_desktop_params_t dp = {
        .t0                  = t0,
        .hz                  = hz,
        .init_pid            = init_pid,
        .comp_pid            = comp_pid,
        .nsh_pid             = nsh_pid,
        .drv_pid             = drv_pid,
        .agent_pid           = agent_pid,
        .studio_pid          = studio_pid,
        .recovered_from_disk = recovered_from_disk,
        .sb_hex              = sb_hex,
        .blk_mmio            = blk_mmio,
        .gpu_mmio            = gpu_mmio,
        .gpu_ver             = gpu_ver,
        .input_mmios         = input_mmios,
        .input_vers          = input_vers,
        .input_dev_count     = input_dev_count,
        .aot_notify          = aot_notify,
        .x64_probe_bytes     = x64_probe_bytes,
        .el0_code_arena      = el0_code_arena,
        .el0_stack_arena     = el0_stack_arena,
        .el0_ro_dron_arena   = el0_ro_dron_arena,
        .el0_peer_priv_arena = el0_peer_priv_arena,
    };
    nomos_desktop_bringup_and_run(&dp);
}
