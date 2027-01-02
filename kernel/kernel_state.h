#ifndef NOMOS_KERNEL_STATE_H
#define NOMOS_KERNEL_STATE_H

#include <nomos/aot_arm64.h>
#include <nomos/aot_x86_64.h>
#include <nomos/blake3.h>
#include <nomos/bred.h>
#include <nomos/ipc.h>
#include <nomos/lang_nir.h>
#include <nomos/ndron.h>
#include <nomos/net_cap.h>
#include <nomos/nir.h>
#include <nomos/nsh.h>
#include <nomos/stored.h>
#include <nomos/ui.h>
#include <nomos/vecfont.h>
#include <nomos/virtio_nir.h>

#include "mmu_arm64.h"

/* 2560x1600 native Retina pixels = spacious 1280x800pt window on macOS 2x Retina displays */
#define NOMOS_DESKTOP_W 2560U
#define NOMOS_DESKTOP_H 1600U
#define NOMOS_MAX_INPUT_DEVS 4U
#define NOMOS_SPIRV_STUDIO_WORDS 17U

typedef struct kernel_el0_pkg_ctx {
    nomos_el0_vas_t* vas;
    uintptr_t        code_arena;
    uintptr_t        stack_arena;
    uintptr_t        heap_arena;
} kernel_el0_pkg_ctx_t;

typedef struct kernel_el0_ipc_ctx {
    uint32_t    tx_pid;
    uint32_t    rx_pid;
    nomos_cap_t tx_ep;
    nomos_cap_t rx_ep;
    uintptr_t   tx_code_arena;
    uintptr_t   tx_stack_arena;
    uintptr_t   rx_code_arena;
    uintptr_t   rx_stack_arena;
} kernel_el0_ipc_ctx_t;

typedef struct kernel_blk_ctx {
    uintptr_t                mmio_base;
    uint32_t                 mmio_ver;
    void*                    dma_arena;
    nomos_virtio_notify_fn_t aot_notify;
} kernel_blk_ctx_t;

extern nomos_kernel_t           g_kernel;
extern nomos_store_t            g_store;
extern nomos_nsh_t              g_nsh;
extern nomos_compositor_t       g_compositor;
extern nomos_ui_client_t        g_nsh_ui;
extern nomos_ui_client_t        g_studio_ui;
extern nomos_ui_client_t        g_bred_ui;
extern nomos_bred_t             g_bred;
extern nomos_netd_t             g_netd;
extern nomos_virtio_gpu_dev_t   g_gpu_dev;
extern nomos_virtio_input_dev_t g_input_devs[NOMOS_MAX_INPUT_DEVS];
extern nomos_hid_state_t        g_hid;
extern nomos_el0_vas_t          g_el0_vas_app;
extern nomos_el0_vas_t          g_el0_vas_pkg;
extern nomos_el0_vas_t          g_el0_vas_ipc_tx;
extern nomos_el0_vas_t          g_el0_vas_ipc_rx;
extern uint32_t                 g_desktop_fb[NOMOS_DESKTOP_W * NOMOS_DESKTOP_H];
extern kernel_el0_pkg_ctx_t     g_el0_pkg_ctx;
extern kernel_el0_ipc_ctx_t     g_el0_ipc_ctx;
extern kernel_blk_ctx_t         g_blk_ctx;
extern nomos_blk_io_t           g_blk_io;
extern const uint32_t           SPIRV_STUDIO_SPECTRUM[NOMOS_SPIRV_STUDIO_WORDS];

bool     kernel_blk_read_cb(void* ctx, uint64_t sector, void* dst_512b);
bool     kernel_blk_write_cb(void* ctx, uint64_t sector, const void* src_512b);
bool     kernel_persist_store_and_bred(void* ctx, uint32_t* sectors_written_out);
bool     kernel_nsh_exec_nir_el0(void*               ctx,
                                 const nir_module_t* mod,
                                 bool                inject_scratch_ptr,
                                 const int64_t*      i64_args,
                                 uint32_t            i64_argc,
                                 int64_t*            ret_out);
uint32_t count_active_procs(void);

#endif /* NOMOS_KERNEL_STATE_H */
