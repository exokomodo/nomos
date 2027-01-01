#ifndef NOMOS_AOT_X86_64_H
#define NOMOS_AOT_X86_64_H

#include <nomos/aot_arm64.h>
#include <nomos/nir.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Milestone M6 — Pure-C23 Install-Time NIR -> x86_64 (System V AMD64) AOT Backend.
 *
 * Proves binary portability of `.nir` application and hardware driver packages across
 * CPU ISAs: identical `.nir` modules verify once and AOT-compile natively to `aarch64`
 * or `x86_64` W^X CodeArenas without recompiling source.
 */

nomos_aot_status_t
nomos_aot_compile_x86_64(const nir_module_t* m, uint8_t* code_buf, size_t code_capacity, size_t* code_bytes_out);

nomos_aot_status_t nomos_aot_mint_wx_x86_64(const nir_module_t* m, nomos_code_arena_t* arena_out);

/* Host-ISA dispatcher: mints W^X ARM64 on `__aarch64__` and W^X x86_64 on `__x86_64__` */
nomos_aot_status_t nomos_aot_mint_wx_host(const nir_module_t* m, nomos_code_arena_t* arena_out);

#ifdef __cplusplus
}
#endif

#endif /* NOMOS_AOT_X86_64_H */
