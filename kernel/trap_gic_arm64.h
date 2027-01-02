#ifndef NOMOS_KERNEL_TRAP_GIC_ARM64_H
#define NOMOS_KERNEL_TRAP_GIC_ARM64_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "mmu_arm64.h"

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

typedef struct nomos_el0_result {
    bool     faulted;
    uint64_t return_val;
    uint64_t fault_ec;
    uint64_t fault_esr;
    uint64_t fault_elr;
    uint64_t fault_far;
} nomos_el0_result_t;

extern const uint8_t     _nomos_vector_table[];
extern volatile uint64_t g_svc_dispatch_count;
extern volatile uint64_t g_el0_svc_count;
extern volatile uint64_t g_el0_contained_faults;
extern volatile bool     g_expect_mmu_fault;
extern volatile uint64_t g_mmu_fault_count;
extern volatile uint64_t g_last_fault_far;
extern volatile uint64_t g_last_fault_ec;
extern volatile uint64_t g_timer_irq_count;
extern volatile uint64_t g_el0_irq_count;
extern volatile uint64_t g_preempt_switch_count;
extern volatile uint32_t g_gic_version;
extern volatile bool     g_gic_irq_unmasked;
extern volatile bool     g_preempt_enabled;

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

inline static uint64_t nomos_invoke_svc0(uint64_t sysno) {
    register uint64_t x8 __asm__("x8") = sysno;
    register uint64_t x0 __asm__("x0") = 0ULL;
    __asm__ volatile("svc #0" : "+r"(x0) : "r"(x8) : "memory");
    return x0;
}

uint64_t nomos_trap_handler_c(nomos_trap_frame_t* frame, uint64_t esr, uint64_t elr, uint64_t far);
void     nomos_irq_handler_c(nomos_trap_frame_t* frame);
void     nomos_arch_init_gic_timer(uint64_t timer_hz, uint32_t tick_hz);

nomos_el0_result_t nomos_arch_exec_el0(
    const nomos_el0_vas_t* vas, uintptr_t code_entry_va, uintptr_t stack_arena_16k, uint64_t arg0, uint64_t arg1);

#endif /* NOMOS_KERNEL_TRAP_GIC_ARM64_H */
