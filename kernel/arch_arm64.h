#ifndef NOMOS_KERNEL_ARCH_ARM64_H
#define NOMOS_KERNEL_ARCH_ARM64_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/**
 * ARMv8-A (aarch64) EL1/EL0 Hardware Abstraction Layer (M1 & M8):
 *  - 3-level Stage-1 MMU Page Tables (39-bit VA, 4 KB L3 fine pages backing 16 KB Arenas)
 *  - Per-Process ASID-tagged `TTBR0_EL1` User Address Spaces (`AP_RW_EL0` / `AP_RO_EL0`, `NG`, `PXN`/`UXN`)
 *  - Hardware `eret` drop to `EL0` (`CurrentEL == 0`, `SP_EL0`), `EL0 -> EL1` `svc #0` syscall gate,
 *    and non-fatal `EL0` synchronous fault containment (killing only the offending `EL0` process!)
 *  - ARM GICv2 (`0x08000000` / `0x08010000`) + Generic Virtual Timer (`CNTV`, PPI INTID 27)
 *    driving true hardware-preemptive thread context switching across `VBAR_EL1 + 0x280` & `+ 0x480`
 */

/* ARMv8 Page Table Descriptor Bits (4 KB Granule) */
#define ARM64_PTE_VALID (1ULL << 0)
#define ARM64_PTE_TABLE (1ULL << 1) /* L1/L2 -> next-level table */
#define ARM64_PTE_PAGE (1ULL << 1)  /* L3 4 KB page */
#define ARM64_PTE_ATTR_DEVICE (0ULL << 2)
#define ARM64_PTE_ATTR_NORMAL (1ULL << 2)
#define ARM64_PTE_AP_RW_EL1 (0ULL << 6) /* EL1 RW, EL0 No Access */
#define ARM64_PTE_AP_RW_EL0 (1ULL << 6) /* EL1 RW, EL0 RW */
#define ARM64_PTE_AP_RO_EL1 (2ULL << 6) /* EL1 RO, EL0 No Access */
#define ARM64_PTE_AP_RO_EL0 (3ULL << 6) /* EL1 RO, EL0 RO */
#define ARM64_PTE_SH_INNER (3ULL << 8)
#define ARM64_PTE_AF (1ULL << 10)
#define ARM64_PTE_NG (1ULL << 11) /* Non-Global: ASID-scoped in TLB */
#define ARM64_PTE_PXN (1ULL << 53)
#define ARM64_PTE_UXN (1ULL << 54)
#define ARM64_PTE_XN (ARM64_PTE_PXN | ARM64_PTE_UXN)

/* QEMU `virt` ARM GICv2 / GICv3 MMIO Addresses & Generic Virtual Timer PPI */
#define ARM64_GICD_BASE 0x08000000UL
#define ARM64_GICC_BASE 0x08010000UL
#define ARM64_GICR_BASE 0x080A0000UL
#define ARM64_GICR_SGI_BASE 0x080B0000UL
#define ARM64_GICD_CTLR 0x000U
#define ARM64_GICD_ISENABLER0 0x100U
#define ARM64_GICD_IPRIORITYR 0x400U
#define ARM64_GICD_PIDR2 0xFFE8U
#define ARM64_GICR_WAKER 0x0014U
#define ARM64_GICR_IGROUPR0 0x0080U
#define ARM64_GICR_ISENABLER0 0x0100U
#define ARM64_GICR_IPRIORITYR 0x0400U
#define ARM64_GICR_IGRPMODR0 0x0D00U
#define ARM64_GICC_CTLR 0x000U
#define ARM64_GICC_PMR 0x004U
#define ARM64_GICC_IAR 0x00CU
#define ARM64_GICC_EOIR 0x010U
#define ARM64_IRQ_VTIMER_PPI 27U

/* Syscall IDs dispatched through hardware `svc #0` -> VBAR_EL1 (+0x200 EL1 / +0x400 EL0) */
#define NOMOS_SVC_GET_TIMER_TICKS 1ULL
#define NOMOS_SVC_THREAD_YIELD 2ULL
#define NOMOS_SVC_GET_SVC_COUNT 3ULL
#define NOMOS_SVC_USER_EXIT 4ULL

/* 192-byte 16B-aligned re-entrant trap frame preserving ELR_EL1 & SPSR_EL1 per thread */
typedef struct nomos_trap_frame {
    uint64_t x[19]; /* x0 .. x18 (+0 .. +144) */
    uint64_t fp;    /* x29 (+152) */
    uint64_t lr;    /* x30 (+160) */
    uint64_t elr;   /* elr_el1 (+168) */
    uint64_t spsr;  /* spsr_el1 (+176) */
    uint64_t pad;   /* 16-byte alignment (+184 .. +192) */
} nomos_trap_frame_t;

