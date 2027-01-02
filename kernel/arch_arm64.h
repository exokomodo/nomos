#ifndef NOMOS_KERNEL_ARCH_ARM64_H
#define NOMOS_KERNEL_ARCH_ARM64_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/**
 * ARMv8-A (aarch64) EL1 Hardware Abstraction Layer (M1 Phase 2):
 *  - 3-level Stage-1 EL1 MMU Page Tables (39-bit VA, 4 KB L3 fine pages backing 16 KB Arenas)
 *  - Hardware W^X CodeArena PTE transition (RW + PXN/UXN -> RO + Executable + TLB/ICache sync)
 *  - Hardware Arena PTE unmapping & VBAR_EL1 Exception Vector Table (SVC #0 syscalls + Data Abort)
 *  - ARM Generic Timer monotonic counter & AAPCS64 kernel thread context switching
 */

/* ARMv8 Page Table Descriptor Bits (4 KB Granule) */
#define ARM64_PTE_VALID (1ULL << 0)
#define ARM64_PTE_TABLE (1ULL << 1) /* L1/L2 -> next-level table */
#define ARM64_PTE_PAGE (1ULL << 1)  /* L3 4 KB page */
#define ARM64_PTE_ATTR_DEVICE (0ULL << 2)
#define ARM64_PTE_ATTR_NORMAL (1ULL << 2)
#define ARM64_PTE_AP_RW_EL1 (0ULL << 6)
#define ARM64_PTE_AP_RO_EL1 (2ULL << 6)
#define ARM64_PTE_SH_INNER (3ULL << 8)
#define ARM64_PTE_AF (1ULL << 10)
#define ARM64_PTE_PXN (1ULL << 53)
#define ARM64_PTE_UXN (1ULL << 54)
#define ARM64_PTE_XN (ARM64_PTE_PXN | ARM64_PTE_UXN)

/* Syscall IDs dispatched through hardware `svc #0` -> VBAR_EL1 */
#define NOMOS_SVC_GET_TIMER_TICKS 1ULL
#define NOMOS_SVC_THREAD_YIELD 2ULL
#define NOMOS_SVC_GET_SVC_COUNT 3ULL

typedef struct nomos_trap_frame {
    uint64_t x[19]; /* x0 .. x18 */
    uint64_t fp;    /* x29 */
    uint64_t lr;    /* x30 */
    uint64_t pad;   /* 16-byte stack alignment */
} nomos_trap_frame_t;

/* Page tables (4 KB aligned) covering 0x0000_0000 .. 0x7FFF_FFFF (MMIO + 1 GB RAM) */
static uint64_t g_mmu_l1[512] __attribute__((aligned(4096)));
static uint64_t g_mmu_l2_ram[512] __attribute__((aligned(4096)));
/* Fine 4 KB L3 table splitting the 2 MB L2 slice that holds our W^X CodeArenas & Guard Arena */
static uint64_t  g_mmu_l3_fine[512] __attribute__((aligned(4096)));
static uintptr_t g_fine_l2_base = 0U;

/* Hardware trap telemetry & recoverable MMU fault probe state */
static volatile uint64_t g_svc_dispatch_count = 0ULL;
static volatile bool     g_expect_mmu_fault   = false;
static volatile uint64_t g_mmu_fault_count    = 0ULL;
static volatile uint64_t g_last_fault_far     = 0ULL;
static volatile uint64_t g_last_fault_ec      = 0ULL;

/* Cooperative / preemptible thread scheduler state */
#define NOMOS_MAX_KTHREADS 8U
#define NOMOS_KTHREAD_STACK_BYTES 16384U

typedef void (*nomos_kthread_fn_t)(void* arg);

typedef struct nomos_kthread {
    bool               active;
    bool               finished;
    uint64_t           sp;
    nomos_kthread_fn_t entry;
    void*              arg;
} nomos_kthread_t;

static uint8_t         g_kthread_stacks[NOMOS_MAX_KTHREADS][NOMOS_KTHREAD_STACK_BYTES] __attribute__((aligned(16)));
static nomos_kthread_t g_kthreads[NOMOS_MAX_KTHREADS];
static uint32_t        g_current_kthread = 0U;
static uint32_t        g_kthread_total   = 1U;

/* Assembly routines defined below */
extern __attribute__((visibility("hidden"))) const uint8_t _nomos_vector_table[];
__attribute__((visibility("hidden"))) void                 nomos_arch_cpu_switch(uint64_t* prev_sp, uint64_t next_sp);
__attribute__((visibility("hidden"))) void                 nomos_kthread_trampoline(void);

__asm__(
    /* AAPCS64 callee-saved context switch: saves x19..x30 + sp, restores next thread */
    ".global nomos_arch_cpu_switch\n"
    "nomos_arch_cpu_switch:\n"
    "    sub sp, sp, #96\n"
    "    stp x19, x20, [sp, #0]\n"
    "    stp x21, x22, [sp, #16]\n"
    "    stp x23, x24, [sp, #32]\n"
    "    stp x25, x26, [sp, #48]\n"
    "    stp x27, x28, [sp, #64]\n"
    "    stp x29, x30, [sp, #80]\n"
    "    mov x9, sp\n"
    "    str x9, [x0]\n"
    "    mov sp, x1\n"
    "    ldp x19, x20, [sp, #0]\n"
    "    ldp x21, x22, [sp, #16]\n"
    "    ldp x23, x24, [sp, #32]\n"
    "    ldp x25, x26, [sp, #48]\n"
    "    ldp x27, x28, [sp, #64]\n"
    "    ldp x29, x30, [sp, #80]\n"
    "    add sp, sp, #96\n"
    "    ret\n"

    ".global nomos_kthread_trampoline\n"
    "nomos_kthread_trampoline:\n"
    "    mov x0, x20\n"
    "    blr x19\n"
    "    bl  nomos_kthread_exit_current\n"
    "1:  wfi\n"
    "    b   1b\n"

    /* 2 KB-aligned ARMv8 EL1 Exception Vector Table (VBAR_EL1) */
    ".balign 2048\n"
    ".global _nomos_vector_table\n"
    "_nomos_vector_table:\n"
    /* 0x000: Current EL with SP0 — Synchronous */
    "    b _nomos_sync_common\n"
    ".balign 128\n"
    /* 0x080: Current EL with SP0 — IRQ */
    "    eret\n"
    ".balign 128\n"
    /* 0x100: Current EL with SP0 — FIQ */
    "    eret\n"
    ".balign 128\n"
    /* 0x180: Current EL with SP0 — SError */
    "    eret\n"
    ".balign 128\n"
    /* 0x200: Current EL with SPx (EL1h) — Synchronous (SVC #0 + Data/Inst Aborts!) */
    "    b _nomos_sync_common\n"
    ".balign 128\n"
    /* 0x280: Current EL with SPx — IRQ */
    "    eret\n"
    ".balign 128\n"
    /* 0x300: Current EL with SPx — FIQ */
    "    eret\n"
    ".balign 128\n"
    /* 0x380: Current EL with SPx — SError */
    "    eret\n"
    ".balign 128\n"
    /* 0x400: Lower EL (EL0 AArch64) — Synchronous */
    "    b _nomos_sync_common\n"
    ".balign 128\n"
    "    eret\n"
    ".balign 128\n"
    "    eret\n"
    ".balign 128\n"
    "    eret\n"

    "_nomos_sync_common:\n"
    "    sub sp, sp, #176\n"
    "    stp x0,  x1,  [sp, #0]\n"
    "    stp x2,  x3,  [sp, #16]\n"
    "    stp x4,  x5,  [sp, #32]\n"
    "    stp x6,  x7,  [sp, #48]\n"
    "    stp x8,  x9,  [sp, #64]\n"
    "    stp x10, x11, [sp, #80]\n"
    "    stp x12, x13, [sp, #96]\n"
    "    stp x14, x15, [sp, #112]\n"
    "    stp x16, x17, [sp, #128]\n"
    "    stp x18, x29, [sp, #144]\n"
    "    str x30,      [sp, #160]\n"
    "    mov x0, sp\n"
    "    mrs x1, esr_el1\n"
    "    mrs x2, elr_el1\n"
    "    mrs x3, far_el1\n"
    "    bl  nomos_trap_handler_c\n"
    "    msr elr_el1, x0\n"
    "    ldp x0,  x1,  [sp, #0]\n"
    "    ldp x2,  x3,  [sp, #16]\n"
    "    ldp x4,  x5,  [sp, #32]\n"
    "    ldp x6,  x7,  [sp, #48]\n"
    "    ldp x8,  x9,  [sp, #64]\n"
    "    ldp x10, x11, [sp, #80]\n"
    "    ldp x12, x13, [sp, #96]\n"
    "    ldp x14, x15, [sp, #112]\n"
    "    ldp x16, x17, [sp, #128]\n"
    "    ldp x18, x29, [sp, #144]\n"
    "    ldr x30,      [sp, #160]\n"
    "    add sp, sp, #176\n"
    "    eret\n");

inline static uint64_t nomos_arch_timer_ticks(void) {
    uint64_t pct = 0ULL;
    __asm__ volatile("isb; mrs %0, cntpct_el0" : "=r"(pct));
    return pct;
}

inline static uint64_t nomos_arch_timer_freq(void) {
    uint64_t frq = 0ULL;
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(frq));
    return frq;
}

