#ifndef NOMOS_AOT_ARM64_H
#define NOMOS_AOT_ARM64_H

#include <nomos/nir.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Pure-C23 Install-Time NIR -> ARMv8-A (aarch64) Native Machine-Code AOT Compiler.
 *
 * Always runs nir_verify() prior to code generation and supports strict W^X
 * CodeArena minting (RW during AOT emission -> icache flush -> RX execute-only).
 */

typedef enum nomos_aot_status {
    NOMOS_AOT_OK               = 0,
    NOMOS_AOT_ERR_NULL         = -1,
    NOMOS_AOT_ERR_VERIFY       = -2,
    NOMOS_AOT_ERR_BUFFER       = -3,
    NOMOS_AOT_ERR_OFFSET_RANGE = -4,
    NOMOS_AOT_ERR_MMAP         = -5,
} nomos_aot_status_t;

typedef struct nomos_code_arena {
    void*  rx_base;
    size_t mapped_bytes;
    size_t code_bytes;
} nomos_code_arena_t;

/* Verifies module and emits raw little-endian ARM64 machine words into code_buf */
nomos_aot_status_t
nomos_aot_compile_arm64(const nir_module_t* m, uint8_t* code_buf, size_t code_capacity, size_t* code_bytes_out);

/* Emits ARM64 machine words lowering `nir.sys.*` directly to bare-metal `svc #0` traps */
nomos_aot_status_t
nomos_aot_compile_arm64_el0(const nir_module_t* m, uint8_t* code_buf, size_t code_capacity, size_t* code_bytes_out);

/* Compiles verified NIR and mints a strict W^X (PROT_READ | PROT_EXEC) CodeArena */
nomos_aot_status_t nomos_aot_mint_wx_arm64(const nir_module_t* m, nomos_code_arena_t* arena_out);

void nomos_aot_free_code_arena(nomos_code_arena_t* arena);

#ifndef NOMOS_FREESTANDING
typedef uint64_t (*nomos_aot_syscall_fn_t)(void* ctx, uint64_t sysno, uint64_t arg0, uint64_t arg1, uint64_t arg2);

void     nomos_aot_set_host_syscall_handler(nomos_aot_syscall_fn_t fn, void* ctx);
uint64_t nomos_aot_dispatch_host_syscall(uint64_t sysno, uint64_t arg0, uint64_t arg1, uint64_t arg2);
#endif

#ifdef __cplusplus
}
#endif

#endif /* NOMOS_AOT_ARM64_H */
