#include "trap_gic_arm64.h"

#include "kernel_state.h"
#include "kthread.h"
#include "uart_pl011.h"

volatile uint64_t         g_svc_dispatch_count   = 0ULL;
volatile uint64_t         g_el0_svc_count        = 0ULL;
volatile uint64_t         g_el0_contained_faults = 0ULL;
volatile bool             g_expect_mmu_fault     = false;
volatile uint64_t         g_mmu_fault_count      = 0ULL;
volatile uint64_t         g_last_fault_far       = 0ULL;
volatile uint64_t         g_last_fault_ec        = 0ULL;
volatile uint64_t         g_timer_irq_count      = 0ULL;
volatile uint64_t         g_el0_irq_count        = 0ULL;
volatile uint64_t         g_preempt_switch_count = 0ULL;
volatile uint32_t         g_gic_version          = 2U;
volatile bool             g_gic_irq_unmasked     = false;
volatile bool             g_preempt_enabled      = false;
static volatile uint64_t  g_timer_quantum_ticks  = 0ULL;
static volatile bool      g_el0_running          = false;
static nomos_el0_vas_t*   g_el0_active_vas       = NULL;
static uint64_t           g_el0_saved_kstack_sp  = 0ULL;
static nomos_el0_result_t g_el0_last_result;

void                           nomos_arch_enter_el0_asm(uint64_t  user_ttbr0,
                                                        uint64_t  entry_pc,
                                                        uint64_t  exit_stub_pc,
                                                        uint64_t  user_sp,
                                                        uint64_t  arg0,
                                                        uint64_t  arg1,
                                                        uint64_t  spsr_val,
                                                        uint64_t* saved_sp_out);
__attribute__((noreturn)) void nomos_arch_leave_el0_asm(uint64_t saved_sp);