static void nomos_kthread_schedule_yield(void) {
    if (g_kthread_total <= 1U) {
        return;
    }
    uint32_t prev = g_current_kthread;
    uint32_t next = prev;
    for (uint32_t step = 1U; step <= NOMOS_MAX_KTHREADS; ++step) {
        uint32_t cand = (prev + step) % NOMOS_MAX_KTHREADS;
        if (g_kthreads[cand].active && !g_kthreads[cand].finished) {
            next = cand;
            break;
        }
    }
    if (next != prev) {
        g_current_kthread = next;
        nomos_arch_cpu_switch(&g_kthreads[prev].sp, g_kthreads[next].sp);
    }
}

void nomos_kthread_exit_current(void) {
    g_kthreads[g_current_kthread].finished = true;
    nomos_kthread_schedule_yield();
}

static uint32_t nomos_kthread_spawn(nomos_kthread_fn_t fn, void* arg) {
    for (uint32_t i = 1U; i < NOMOS_MAX_KTHREADS; ++i) {
        if (!g_kthreads[i].active) {
            g_kthreads[i].active   = true;
            g_kthreads[i].finished = false;
            g_kthreads[i].entry    = fn;
            g_kthreads[i].arg      = arg;

            uint64_t  stack_top = (uint64_t)(uintptr_t)&g_kthread_stacks[i][NOMOS_KTHREAD_STACK_BYTES];
            uint64_t* frame     = (uint64_t*)(uintptr_t)(stack_top - 96ULL);
            for (int r = 0; r < 12; ++r) {
                frame[r] = 0ULL;
            }
            frame[0]         = (uint64_t)(uintptr_t)fn;                       /* x19 = entry fn */
            frame[1]         = (uint64_t)(uintptr_t)arg;                      /* x20 = arg */
            frame[11]        = (uint64_t)(uintptr_t)nomos_kthread_trampoline; /* x30 = LR */
            g_kthreads[i].sp = (uint64_t)(uintptr_t)frame;
            g_kthread_total++;
            return i;
        }
    }
    return 0U;
}

