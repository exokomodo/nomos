#include "kernel_state.h"

#include "kstring.h"
#include "trap_gic_arm64.h"

/* Subsystem state structures in .bss */
nomos_kernel_t           g_kernel __attribute__((aligned(16)));
nomos_store_t            g_store __attribute__((aligned(16)));
nomos_nsh_t              g_nsh __attribute__((aligned(16)));
nomos_compositor_t       g_compositor __attribute__((aligned(16)));
nomos_ui_client_t        g_nsh_ui __attribute__((aligned(16)));
nomos_ui_client_t        g_studio_ui __attribute__((aligned(16)));
nomos_ui_client_t        g_bred_ui __attribute__((aligned(16)));
nomos_bred_t             g_bred __attribute__((aligned(16)));
nomos_netd_t             g_netd __attribute__((aligned(16)));
nomos_virtio_gpu_dev_t   g_gpu_dev __attribute__((aligned(16)));
nomos_virtio_input_dev_t g_input_devs[NOMOS_MAX_INPUT_DEVS] __attribute__((aligned(16)));
nomos_hid_state_t        g_hid __attribute__((aligned(16)));
nomos_el0_vas_t          g_el0_vas_app __attribute__((aligned(4096)));
nomos_el0_vas_t          g_el0_vas_pkg __attribute__((aligned(4096)));
nomos_el0_vas_t          g_el0_vas_ipc_tx __attribute__((aligned(4096)));
nomos_el0_vas_t          g_el0_vas_ipc_rx __attribute__((aligned(4096)));
uint32_t                 g_desktop_fb[NOMOS_DESKTOP_W * NOMOS_DESKTOP_H] __attribute__((aligned(4096)));
kernel_el0_pkg_ctx_t     g_el0_pkg_ctx;
kernel_el0_ipc_ctx_t     g_el0_ipc_ctx;
kernel_blk_ctx_t         g_blk_ctx;
nomos_blk_io_t           g_blk_io;

/* Minimal valid SPIR-V 1.3 compute shader module attached to Studio's ^Canvas */
const uint32_t SPIRV_STUDIO_SPECTRUM[NOMOS_SPIRV_STUDIO_WORDS] = {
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
    (2U << 16U) | 56U,
    1U,
    (1U << 16U) | 253U,
};

bool kernel_blk_read_cb(void* ctx, uint64_t sector, void* dst_512b) {
    kernel_blk_ctx_t* b = (kernel_blk_ctx_t*)ctx;
    if (b == NULL || b->mmio_base == 0UL || b->dma_arena == NULL) {
        return false;
    }
    return nomos_virtio_blk_read_sector(b->mmio_base, b->mmio_ver, b->dma_arena, sector, dst_512b, b->aot_notify);
}

bool kernel_blk_write_cb(void* ctx, uint64_t sector, const void* src_512b) {
    kernel_blk_ctx_t* b = (kernel_blk_ctx_t*)ctx;
    if (b == NULL || b->mmio_base == 0UL || b->dma_arena == NULL) {
        return false;
    }
    return nomos_virtio_blk_write_sector(b->mmio_base, b->mmio_ver, b->dma_arena, sector, src_512b, b->aot_notify);
}

bool kernel_persist_store_and_bred(void* ctx, uint32_t* sectors_written_out) {
    (void)ctx;
    if (g_blk_ctx.mmio_base == 0UL) {
        if (sectors_written_out != NULL) {
            *sectors_written_out = 0U;
        }
        return false;
    }
    if (g_bred.line_count > 0U && g_nsh.shell_pid != 0U) {
        nomos_cap_t tb_cap = NOMOS_CAP_INVALID;
        void*       tb_mem = NULL;
        if (nomos_sys_arena_create(&g_kernel, g_nsh.shell_pid, &tb_cap, &tb_mem) == NOMOS_OK) {
            if (nomos_bred_build_dron(&g_bred, tb_mem, NULL) == NOMOS_OK) {
                nomos_oid_t tb_oid;
                if (nomos_store_put(&g_store, g_nsh.shell_pid, &tb_cap, &tb_oid) == NOMOS_OK) {
                    (void)nomos_store_attach_to_root(&g_store, g_nsh.shell_pid, g_nsh.active_root_cap, &tb_oid);
                }
            }
            (void)nomos_sys_cap_drop(&g_kernel, g_nsh.shell_pid, tb_cap);
        }
    }
    return nomos_store_save_block_device(&g_store, &g_blk_io, sectors_written_out) == NOMOS_OK;
}