__asm__(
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
    "    b _nomos_sync_common\n"
    ".balign 128\n"
    "    b _nomos_irq_common\n"
    ".balign 128\n"
    "    eret\n"
    ".balign 128\n"
    "    eret\n"
    ".balign 128\n"
    "    b _nomos_sync_common\n"
    ".balign 128\n"
    "    b _nomos_irq_common\n"
    ".balign 128\n"
    "    eret\n"
    ".balign 128\n"
    "    eret\n"
    ".balign 128\n"
    "    b _nomos_sync_common\n"
    ".balign 128\n"
    "    b _nomos_irq_common\n"
    ".balign 128\n"
    "    eret\n"
    ".balign 128\n"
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

static uint64_t dispatch_el0_cap_syscall(nomos_el0_vas_t* vas, uint64_t sysno, uint64_t a0, uint64_t a1, uint64_t a2) {
    /* Break-Before-Make safe: run page-table updates while supervisor ASID 0 owns TTBR0_EL1 */
    nomos_arch_restore_kernel_ttbr0();
    uint32_t pid = vas->owner_pid;
    uint64_t ret = UINT64_MAX;

    switch (sysno) {
    case NOMOS_SYS_ARENA_CREATE: {
        nomos_cap_t cap = NOMOS_CAP_INVALID;
        void*       pa  = NULL;
        if (nomos_sys_arena_create(&g_kernel, pid, &cap, &pa) == NOMOS_OK) {
            ret = cap;
        } else {
            ret = NOMOS_CAP_INVALID;
        }
        break;
    }
    case NOMOS_SYS_ARENA_MAP: {
        nomos_cap_t cap      = (nomos_cap_t)a0;
        bool        writable = (a1 != 0ULL);
        void*       pa       = NULL;
        if (nomos_sys_arena_map(&g_kernel, pid, cap, writable, &pa) == NOMOS_OK &&
            nomos_el0_vas_map_16k_arena(vas, (uintptr_t)pa, true, true, writable, false)) {
            ret = (uint64_t)(uintptr_t)pa;
        } else {
            ret = 0ULL;
        }
        break;
    }
    case NOMOS_SYS_ARENA_SEAL: {
        nomos_cap_t cap = (nomos_cap_t)a0;
        void*       pa  = NULL;
        (void)nomos_sys_arena_map(&g_kernel, pid, cap, false, &pa);
        if (nomos_sys_arena_seal(&g_kernel, pid, &cap) == NOMOS_OK) {
            if (pa != NULL) {
                (void)nomos_el0_vas_map_16k_arena(vas, (uintptr_t)pa, true, true, false, false);
            }
            ret = cap;
        } else {
            ret = NOMOS_CAP_INVALID;
        }
        break;
    }
    case NOMOS_SYS_CHAN_SEND: {
        nomos_cap_t       ep   = (nomos_cap_t)a0;
        nomos_cap_t       acap = (nomos_cap_t)a1;
        nomos_xfer_mode_t mode = (nomos_xfer_mode_t)a2;
        void*             pa   = NULL;
        (void)nomos_sys_arena_map(&g_kernel, pid, acap, false, &pa);
        nomos_status_t st = nomos_sys_chan_send(&g_kernel, pid, ep, acap, mode, NULL, 0U);
        if (st == NOMOS_OK && pa != NULL) {
            if (mode == NOMOS_XFER_MOVE) {
                /* Atomically unmap all 4 L3 PTEs from sender's ASID + TLB shootdown! */
                (void)nomos_el0_vas_map_16k_arena(vas, (uintptr_t)pa, false, false, false, false);
            } else if (mode == NOMOS_XFER_SHARE) {
                (void)nomos_el0_vas_map_16k_arena(vas, (uintptr_t)pa, true, true, false, false);
            }
        }
        ret = (uint64_t)(int64_t)st;
        break;
    }
    case NOMOS_SYS_CHAN_RECV: {
        nomos_cap_t     ep = (nomos_cap_t)a0;
        nomos_ipc_msg_t msg;
        if (nomos_sys_chan_recv(&g_kernel, pid, ep, &msg) == NOMOS_OK) {
            ret = msg.arena_cap;
        } else {
            ret = NOMOS_CAP_INVALID;
        }
        break;
    }
    default:
        break;
    }

    uint64_t user_ttbr0 = (((uint64_t)vas->asid) << 48U) | (uint64_t)(uintptr_t)vas->l1;
    __asm__ volatile("msr ttbr0_el1, %0; isb" : : "r"(user_ttbr0) : "memory");
    return ret;
}

uint64_t nomos_trap_handler_c(nomos_trap_frame_t* frame, uint64_t esr, uint64_t elr, uint64_t far) {
    uint64_t ec       = (esr >> 26U) & 0x3FULL;
    bool     from_el0 = ((frame->spsr & 0xFULL) == 0ULL);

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
            g_el0_running    = false;
            g_el0_active_vas = NULL;
            nomos_arch_restore_kernel_ttbr0();
            nomos_arch_leave_el0_asm(g_el0_saved_kstack_sp);
        }
        if (from_el0 && g_el0_active_vas != NULL && sysno >= NOMOS_SYS_ARENA_CREATE && sysno <= NOMOS_SYS_CHAN_RECV) {
            frame->x[0] = dispatch_el0_cap_syscall(g_el0_active_vas, sysno, frame->x[0], frame->x[1], frame->x[2]);
            return elr;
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
        g_el0_running    = false;
        g_el0_active_vas = NULL;
        nomos_arch_restore_kernel_ttbr0();
        nomos_arch_leave_el0_asm(g_el0_saved_kstack_sp);
    }

    if ((ec == 0x25ULL || ec == 0x24ULL || ec == 0x21ULL) && g_expect_mmu_fault) {
        g_mmu_fault_count++;
        g_last_fault_far   = far;
        g_last_fault_ec    = ec;
        g_expect_mmu_fault = false;
        return elr + 4ULL;
    }

    nomos_arch_report_fatal_fault(ec, esr, elr, far);
    return elr;
}