/* Invokes a real hardware `svc #0` trap through VBAR_EL1 */
inline static uint64_t nomos_invoke_svc0(uint64_t sysno) {
    register uint64_t x8 __asm__("x8") = sysno;
    register uint64_t x0 __asm__("x0") = 0ULL;
    __asm__ volatile("svc #0" : "+r"(x0) : "r"(x8) : "memory");
    return x0;
}

uint64_t nomos_trap_handler_c(nomos_trap_frame_t* frame, uint64_t esr, uint64_t elr, uint64_t far) {
    uint64_t ec = (esr >> 26U) & 0x3FULL;

    /* EC 0x15: SVC instruction execution in AArch64 state */
    if (ec == 0x15ULL) {
        g_svc_dispatch_count++;
        uint64_t sysno = frame->x[8];
        switch (sysno) {
        case NOMOS_SVC_GET_TIMER_TICKS:
            frame->x[0] = nomos_arch_timer_ticks();
            break;
        case NOMOS_SVC_THREAD_YIELD:
            nomos_kthread_schedule_yield();
            frame->x[0] = 0ULL;
            break;
        case NOMOS_SVC_GET_SVC_COUNT:
            frame->x[0] = g_svc_dispatch_count;
            break;
        default:
            frame->x[0] = UINT64_MAX;
            break;
        }
        return elr;
    }

    /* EC 0x24 / 0x25 (Data Abort) or 0x20 / 0x21 (Instruction Abort) */
    if ((ec == 0x25ULL || ec == 0x24ULL || ec == 0x21ULL) && g_expect_mmu_fault) {
        g_mmu_fault_count++;
        g_last_fault_far   = far;
        g_last_fault_ec    = ec;
        g_expect_mmu_fault = false;
        /* Skip faulting 4-byte ARM64 instruction to resume isolation verification */
        return elr + 4ULL;
    }

    /* Unexpected synchronous fault: report and power off */
    extern void nomos_arch_report_fatal_fault(uint64_t ec, uint64_t esr, uint64_t elr, uint64_t far);
    nomos_arch_report_fatal_fault(ec, esr, elr, far);
    return elr;
}

