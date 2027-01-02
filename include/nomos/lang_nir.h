#ifndef NOMOS_LANG_NIR_H
#define NOMOS_LANG_NIR_H

#include <nomos/ipc.h>
#include <nomos/ndron.h>
#include <nomos/nir.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Milestone M9 — Freestanding C23 & R7RS Scheme -> `.nir` Typed SSA Bytecode Compilers
 * and `^Package` `.nir` Bundle Builder / Extractor.
 *
 * Compiles high-level C23 and R7RS Scheme functions (including zero-GC manual pointer
 * indexing, `dron_rel_ptr` traversal, `while`/`for` loops, and Scheme named-`let` tail
 * loops) directly into verified `.nir` bytecode ready for `compilerd` W^X AOT execution
 * in hardware `EL0` (`aarch64`) or native `x86_64` host sandboxes.
 */

typedef enum nomos_lang_status {
    NOMOS_LANG_OK          = 0,
    NOMOS_LANG_ERR_NULL    = -1,
    NOMOS_LANG_ERR_SYNTAX  = -2,
    NOMOS_LANG_ERR_TYPE    = -3,
    NOMOS_LANG_ERR_UNBOUND = -4,
    NOMOS_LANG_ERR_LIMIT   = -5,
    NOMOS_LANG_ERR_VERIFY  = -6,
} nomos_lang_status_t;

typedef struct nomos_lang_diag {
    uint32_t line;
    uint32_t col;
    char     msg[64];
} nomos_lang_diag_t;

/* Compiles a C23 function into a verified `nir_module_t` */
nomos_lang_status_t nomos_c2nir_compile(const char*        src,
                                        size_t             src_len,
                                        nir_module_t*      out_mod,
                                        char*              fn_name_out,
                                        size_t             fn_name_cap,
                                        nomos_lang_diag_t* diag_out);

/* Compiles an R7RS Scheme `(define (fn ...) ...)` into a verified `nir_module_t` */
nomos_lang_status_t nomos_scm2nir_compile(const char*        src,
                                          size_t             src_len,
                                          nir_module_t*      out_mod,
                                          char*              fn_name_out,
                                          size_t             fn_name_cap,
                                          nomos_lang_diag_t* diag_out);

/* Builds a 16 KB `DRON v2` `^Package {:name ... :lang ... :arity ... :nir <bytes>}` */
nomos_status_t nomos_package_build_nir(
    void* arena_16k, const char* pkg_name, const char* lang_name, const nir_module_t* mod, uint32_t* total_bytes_out);

/* Extracts and statically verifies the `.nir` module from a `^Package` DRON v2 arena */
nomos_status_t nomos_package_extract_nir(
    const void* pkg_arena, size_t arena_cap_bytes, nir_module_t* out_mod, char* name_out, size_t name_cap);

#ifdef __cplusplus
}
#endif

#endif /* NOMOS_LANG_NIR_H */