void nomos_irq_handler_c(nomos_trap_frame_t* frame) {
    uint64_t iar = 0ULL;
    if (g_gic_version >= 3U) {
        __asm__ volatile("mrs %0, S3_0_C12_C12_0" : "=r"(iar));
    } else {
        iar = (uint64_t)(*(volatile uint32_t*)(ARM64_GICC_BASE + ARM64_GICC_IAR));
    }
    uint32_t intid = (uint32_t)(iar & 0x3FFULL);
    if (intid >= 1020U) {
        return;
    }
    if (intid == ARM64_IRQ_VTIMER_PPI) {
        g_timer_irq_count++;
        if ((frame->spsr & 0xFULL) == 0ULL) {
            g_el0_irq_count++;
        }
        uint64_t q = g_timer_quantum_ticks;
        __asm__ volatile("msr cntv_tval_el0, %0" : : "r"(q));
    }
    if (g_gic_version >= 3U) {
        __asm__ volatile("msr S3_0_C12_C12_1, %0; isb" : : "r"(iar));
    } else {
        *(volatile uint32_t*)(ARM64_GICC_BASE + ARM64_GICC_EOIR) = (uint32_t)iar;
    }

    if (intid == ARM64_IRQ_VTIMER_PPI && g_preempt_enabled && (frame->spsr & 0xFULL) != 0ULL) {
        g_preempt_switch_count++;
        nomos_kthread_schedule_yield();
    }
}

void nomos_arch_init_gic_timer(uint64_t timer_hz, uint32_t tick_hz) {
    __asm__ volatile("msr cntv_ctl_el0, %0; msr cntp_ctl_el0, %0; isb" : : "r"(0ULL));

    uint64_t quantum      = (tick_hz > 0U && timer_hz >= tick_hz) ? (timer_hz / (uint64_t)tick_hz) : 100000ULL;
    g_timer_quantum_ticks = quantum;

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

        __asm__ volatile("msr S3_0_C4_C6_0, %0" : : "r"(0xF0ULL));
        __asm__ volatile("msr S3_0_C12_C12_3, %0" : : "r"(0ULL));
        __asm__ volatile("msr S3_0_C12_C12_7, %0; isb" : : "r"(1ULL));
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

    __asm__ volatile("msr cntv_tval_el0, %0\n"
                     "msr cntv_ctl_el0, %1\n"
                     "isb\n"
                     :
                     : "r"(quantum), "r"(1ULL)
                     : "memory");
    g_gic_irq_unmasked = true;
    __asm__ volatile("msr daifclr, #2; isb" : : : "memory");
}

nomos_el0_result_t nomos_arch_exec_el0(
    nomos_el0_vas_t* vas, uintptr_t code_entry_va, uintptr_t stack_arena_16k, uint64_t arg0, uint64_t arg1) {
    uint64_t user_ttbr0 = (((uint64_t)vas->asid) << 48U) | (uint64_t)(uintptr_t)vas->l1;
    uint64_t exit_stub  = (uint64_t)((code_entry_va & ~0x3FFFUL) + 0x3FF0UL);
    uint64_t user_sp    = (uint64_t)(stack_arena_16k + 16384UL);
    uint64_t spsr_el0   = g_gic_irq_unmasked ? 0x0ULL : 0x80ULL;

    g_el0_active_vas = vas;
    g_el0_running    = true;
    nomos_arch_enter_el0_asm(
        user_ttbr0, (uint64_t)code_entry_va, exit_stub, user_sp, arg0, arg1, spsr_el0, &g_el0_saved_kstack_sp);
    g_el0_active_vas = NULL;
    if (g_gic_irq_unmasked) {
        __asm__ volatile("msr daifclr, #2; isb" : : : "memory");
    }
    return g_el0_last_result;
}