static void dcache_clean_inval_range(const void* start, size_t len) {
    uintptr_t p   = (uintptr_t)start & ~63UL;
    uintptr_t end = (uintptr_t)start + len;
    for (; p < end; p += 64UL) {
        __asm__ volatile("dc civac, %0" : : "r"(p) : "memory");
    }
    __asm__ volatile("dsb ish" : : : "memory");
}

static bool nomos_arch_init_vectors_and_mmu(
    uintptr_t fine_region_addr, const void* bss_lo, const void* bss_hi, const void* stack_lo, size_t stack_bytes) {
    /* 1. Install VBAR_EL1 Exception Vector Table */
    g_kthreads[0].active = true;
    __asm__ volatile("msr vbar_el1, %0; isb" : : "r"((uintptr_t)_nomos_vector_table) : "memory");

    /* Check 4 KB Stage-1 granule support in ID_AA64MMFR0_EL1[3:0] (0x0 = supported) */
    uint64_t mmfr0 = 0ULL;
    __asm__ volatile("mrs %0, id_aa64mmfr0_el1" : "=r"(mmfr0));
    if ((mmfr0 & 0xFULL) == 0xFULL) {
        return false;
    }

    /*
     * 2. Build 1:1 Identity Stage-1 Page Tables:
     *    - L1[0] (0x0000_0000 .. 0x3FFF_FFFF): 1 GB Device-nGnRnE block (UART + VirtIO MMIO, XN)
     *    - L1[1] (0x4000_0000 .. 0x7FFF_FFFF): Table -> 512 x 2 MB Normal WB Cacheable RAM blocks
     *    - Split the 2 MB L2 slot containing `fine_region_addr` into 512 x 4 KB L3 pages so
     *      individual 16 KB Arenas & CodeArenas enforce hardware W^X and page-unmap faults!
     */
    for (size_t i = 0U; i < 512U; ++i) {
        g_mmu_l1[i]    = 0ULL;
        uint64_t pa_2m = 0x40000000ULL + ((uint64_t)i << 21U);
        g_mmu_l2_ram[i] =
            pa_2m | ARM64_PTE_VALID | ARM64_PTE_ATTR_NORMAL | ARM64_PTE_AP_RW_EL1 | ARM64_PTE_SH_INNER | ARM64_PTE_AF;
    }

    g_mmu_l1[0] =
        0x00000000ULL | ARM64_PTE_VALID | ARM64_PTE_ATTR_DEVICE | ARM64_PTE_AP_RW_EL1 | ARM64_PTE_AF | ARM64_PTE_XN;
    g_mmu_l1[1] = ((uint64_t)(uintptr_t)g_mmu_l2_ram) | ARM64_PTE_VALID | ARM64_PTE_TABLE;

    uint32_t fine_l2_idx = (uint32_t)((fine_region_addr - 0x40000000UL) >> 21U);
    g_fine_l2_base       = 0x40000000UL + ((uintptr_t)fine_l2_idx << 21U);
    for (size_t p = 0U; p < 512U; ++p) {
        uint64_t pa_4k   = (uint64_t)g_fine_l2_base + ((uint64_t)p << 12U);
        g_mmu_l3_fine[p] = pa_4k | ARM64_PTE_VALID | ARM64_PTE_PAGE | ARM64_PTE_ATTR_NORMAL | ARM64_PTE_AP_RW_EL1 |
                           ARM64_PTE_SH_INNER | ARM64_PTE_AF;
    }
    g_mmu_l2_ram[fine_l2_idx] = ((uint64_t)(uintptr_t)g_mmu_l3_fine) | ARM64_PTE_VALID | ARM64_PTE_TABLE;

    dcache_clean_inval_range(g_mmu_l1, sizeof(g_mmu_l1));
    dcache_clean_inval_range(g_mmu_l2_ram, sizeof(g_mmu_l2_ram));
    dcache_clean_inval_range(g_mmu_l3_fine, sizeof(g_mmu_l3_fine));
    if ((uintptr_t)bss_hi > (uintptr_t)bss_lo) {
        dcache_clean_inval_range(bss_lo, (size_t)((uintptr_t)bss_hi - (uintptr_t)bss_lo));
    }
    if (stack_lo != NULL && stack_bytes > 0U) {
        dcache_clean_inval_range(stack_lo, stack_bytes);
    }

    /* Attr0 = 0x00 (Device-nGnRnE), Attr1 = 0xFF (Normal Inner/Outer WB RW-Alloc) */
    uint64_t mair = 0x000000000000FF00ULL;
    /* T0SZ=25 (39-bit VA), IRGN0=01, ORGN0=01, SH0=11, TG0=00 (4KB), IPS=010 (40-bit PA) */
    uint64_t tcr = 25ULL | (1ULL << 8U) | (1ULL << 10U) | (3ULL << 12U) | (2ULL << 32U);

    /*
     * ARMv8 Break-Before-Make MMU transition inside a single register-only assembly block
     * so zero C stack loads/stores occur while SCTLR_EL1.M is transiently 0.
     */
    uint64_t tmp_sctlr = 0ULL;
    __asm__ volatile("mrs %0, sctlr_el1\n"
                     "bic %0, %0, #1\n"
                     "bic %0, %0, #(1 << 2)\n"
                     "msr sctlr_el1, %0\n"
                     "isb\n"
                     "msr mair_el1, %1\n"
                     "msr tcr_el1, %2\n"
                     "msr ttbr0_el1, %3\n"
                     "isb\n"
                     "tlbi vmalle1\n"
                     "ic iallu\n"
                     "dsb ish\n"
                     "isb\n"
                     "orr %0, %0, #1\n"
                     "orr %0, %0, #(1 << 2)\n"
                     "orr %0, %0, #(1 << 12)\n"
                     "msr sctlr_el1, %0\n"
                     "isb\n"
                     : "=&r"(tmp_sctlr)
                     : "r"(mair), "r"(tcr), "r"((uint64_t)(uintptr_t)g_mmu_l1)
                     : "memory");
    return true;
}