/* Per-process ASID-tagged EL0 User Virtual Address Space */
typedef struct nomos_el0_vas {
    uint16_t asid;
    uint32_t owner_pid;
    uint64_t l1[512] __attribute__((aligned(4096)));
    uint64_t l2_ram[512] __attribute__((aligned(4096)));
    uint64_t l3_arenas[512] __attribute__((aligned(4096)));
} nomos_el0_vas_t;

typedef struct nomos_el0_result {
    bool     faulted;
    uint64_t return_val;
    uint64_t fault_ec;
    uint64_t fault_esr;
    uint64_t fault_elr;
    uint64_t fault_far;
} nomos_el0_result_t;

/* Kernel supervisor page tables (ASID 0) covering 0x0000_0000 .. 0x7FFF_FFFF */
static uint64_t  g_mmu_l1[512] __attribute__((aligned(4096)));
static uint64_t  g_mmu_l2_ram[512] __attribute__((aligned(4096)));
static uint64_t  g_mmu_l3_fine[512] __attribute__((aligned(4096)));
static uintptr_t g_fine_l2_base  = 0U;
static uint32_t  g_fine_l2_index = 0U;

/* Trap, EL0 sandbox, and GICv2 preemptive timer telemetry */
static volatile uint64_t  g_svc_dispatch_count   = 0ULL;
static volatile uint64_t  g_el0_svc_count        = 0ULL;
static volatile uint64_t  g_el0_contained_faults = 0ULL;
static volatile bool      g_expect_mmu_fault     = false;
static volatile uint64_t  g_mmu_fault_count      = 0ULL;
static volatile uint64_t  g_last_fault_far       = 0ULL;
static volatile uint64_t  g_last_fault_ec        = 0ULL;
static volatile uint64_t  g_timer_irq_count      = 0ULL;
static volatile uint64_t  g_el0_irq_count        = 0ULL;
static volatile uint64_t  g_preempt_switch_count = 0ULL;
static volatile uint64_t  g_timer_quantum_ticks  = 0ULL;
static volatile uint32_t  g_gic_version          = 2U;
static volatile bool      g_gic_irq_unmasked     = false;
static volatile bool      g_preempt_enabled      = false;
static volatile bool      g_el0_running          = false;
static uint64_t           g_el0_saved_kstack_sp  = 0ULL;
static nomos_el0_result_t g_el0_last_result;

/* Cooperative & hardware-preemptible kernel thread scheduler state */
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
__attribute__((visibility("hidden"))) void                 nomos_arch_enter_el0_asm(uint64_t  user_ttbr0,
                                                                                    uint64_t  entry_pc,
                                                                                    uint64_t  exit_stub_pc,
                                                                                    uint64_t  user_sp,
                                                                                    uint64_t  arg0,
                                                                                    uint64_t  arg1,
                                                                                    uint64_t  spsr_val,
                                                                                    uint64_t* saved_sp_out);
