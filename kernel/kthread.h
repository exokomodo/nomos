#ifndef NOMOS_KERNEL_KTHREAD_H
#define NOMOS_KERNEL_KTHREAD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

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

extern nomos_kthread_t g_kthreads[NOMOS_MAX_KTHREADS];

void     nomos_kthread_init_boot_thread(void);
void     nomos_kthread_schedule_yield(void);
void     nomos_kthread_invoke_body(nomos_kthread_fn_t fn, void* arg);
void     nomos_kthread_exit_current(void);
uint32_t nomos_kthread_spawn(nomos_kthread_fn_t fn, void* arg);

#endif /* NOMOS_KERNEL_KTHREAD_H */