/* Updates 4 x 4 KB L3 PTEs (one 16 KB Arena) inside `g_fine_l2_base` and flushes TLB/ICache */
static bool nomos_arch_protect_16k_arena(uintptr_t addr_16k, bool readable, bool writable, bool executable) {
    if ((addr_16k & 0x3FFFUL) != 0UL || addr_16k < g_fine_l2_base ||
        addr_16k + 16384UL > g_fine_l2_base + (2UL << 20U)) {
        return false;
    }
    if (writable && executable) {
        /* Strict W^X hardware invariant: reject RWX requests unconditionally! */
        return false;
    }
    uint32_t first_p = (uint32_t)((addr_16k - g_fine_l2_base) >> 12U);
    for (uint32_t i = 0U; i < 4U; ++i) {
        uintptr_t va = addr_16k + ((uintptr_t)i << 12U);
        if (!readable) {
            g_mmu_l3_fine[first_p + i] = 0ULL; /* Unmapped -> hardware Translation Fault! */
        } else {
            uint64_t pte = (uint64_t)va | ARM64_PTE_VALID | ARM64_PTE_PAGE | ARM64_PTE_ATTR_NORMAL |
                           ARM64_PTE_SH_INNER | ARM64_PTE_AF;
            pte |= writable ? ARM64_PTE_AP_RW_EL1 : ARM64_PTE_AP_RO_EL1;
            if (!executable) {
                pte |= ARM64_PTE_XN;
            }
            g_mmu_l3_fine[first_p + i] = pte;
        }
        __asm__ volatile("dsb ishst; tlbi vaae1is, %0" : : "r"(va >> 12U) : "memory");
    }
    __asm__ volatile("dsb ish" : : : "memory");
    if (executable) {
        __asm__ volatile("ic iallu; dsb ish" : : : "memory");
    }
    __asm__ volatile("isb" : : : "memory");
    return true;
}

#endif /* NOMOS_KERNEL_ARCH_ARM64_H */