__attribute__((visibility("hidden"))) __attribute__((noreturn)) void nomos_arch_leave_el0_asm(uint64_t saved_sp);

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
    "    mov x0, x19\n"
    "    mov x1, x20\n"
    "    bl  nomos_kthread_invoke_body\n"
    "    bl  nomos_kthread_exit_current\n"
    "1:  wfi\n"
    "    b   1b\n"

    /* Drop from EL1 supervisor into ASID-isolated EL0 userspace via hardware `eret` */
    ".global nomos_arch_enter_el0_asm\n"
    "nomos_arch_enter_el0_asm:\n"
    "    msr daifset, #2\n"
    "    sub sp, sp, #96\n"
    "    stp x19, x20, [sp, #0]\n"
    "    stp x21, x22, [sp, #16]\n"
    "    stp x23, x24, [sp, #32]\n"
    "    stp x25, x26, [sp, #48]\n"
    "    stp x27, x28, [sp, #64]\n"
    "    stp x29, x30, [sp, #80]\n"
    "    mov x9, sp\n"
    "    str x9, [x7]\n"
    "    msr ttbr0_el1, x0\n"
    "    isb\n"
    "    msr elr_el1, x1\n"
    "    msr sp_el0, x3\n"
    "    msr spsr_el1, x6\n"
    "    mov x30, x2\n"
    "    mov x0, x4\n"
    "    mov x1, x5\n"
    "    mov x2, xzr\n"
    "    mov x3, xzr\n"
    "    mov x4, xzr\n"
    "    mov x5, xzr\n"
    "    mov x6, xzr\n"
    "    mov x7, xzr\n"
    "    mov x8, xzr\n"
    "    mov x9, xzr\n"
    "    mov x10, xzr\n"
    "    mov x11, xzr\n"
    "    mov x12, xzr\n"
    "    mov x13, xzr\n"
    "    mov x14, xzr\n"
    "    mov x15, xzr\n"
    "    mov x16, xzr\n"
    "    mov x17, xzr\n"
    "    mov x18, xzr\n"
    "    mov x19, xzr\n"
    "    mov x20, xzr\n"
    "    mov x21, xzr\n"
    "    mov x22, xzr\n"
    "    mov x23, xzr\n"
    "    mov x24, xzr\n"
    "    mov x25, xzr\n"
    "    mov x26, xzr\n"
    "    mov x27, xzr\n"
    "    mov x28, xzr\n"
    "    mov x29, xzr\n"
    "    eret\n"

    /* Unwind back to EL1 caller on EL0 exit syscall or contained EL0 fault */
    ".global nomos_arch_leave_el0_asm\n"
    "nomos_arch_leave_el0_asm:\n"
    "    mov sp, x0\n"
    "    ldp x19, x20, [sp, #0]\n"
    "    ldp x21, x22, [sp, #16]\n"
    "    ldp x23, x24, [sp, #32]\n"
    "    ldp x25, x26, [sp, #48]\n"
    "    ldp x27, x28, [sp, #64]\n"
    "    ldp x29, x30, [sp, #80]\n"
    "    add sp, sp, #96\n"
    "    ret\n"

    /* 2 KB-aligned ARMv8 EL1 Exception Vector Table (VBAR_EL1) */
    ".balign 2048\n"
    ".global _nomos_vector_table\n"
    "_nomos_vector_table:\n"
    /* 0x000: Current EL with SP0 — Synchronous */
    "    b _nomos_sync_common\n"
    ".balign 128\n"
    /* 0x080: Current EL with SP0 — IRQ */
    "    b _nomos_irq_common\n"
    ".balign 128\n"
    /* 0x100: Current EL with SP0 — FIQ */
    "    eret\n"
    ".balign 128\n"
    /* 0x180: Current EL with SP0 — SError */
    "    eret\n"
    ".balign 128\n"
    /* 0x200: Current EL with SPx (EL1h) — Synchronous */
    "    b _nomos_sync_common\n"
    ".balign 128\n"
    /* 0x280: Current EL with SPx (EL1h) — IRQ (Preemptive Generic Timer!) */
    "    b _nomos_irq_common\n"
    ".balign 128\n"
    /* 0x300: Current EL with SPx — FIQ */
    "    eret\n"
    ".balign 128\n"
    /* 0x380: Current EL with SPx — SError */
    "    eret\n"
    ".balign 128\n"
    /* 0x400: Lower EL (EL0 AArch64) — Synchronous (`svc #0` + EL0 Fault Containment!) */
    "    b _nomos_sync_common\n"
    ".balign 128\n"
    /* 0x480: Lower EL (EL0 AArch64) — IRQ (Preemptive Timer from Userspace!) */
    "    b _nomos_irq_common\n"
    ".balign 128\n"
    /* 0x500: Lower EL (EL0 AArch64) — FIQ */
    "    eret\n"
    ".balign 128\n"
    /* 0x580: Lower EL (EL0 AArch64) — SError */
    "    eret\n"

    "_nomos_sync_common:\n"
    "    sub sp, sp, #192\n"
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
    "    mrs x9,  elr_el1\n"
    "    mrs x10, spsr_el1\n"
    "    stp x30, x9,  [sp, #160]\n"
    "    str x10,      [sp, #176]\n"
    "    mov x0, sp\n"
    "    mrs x1, esr_el1\n"
    "    mov x2, x9\n"
    "    mrs x3, far_el1\n"
    "    bl  nomos_trap_handler_c\n"
    "    msr daifset, #2\n"
    "    ldr x10,      [sp, #176]\n"
    "    msr elr_el1,  x0\n"
    "    msr spsr_el1, x10\n"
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
    "    add sp, sp, #192\n"
    "    eret\n"

    "_nomos_irq_common:\n"
    "    sub sp, sp, #192\n"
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
    "    mrs x9,  elr_el1\n"
    "    mrs x10, spsr_el1\n"
    "    stp x30, x9,  [sp, #160]\n"
    "    str x10,      [sp, #176]\n"
    "    mov x0, sp\n"
    "    bl  nomos_irq_handler_c\n"
    "    msr daifset, #2\n"
    "    ldp x30, x9,  [sp, #160]\n"
    "    ldr x10,      [sp, #176]\n"
    "    msr elr_el1,  x9\n"
    "    msr spsr_el1, x10\n"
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
    "    add sp, sp, #192\n"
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

