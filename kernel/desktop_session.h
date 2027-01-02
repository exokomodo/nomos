#ifndef NOMOS_KERNEL_DESKTOP_SESSION_H
#define NOMOS_KERNEL_DESKTOP_SESSION_H

#include <nomos/virtio_nir.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "kernel_state.h"

typedef struct nomos_desktop_params {
    uint64_t                 t0;
    uint64_t                 hz;
    uint32_t                 init_pid;
    uint32_t                 comp_pid;
    uint32_t                 nsh_pid;
    uint32_t                 drv_pid;
    uint32_t                 agent_pid;
    uint32_t                 studio_pid;
    bool                     recovered_from_disk;
    const char*              sb_hex;
    uintptr_t                blk_mmio;
    uintptr_t                gpu_mmio;
    uint32_t                 gpu_ver;
    const uintptr_t*         input_mmios;
    const uint32_t*          input_vers;
    uint32_t                 input_dev_count;
    nomos_virtio_notify_fn_t aot_notify;
    size_t                   x64_probe_bytes;
    uintptr_t                el0_code_arena;
    uintptr_t                el0_stack_arena;
    uintptr_t                el0_ro_dron_arena;
    uintptr_t                el0_peer_priv_arena;
} nomos_desktop_params_t;

__attribute__((noreturn)) void nomos_desktop_bringup_and_run(const nomos_desktop_params_t* p);

#endif /* NOMOS_KERNEL_DESKTOP_SESSION_H */
