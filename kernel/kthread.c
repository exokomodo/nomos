#include "kthread.h"

#include "trap_gic_arm64.h"

static uint8_t  g_kthread_stacks[NOMOS_MAX_KTHREADS][NOMOS_KTHREAD_STACK_BYTES] __attribute__((aligned(16)));
nomos_kthread_t g_kthreads[NOMOS_MAX_KTHREADS];
static uint32_t g_current_kthread = 0U;
static uint32_t g_kthread_total   = 1U;

void nomos_arch_cpu_switch(uint64_t* prev_sp, uint64_t next_sp);
void nomos_kthread_trampoline(void);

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
    "    b   1b\n");

void nomos_kthread_init_boot_thread(void) { g_kthreads[0].active = true; }

void nomos_kthread_schedule_yield(void) {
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

uint32_t nomos_kthread_spawn(nomos_kthread_fn_t fn, void* arg) {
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
            frame[0]         = (uint64_t)(uintptr_t)fn;
            frame[1]         = (uint64_t)(uintptr_t)arg;
            frame[11]        = (uint64_t)(uintptr_t)nomos_kthread_trampoline;
            g_kthreads[i].sp = (uint64_t)(uintptr_t)frame;
            if (!was_active) {
                g_kthread_total++;
            }
            return i;
        }
    }
    return 0U;
}