static void dcache_clean_inval_range(const void* start, size_t len) {
    uintptr_t p   = (uintptr_t)start & ~63UL;
    uintptr_t end = (uintptr_t)start + len;
    for (; p < end; p += 64UL) {
        __asm__ volatile("dc civac, %0" : : "r"(p) : "memory");
    }
    __asm__ volatile("dsb ish" : : : "memory");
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

void nomos_kthread_invoke_body(nomos_kthread_fn_t fn, void* arg) {
    if (g_gic_irq_unmasked) {
        __asm__ volatile("msr daifclr, #2" : : : "memory");
    }
    fn(arg);
}

void nomos_kthread_exit_current(void) {
    __asm__ volatile("msr daifset, #2" : : : "memory");
    g_kthreads[g_current_kthread].finished = true;
    nomos_kthread_schedule_yield();
}

static uint32_t nomos_kthread_spawn(nomos_kthread_fn_t fn, void* arg) {
    for (uint32_t i = 1U; i < NOMOS_MAX_KTHREADS; ++i) {
        if (!g_kthreads[i].active || g_kthreads[i].finished) {
            bool was_active        = g_kthreads[i].active;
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
            if (!was_active) {
                g_kthread_total++;
            }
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

static void nomos_arch_restore_kernel_ttbr0(void) {
    __asm__ volatile("msr ttbr0_el1, %0; isb" : : "r"((uint64_t)(uintptr_t)g_mmu_l1) : "memory");
}

uint64_t nomos_trap_handler_c(nomos_trap_frame_t* frame, uint64_t esr, uint64_t elr, uint64_t far) {
    uint64_t ec       = (esr >> 26U) & 0x3FULL;
    bool     from_el0 = ((frame->spsr & 0xFULL) == 0ULL);

    /* EC 0x15: SVC instruction execution in AArch64 state (EL1 or EL0!) */
    if (ec == 0x15ULL) {
        g_svc_dispatch_count++;
        if (from_el0) {
            g_el0_svc_count++;
        }
        uint64_t sysno = frame->x[8];
        if (from_el0 && sysno == NOMOS_SVC_USER_EXIT) {
            g_el0_last_result = (nomos_el0_result_t){
                .faulted    = false,
                .return_val = frame->x[0],
                .fault_ec   = 0ULL,
                .fault_esr  = 0ULL,
                .fault_elr  = elr,
                .fault_far  = 0ULL,
            };
            g_el0_running = false;
            nomos_arch_restore_kernel_ttbr0();
            nomos_arch_leave_el0_asm(g_el0_saved_kstack_sp);
        }
        switch (sysno) {
        case NOMOS_SVC_GET_TIMER_TICKS:
            frame->x[0] = nomos_arch_timer_ticks();
            break;
        case NOMOS_SVC_THREAD_YIELD:
            if (!from_el0) {
                nomos_kthread_schedule_yield();
            }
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

    /* M8 Hardware EL0 Fault Containment: isolate and terminate ONLY the faulting EL0 sandbox! */
    if (from_el0 && g_el0_running) {
        g_el0_contained_faults++;
        g_el0_last_result = (nomos_el0_result_t){
            .faulted    = true,
            .return_val = UINT64_MAX,
            .fault_ec   = ec,
            .fault_esr  = esr,
            .fault_elr  = elr,
            .fault_far  = far,
        };
        g_el0_running = false;
        nomos_arch_restore_kernel_ttbr0();
        nomos_arch_leave_el0_asm(g_el0_saved_kstack_sp);
    }

    /* Expected EL1 MMU isolation self-test probe */
    if ((ec == 0x25ULL || ec == 0x24ULL || ec == 0x21ULL) && g_expect_mmu_fault) {
        g_mmu_fault_count++;
        g_last_fault_far   = far;
        g_last_fault_ec    = ec;
        g_expect_mmu_fault = false;
        return elr + 4ULL;
    }

    extern void nomos_arch_report_fatal_fault(uint64_t ec, uint64_t esr, uint64_t elr, uint64_t far);
    nomos_arch_report_fatal_fault(ec, esr, elr, far);
    return elr;
}

void nomos_irq_handler_c(nomos_trap_frame_t* frame) {
    uint64_t iar = 0ULL;
    if (g_gic_version >= 3U) {
        __asm__ volatile("mrs %0, S3_0_C12_C12_0" : "=r"(iar)); /* ICC_IAR1_EL1 */
    } else {
        iar = (uint64_t)(*(volatile uint32_t*)(ARM64_GICC_BASE + ARM64_GICC_IAR));
    }
    uint32_t intid = (uint32_t)(iar & 0x3FFULL);
    if (intid >= 1020U) {
        return; /* Spurious GIC interrupt */
    }
    if (intid == ARM64_IRQ_VTIMER_PPI) {
        g_timer_irq_count++;
        if ((frame->spsr & 0xFULL) == 0ULL) {
            g_el0_irq_count++;
        }
        uint64_t q = g_timer_quantum_ticks;
        __asm__ volatile("msr cntv_tval_el0, %0" : : "r"(q));
    }
    /* Signal End-Of-Interrupt to GICv3 ICC_EOIR1_EL1 or GICv2 GICC_EOIR BEFORE context switch! */
    if (g_gic_version >= 3U) {
        __asm__ volatile("msr S3_0_C12_C12_1, %0; isb" : : "r"(iar)); /* ICC_EOIR1_EL1 */
    } else {
        *(volatile uint32_t*)(ARM64_GICC_BASE + ARM64_GICC_EOIR) = (uint32_t)iar;
    }

    if (intid == ARM64_IRQ_VTIMER_PPI && g_preempt_enabled && (frame->spsr & 0xFULL) != 0ULL) {
        g_preempt_switch_count++;
        nomos_kthread_schedule_yield();
    }
}

static void nomos_arch_init_gic_timer(uint64_t timer_hz, uint32_t tick_hz) {
    /* Quiesce timers first in case UEFI firmware left CNTP/CNTV armed */
    __asm__ volatile("msr cntv_ctl_el0, %0; msr cntp_ctl_el0, %0; isb" : : "r"(0ULL));

    uint64_t quantum      = (tick_hz > 0U && timer_hz >= tick_hz) ? (timer_hz / (uint64_t)tick_hz) : 100000ULL;
    g_timer_quantum_ticks = quantum;

    /* Official ARMv8 GICv3 vs GICv2 detection: check ID_AA64PFR0_EL1.GIC[27:24] + ICC_SRE_EL1.SRE */
    uint64_t pfr0   = 0ULL;
    bool     has_v3 = false;
    __asm__ volatile("mrs %0, id_aa64pfr0_el1" : "=r"(pfr0));
    if (((pfr0 >> 24U) & 0xFULL) >= 1ULL) {
        uint64_t sre = 0ULL;
        __asm__ volatile("mrs %0, S3_0_C12_C12_5" : "=r"(sre));
        sre |= 1ULL;
        __asm__ volatile("msr S3_0_C12_C12_5, %0; isb" : : "r"(sre));
        __asm__ volatile("mrs %0, S3_0_C12_C12_5" : "=r"(sre));
        has_v3 = ((sre & 1ULL) != 0ULL);
    }
    if (has_v3) {
        g_gic_version                                            = 3U;
        *(volatile uint32_t*)(ARM64_GICD_BASE + ARM64_GICD_CTLR) = 0x37U;
        uint32_t waker = *(volatile uint32_t*)(ARM64_GICR_BASE + ARM64_GICR_WAKER);
        *(volatile uint32_t*)(ARM64_GICR_BASE + ARM64_GICR_WAKER) = waker & ~2U;
        for (uint32_t sp = 0U; sp < 200000U; ++sp) {
            if ((*(volatile uint32_t*)(ARM64_GICR_BASE + ARM64_GICR_WAKER) & 4U) == 0U) {
                break;
            }
        }
        *(volatile uint32_t*)(ARM64_GICR_SGI_BASE + ARM64_GICR_IGROUPR0)  = 0xFFFFFFFFU;
        *(volatile uint32_t*)(ARM64_GICR_SGI_BASE + ARM64_GICR_IGRPMODR0) = 0x00000000U;
        volatile uint8_t* rprio     = (volatile uint8_t*)(ARM64_GICR_SGI_BASE + ARM64_GICR_IPRIORITYR);
        rprio[ARM64_IRQ_VTIMER_PPI] = 0x80U;
        *(volatile uint32_t*)(ARM64_GICR_SGI_BASE + ARM64_GICR_ISENABLER0) = (1U << ARM64_IRQ_VTIMER_PPI);
        __asm__ volatile("dsb sy; isb" : : : "memory");

        __asm__ volatile("msr S3_0_C4_C6_0, %0" : : "r"(0xF0ULL));     /* ICC_PMR_EL1 */
        __asm__ volatile("msr S3_0_C12_C12_3, %0" : : "r"(0ULL));      /* ICC_BPR1_EL1 */
        __asm__ volatile("msr S3_0_C12_C12_7, %0; isb" : : "r"(1ULL)); /* ICC_IGRPEN1_EL1 */
    } else {
        g_gic_version                                            = 2U;
        *(volatile uint32_t*)(ARM64_GICD_BASE + ARM64_GICD_CTLR) = 0U;
        volatile uint8_t* prio     = (volatile uint8_t*)(ARM64_GICD_BASE + ARM64_GICD_IPRIORITYR);
        prio[ARM64_IRQ_VTIMER_PPI] = 0x80U;
        *(volatile uint32_t*)(ARM64_GICD_BASE + ARM64_GICD_ISENABLER0) = (1U << ARM64_IRQ_VTIMER_PPI);
        *(volatile uint32_t*)(ARM64_GICD_BASE + ARM64_GICD_CTLR)       = 1U;

        *(volatile uint32_t*)(ARM64_GICC_BASE + ARM64_GICC_PMR)  = 0xF0U;
        *(volatile uint32_t*)(ARM64_GICC_BASE + ARM64_GICC_CTLR) = 1U;
        __asm__ volatile("dsb sy; isb" : : : "memory");
    }

    /* Arm Generic Virtual Timer (`CNTV_CTL_EL0 = ENABLE(1)`) and unmask `PSTATE.I` */
    __asm__ volatile("msr cntv_tval_el0, %0\n"
                     "msr cntv_ctl_el0, %1\n"
                     "isb\n"
                     :
                     : "r"(quantum), "r"(1ULL)
                     : "memory");
    g_gic_irq_unmasked = true;
    __asm__ volatile("msr daifclr, #2; isb" : : : "memory");
}

static bool nomos_arch_init_vectors_and_mmu(
    uintptr_t fine_region_addr, const void* bss_lo, const void* bss_hi, const void* stack_lo, size_t stack_bytes) {
    g_kthreads[0].active = true;
    __asm__ volatile("msr cntv_ctl_el0, %0; msr cntp_ctl_el0, %0" : : "r"(0ULL));
    __asm__ volatile("msr vbar_el1, %0; isb" : : "r"((uintptr_t)_nomos_vector_table) : "memory");

    uint64_t mmfr0 = 0ULL;
    __asm__ volatile("mrs %0, id_aa64mmfr0_el1" : "=r"(mmfr0));
    if ((mmfr0 & 0xFULL) == 0xFULL) {
        return false;
    }

    for (size_t i = 0U; i < 512U; ++i) {
        g_mmu_l1[i]     = 0ULL;
        uint64_t pa_2m  = 0x40000000ULL + ((uint64_t)i << 21U);
        g_mmu_l2_ram[i] = pa_2m | ARM64_PTE_VALID | ARM64_PTE_ATTR_NORMAL | ARM64_PTE_AP_RW_EL1 | ARM64_PTE_SH_INNER |
                          ARM64_PTE_AF | ARM64_PTE_NG | ARM64_PTE_UXN;
    }

    g_mmu_l1[0] = 0x00000000ULL | ARM64_PTE_VALID | ARM64_PTE_ATTR_DEVICE | ARM64_PTE_AP_RW_EL1 | ARM64_PTE_AF |
                  ARM64_PTE_NG | ARM64_PTE_XN;
    g_mmu_l1[1] = ((uint64_t)(uintptr_t)g_mmu_l2_ram) | ARM64_PTE_VALID | ARM64_PTE_TABLE;

    g_fine_l2_index = (uint32_t)((fine_region_addr - 0x40000000UL) >> 21U);
    g_fine_l2_base  = 0x40000000UL + ((uintptr_t)g_fine_l2_index << 21U);
    for (size_t p = 0U; p < 512U; ++p) {
        uint64_t pa_4k   = (uint64_t)g_fine_l2_base + ((uint64_t)p << 12U);
        g_mmu_l3_fine[p] = pa_4k | ARM64_PTE_VALID | ARM64_PTE_PAGE | ARM64_PTE_ATTR_NORMAL | ARM64_PTE_AP_RW_EL1 |
                           ARM64_PTE_SH_INNER | ARM64_PTE_AF | ARM64_PTE_NG | ARM64_PTE_UXN;
    }
    g_mmu_l2_ram[g_fine_l2_index] = ((uint64_t)(uintptr_t)g_mmu_l3_fine) | ARM64_PTE_VALID | ARM64_PTE_TABLE;

    dcache_clean_inval_range(g_mmu_l1, sizeof(g_mmu_l1));
    dcache_clean_inval_range(g_mmu_l2_ram, sizeof(g_mmu_l2_ram));
    dcache_clean_inval_range(g_mmu_l3_fine, sizeof(g_mmu_l3_fine));
    if ((uintptr_t)bss_hi > (uintptr_t)bss_lo) {
        dcache_clean_inval_range(bss_lo, (size_t)((uintptr_t)bss_hi - (uintptr_t)bss_lo));
    }
    if (stack_lo != NULL && stack_bytes > 0U) {
        dcache_clean_inval_range(stack_lo, stack_bytes);
    }

    uint64_t mair      = 0x000000000000FF00ULL;
    uint64_t tcr       = 25ULL | (1ULL << 8U) | (1ULL << 10U) | (3ULL << 12U) | (2ULL << 32U);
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

static bool nomos_arch_protect_16k_arena(uintptr_t addr_16k, bool readable, bool writable, bool executable) {
    if ((addr_16k & 0x3FFFUL) != 0UL || addr_16k < g_fine_l2_base ||
        addr_16k + 16384UL > g_fine_l2_base + (2UL << 20U)) {
        return false;
    }
    if (writable && executable) {
        return false;
    }
    uint32_t first_p = (uint32_t)((addr_16k - g_fine_l2_base) >> 12U);
    for (uint32_t i = 0U; i < 4U; ++i) {
        uintptr_t va = addr_16k + ((uintptr_t)i << 12U);
        if (!readable) {
            g_mmu_l3_fine[first_p + i] = 0ULL;
        } else {
            uint64_t pte = (uint64_t)va | ARM64_PTE_VALID | ARM64_PTE_PAGE | ARM64_PTE_ATTR_NORMAL |
                           ARM64_PTE_SH_INNER | ARM64_PTE_AF | ARM64_PTE_NG;
            pte |= writable ? ARM64_PTE_AP_RW_EL1 : ARM64_PTE_AP_RO_EL1;
            if (!executable) {
                pte |= ARM64_PTE_XN;
            } else {
                pte |= ARM64_PTE_UXN; /* EL1-only CodeArena: never executable from EL0 */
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

/* ---------------- M8: Per-Process ASID-Isolated EL0 Address Spaces & Execution ---------------- */

static void nomos_el0_vas_init(nomos_el0_vas_t* vas, uint16_t asid, uint32_t owner_pid) {
    vas->asid      = (uint16_t)(asid & 0xFFU);
    vas->owner_pid = owner_pid;

    for (size_t i = 0U; i < 512U; ++i) {
        vas->l1[i]     = 0ULL;
        uint64_t pa_2m = 0x40000000ULL + ((uint64_t)i << 21U);
        /* Kernel RAM is strictly EL1-only (`AP_RW_EL1 | UXN | NG`): EL0 triggers Permission Fault! */
        vas->l2_ram[i] = pa_2m | ARM64_PTE_VALID | ARM64_PTE_ATTR_NORMAL | ARM64_PTE_AP_RW_EL1 | ARM64_PTE_SH_INNER |
                         ARM64_PTE_AF | ARM64_PTE_NG | ARM64_PTE_UXN;
    }
    /* Device MMIO (UART, GIC, VirtIO) is strictly EL1-only (`AP_RW_EL1 | XN | NG`) */
    vas->l1[0] = 0x00000000ULL | ARM64_PTE_VALID | ARM64_PTE_ATTR_DEVICE | ARM64_PTE_AP_RW_EL1 | ARM64_PTE_AF |
                 ARM64_PTE_NG | ARM64_PTE_XN;
    vas->l1[1] = ((uint64_t)(uintptr_t)vas->l2_ram) | ARM64_PTE_VALID | ARM64_PTE_TABLE;

    for (size_t p = 0U; p < 512U; ++p) {
        uint64_t pa_4k    = (uint64_t)g_fine_l2_base + ((uint64_t)p << 12U);
        vas->l3_arenas[p] = pa_4k | ARM64_PTE_VALID | ARM64_PTE_PAGE | ARM64_PTE_ATTR_NORMAL | ARM64_PTE_AP_RW_EL1 |
                            ARM64_PTE_SH_INNER | ARM64_PTE_AF | ARM64_PTE_NG | ARM64_PTE_UXN;
    }
    vas->l2_ram[g_fine_l2_index] = ((uint64_t)(uintptr_t)vas->l3_arenas) | ARM64_PTE_VALID | ARM64_PTE_TABLE;

    dcache_clean_inval_range(vas->l1, sizeof(vas->l1));
    dcache_clean_inval_range(vas->l2_ram, sizeof(vas->l2_ram));
    dcache_clean_inval_range(vas->l3_arenas, sizeof(vas->l3_arenas));
    uint64_t asid_arg = ((uint64_t)vas->asid) << 48U;
    __asm__ volatile("dsb ish; tlbi aside1is, %0; dsb ish; isb" : : "r"(asid_arg) : "memory");
}

/* Maps or unmaps a 16 KB Arena in a specific EL0 process's `TTBR0_EL1` (`ASID`-scoped, strict W^X) */
static bool nomos_el0_vas_map_16k_arena(
    nomos_el0_vas_t* vas, uintptr_t addr_16k, bool mapped, bool el0_readable, bool el0_writable, bool el0_executable) {
    if (vas == NULL || (addr_16k & 0x3FFFUL) != 0UL || addr_16k < g_fine_l2_base ||
        addr_16k + 16384UL > g_fine_l2_base + (2UL << 20U)) {
        return false;
    }
    if (el0_writable && el0_executable) {
        return false; /* Strict hardware W^X! */
    }
    uint32_t first_p = (uint32_t)((addr_16k - g_fine_l2_base) >> 12U);
    for (uint32_t i = 0U; i < 4U; ++i) {
        uintptr_t va = addr_16k + ((uintptr_t)i << 12U);
        if (!mapped) {
            vas->l3_arenas[first_p + i] = 0ULL; /* Hardware Level-3 Translation Fault! */
        } else {
            uint64_t pte = (uint64_t)va | ARM64_PTE_VALID | ARM64_PTE_PAGE | ARM64_PTE_ATTR_NORMAL |
                           ARM64_PTE_SH_INNER | ARM64_PTE_AF | ARM64_PTE_NG;
            if (!el0_readable) {
                pte |= ARM64_PTE_AP_RW_EL1 | ARM64_PTE_XN;
            } else if (el0_writable) {
                pte |= ARM64_PTE_AP_RW_EL0 | ARM64_PTE_XN;
            } else if (el0_executable) {
                /* User R-X CodeArena: EL0 executable (`UXN=0`), EL1 non-executable (`PXN=1`, SMEP!) */
                pte |= ARM64_PTE_AP_RO_EL0 | ARM64_PTE_PXN;
            } else {
                pte |= ARM64_PTE_AP_RO_EL0 | ARM64_PTE_XN;
            }
            vas->l3_arenas[first_p + i] = pte;
        }
    }
    dcache_clean_inval_range(&vas->l3_arenas[first_p], 4U * sizeof(uint64_t));
    uint64_t asid_arg = ((uint64_t)vas->asid) << 48U;
    __asm__ volatile("dsb ish; tlbi aside1is, %0; dsb ish" : : "r"(asid_arg) : "memory");
    if (el0_executable) {
        __asm__ volatile("ic iallu; dsb ish" : : : "memory");
    }
    __asm__ volatile("isb" : : : "memory");
    return true;
}

static nomos_el0_result_t nomos_arch_exec_el0(
    const nomos_el0_vas_t* vas, uintptr_t code_entry_va, uintptr_t stack_arena_16k, uint64_t arg0, uint64_t arg1) {
    uint64_t user_ttbr0 = (((uint64_t)vas->asid) << 48U) | (uint64_t)(uintptr_t)vas->l1;
    uint64_t exit_stub  = (uint64_t)((code_entry_va & ~0x3FFFUL) + 0x3FF0UL);
    uint64_t user_sp    = (uint64_t)(stack_arena_16k + 16384UL);
    /* SPSR_EL1: M[3:0] = 0b0000 (`EL0t` AArch64 Userspace); keep IRQ enabled if GIC timer active */
    uint64_t spsr_el0 = g_gic_irq_unmasked ? 0x0ULL : 0x80ULL;

    g_el0_running = true;
    nomos_arch_enter_el0_asm(
        user_ttbr0, (uint64_t)code_entry_va, exit_stub, user_sp, arg0, arg1, spsr_el0, &g_el0_saved_kstack_sp);
    if (g_gic_irq_unmasked) {
        __asm__ volatile("msr daifclr, #2; isb" : : : "memory");
    }
    return g_el0_last_result;
}

#endif /* NOMOS_KERNEL_ARCH_ARM64_H */
