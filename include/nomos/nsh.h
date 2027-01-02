#ifndef NOMOS_NSH_H
#define NOMOS_NSH_H

#include <nomos/ipc.h>
#include <nomos/lang_nir.h>
#include <nomos/nir.h>
#include <nomos/stored.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Milestone M4 — `nsh`: Freestanding Paren-Optional Lisp-1 Shell & Typed `|` DRON Pipelines.
 *
 * Rules:
 *  1. Single Lisp-1 namespace (functions and values never collide on the same symbol).
 *  2. Bare top-level calls omit outer parens: `foo 1 2 (bar 3)` == `(foo 1 2 (bar 3))`.
 *  3. Bare single-token line or pipe stage auto-invokes 0-arg callables (`ps` -> `(ps)`)
 *     and returns data values directly (`my-var` -> value). `(values ps)` inspects `<proc:ps>`.
 *  4. `'sym` and `(quote sym)` quote symbols; `(:field obj)` indexes DRON maps/tagged maps.
 *  5. Top-level `|` chains typed DRON streams left-to-right (`ps | filter ... | count`).
 */

#define NSH_MAX_NODES 2048U
#define NSH_STR_POOL_BYTES 16384U
#define NSH_MAX_ENV_VARS 96U
#define NSH_MAX_CLOSURE_PARAMS 4U

typedef enum nsh_val_kind {
    NSH_VAL_NIL      = 0,
    NSH_VAL_BOOL     = 1,
    NSH_VAL_INT      = 2,
    NSH_VAL_STR      = 3,
    NSH_VAL_SYM      = 4,
    NSH_VAL_KW       = 5,
    NSH_VAL_CONS     = 6,
    NSH_VAL_MAP      = 7, /* List of (key . val) cons pairs */
    NSH_VAL_TAGGED   = 8, /* Tag string + inner value */
    NSH_VAL_BUILTIN  = 9,
    NSH_VAL_CLOSURE  = 10,
    NSH_VAL_PKG_PROC = 11, /* Compiled ^Package .nir callable directly in Lisp-1 */
} nsh_val_kind_t;

typedef enum nsh_status {
    NSH_OK          = 0,
    NSH_ERR_SYNTAX  = -1,
    NSH_ERR_UNBOUND = -2,
    NSH_ERR_TYPE    = -3,
    NSH_ERR_ARITY   = -4,
    NSH_ERR_OOM     = -5,
    NSH_ERR_EXEC    = -6,
} nsh_status_t;

typedef bool (*nomos_nsh_exec_nir_fn_t)(void*               ctx,
                                        const nir_module_t* mod,
                                        bool                inject_scratch_ptr,
                                        const int64_t*      i64_args,
                                        uint32_t            i64_argc,
                                        int64_t*            ret_out);

typedef bool (*nomos_nsh_persist_fn_t)(void* ctx, uint32_t* sectors_written_out);

typedef uint32_t nsh_ref_t;
#define NSH_NIL_REF 0U

typedef struct nsh_node {
    uint8_t   kind;
    uint8_t   min_arity;
    uint16_t  str_len;
    uint32_t  str_off;
    int64_t   i64;
    nsh_ref_t car;
    nsh_ref_t cdr;
    uint16_t  param_syms[NSH_MAX_CLOSURE_PARAMS]; /* str_off of parameter names */
    uint16_t  param_lens[NSH_MAX_CLOSURE_PARAMS];
    uint8_t   param_count;
} nsh_node_t;

typedef struct nsh_binding {
    bool      used;
    char      name[32];
    nsh_ref_t val;
} nsh_binding_t;

typedef struct nomos_nsh {
    nomos_kernel_t*         kernel;
    nomos_store_t*          store;
    uint32_t                shell_pid;
    nomos_root_cap_t        active_root_cap;
    nomos_nsh_exec_nir_fn_t exec_nir_fn;
    void*                   exec_nir_ctx;
    nomos_nsh_persist_fn_t  persist_fn;
    void*                   persist_ctx;

    uint32_t      node_count;
    uint32_t      str_used;
    nsh_node_t    nodes[NSH_MAX_NODES];
    char          str_pool[NSH_STR_POOL_BYTES];
    nsh_binding_t globals[NSH_MAX_ENV_VARS];
} nomos_nsh_t;

void nomos_nsh_init(nomos_nsh_t*     sh,
                    nomos_kernel_t*  kernel,
                    nomos_store_t*   store,
                    uint32_t         shell_pid,
                    nomos_root_cap_t active_root_cap);

void nomos_nsh_set_nir_executor(nomos_nsh_t* sh, nomos_nsh_exec_nir_fn_t fn, void* ctx);

void nomos_nsh_set_persister(nomos_nsh_t* sh, nomos_nsh_persist_fn_t fn, void* ctx);

void nomos_nsh_bind_package(nomos_nsh_t* sh, const char* pkg_name, uint8_t user_arity);

void nomos_nsh_sync_store_packages(nomos_nsh_t* sh);

nsh_status_t nomos_nsh_eval_line(nomos_nsh_t* sh, const char* line, nsh_ref_t* result_out);

nsh_val_kind_t nomos_nsh_kind(const nomos_nsh_t* sh, nsh_ref_t ref);
int64_t        nomos_nsh_as_int(const nomos_nsh_t* sh, nsh_ref_t ref);

nsh_status_t
nomos_nsh_format(const nomos_nsh_t* sh, nsh_ref_t ref, char* out_buf, size_t out_cap, size_t* written_out);

#ifdef __cplusplus
}
#endif

#endif /* NOMOS_NSH_H */