bool kernel_nsh_exec_nir_el0(void*               ctx,
                             const nir_module_t* mod,
                             bool                inject_scratch_ptr,
                             const int64_t*      i64_args,
                             uint32_t            i64_argc,
                             int64_t*            ret_out) {
    kernel_el0_pkg_ctx_t* ectx = (kernel_el0_pkg_ctx_t*)ctx;
    if (ectx == NULL || mod == NULL || ret_out == NULL) {
        return false;
    }
    if ((inject_scratch_ptr && i64_argc > 1U) || (!inject_scratch_ptr && i64_argc > 2U)) {
        return false;
    }
    if ((mod->flags & NIR_MOD_DRIVER) != 0U || nir_verify(mod, NULL) != NIR_OK) {
        return false;
    }
    if (!nomos_arch_protect_16k_arena(ectx->code_arena, true, true, false)) {
        return false;
    }
    memset((void*)ectx->code_arena, 0, NDRON_ARENA_QUANTUM);
    size_t emitted = 0U;
    if (nomos_aot_compile_arm64(mod, (uint8_t*)ectx->code_arena, 0x3FE0U, &emitted) != NOMOS_AOT_OK) {
        (void)nomos_arch_protect_16k_arena(ectx->code_arena, true, false, false);
        return false;
    }
    uint32_t* exit_stub = (uint32_t*)(void*)(ectx->code_arena + 0x3FF0UL);
    exit_stub[0]        = 0xD2800008U | ((uint32_t)NOMOS_SVC_USER_EXIT << 5U);
    exit_stub[1]        = 0xD4000001U;
    dcache_clean_inval_range((const void*)ectx->code_arena, NDRON_ARENA_QUANTUM);
    if (!nomos_arch_protect_16k_arena(ectx->code_arena, true, false, false) ||
        !nomos_el0_vas_map_16k_arena(ectx->vas, ectx->code_arena, true, true, false, true)) {
        return false;
    }

    uint64_t a0 = 0ULL;
    uint64_t a1 = 0ULL;
    if (inject_scratch_ptr) {
        memset((void*)ectx->heap_arena, 0, NDRON_ARENA_QUANTUM);
        a0 = (uint64_t)ectx->heap_arena;
        a1 = (i64_argc >= 1U && i64_args != NULL) ? (uint64_t)i64_args[0] : 0ULL;
    } else {
        a0 = (i64_argc >= 1U && i64_args != NULL) ? (uint64_t)i64_args[0] : 0ULL;
        a1 = (i64_argc >= 2U && i64_args != NULL) ? (uint64_t)i64_args[1] : 0ULL;
    }

    nomos_el0_result_t res = nomos_arch_exec_el0(ectx->vas, ectx->code_arena, ectx->stack_arena, a0, a1);
    if (res.faulted) {
        return false;
    }
    *ret_out = (mod->ret_type == (uint8_t)NIR_TY_VOID) ? 0 : (int64_t)res.return_val;
    return true;
}

uint32_t count_active_procs(void) {
    uint32_t cnt = 0U;
    for (uint32_t p = 1U; p < NOMOS_MAX_PROCS; ++p) {
        if (g_kernel.procs[p].active) {
            cnt++;
        }
    }
    return cnt;
}
