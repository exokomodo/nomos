#include "nsh_internal.h"

void nomos_nsh_bind_package(nomos_nsh_t* sh, const char* pkg_name, uint8_t user_arity) {
    if (sh == NULL || pkg_name == NULL || pkg_name[0] == '\0') {
        return;
    }
    size_t nlen = sh_strlen(pkg_name);
    if (nlen > 31U) {
        nlen = 31U;
    }
    /* Never shadow special forms or built-in shell primitives */
    if (sh_streq_lit(pkg_name, nlen, "quote") || sh_streq_lit(pkg_name, nlen, "values") ||
        sh_streq_lit(pkg_name, nlen, "def") || sh_streq_lit(pkg_name, nlen, "if") ||
        sh_streq_lit(pkg_name, nlen, "fn") || sh_streq_lit(pkg_name, nlen, "nil")) {
        return;
    }
    for (uint32_t i = 0U; i < NSH_MAX_ENV_VARS; ++i) {
        if (sh->globals[i].used && sh_memeq(sh->globals[i].name, sh_strlen(sh->globals[i].name), pkg_name, nlen)) {
            if (sh->nodes[sh->globals[i].val].kind == (uint8_t)NSH_VAL_BUILTIN) {
                return;
            }
            break;
        }
    }
    nsh_ref_t r = alloc_node(sh, NSH_VAL_PKG_PROC);
    if (r == NSH_NIL_REF) {
        return;
    }
    uint32_t off = 0U;
    if (!alloc_str(sh, pkg_name, nlen, &off)) {
        return;
    }
    sh->nodes[r].min_arity = user_arity;
    sh->nodes[r].str_off   = off;
    sh->nodes[r].str_len   = (uint16_t)nlen;
    bind_global(sh, pkg_name, nlen, r);
}

void nomos_nsh_sync_store_packages(nomos_nsh_t* sh) {
    if (sh == NULL || sh->store == NULL) {
        return;
    }
    nomos_dl_query_t q;
    sh_zero(&q, sizeof(q));
    q.clause_count  = 1U;
    q.clauses[0].op = NOMOS_DL_TAG_EQ;
    sh_copy(q.clauses[0].str_val, "Package", 8U);

    const void* arenas[32];
    uint32_t    count = 0U;
    if (nomos_store_query(sh->store, &sh->active_root_cap, 1U, &q, NULL, arenas, 32U, &count) != NOMOS_OK) {
        return;
    }
    uint32_t n = count < 32U ? count : 32U;
    for (uint32_t i = 0U; i < n; ++i) {
        nir_module_t mod;
        char         pkg_name[32];
        pkg_name[0] = '\0';
        if (nomos_package_extract_nir(arenas[i], NDRON_ARENA_QUANTUM, &mod, pkg_name, sizeof(pkg_name)) == NOMOS_OK &&
            pkg_name[0] != '\0' && (mod.flags & NIR_MOD_DRIVER) == 0U) {
            bool    inject_ptr = (mod.param_count >= 1U && mod.param_types[0] == (uint8_t)NIR_TY_PTR);
            uint8_t user_arity = (uint8_t)(inject_ptr ? (mod.param_count - 1U) : mod.param_count);
            nomos_nsh_bind_package(sh, pkg_name, user_arity);
        }
    }
}

static void reg_builtin(nomos_nsh_t* sh, const char* name, uint8_t bi_id, uint8_t min_arity) {
    nsh_ref_t r    = alloc_node(sh, NSH_VAL_BUILTIN);
    uint32_t  off  = 0U;
    size_t    nlen = sh_strlen(name);
    alloc_str(sh, name, nlen, &off);
    sh->nodes[r].i64       = bi_id;
    sh->nodes[r].min_arity = min_arity;
    sh->nodes[r].str_off   = off;
    sh->nodes[r].str_len   = (uint16_t)nlen;
    bind_global(sh, name, nlen, r);
}

#ifndef NOMOS_FREESTANDING
static bool default_host_exec_nir(void*               ctx,
                                  const nir_module_t* mod,
                                  bool                inject_scratch_ptr,
                                  const int64_t*      i64_args,
                                  uint32_t            i64_argc,
                                  int64_t*            ret_out) {
    (void)ctx;
    if (mod == NULL || ret_out == NULL || (mod->flags & NIR_MOD_DRIVER) != 0U) {
        return false;
    }
    if ((inject_scratch_ptr && i64_argc > 2U) || (!inject_scratch_ptr && i64_argc > 3U)) {
        return false;
    }
    nomos_code_arena_t code;
    if (nomos_aot_mint_wx_host(mod, &code) != NOMOS_AOT_OK) {
        return false;
    }

    int64_t a0  = (i64_argc >= 1U && i64_args != NULL) ? i64_args[0] : 0;
    int64_t a1  = (i64_argc >= 2U && i64_args != NULL) ? i64_args[1] : 0;
    int64_t a2  = (i64_argc >= 3U && i64_args != NULL) ? i64_args[2] : 0;
    int64_t ret = 0;

    if (inject_scratch_ptr) {
        uint8_t scratch[NDRON_ARENA_QUANTUM] __attribute__((aligned(16)));
        sh_zero(scratch, sizeof(scratch));
        if (i64_argc == 0U) {
            typedef int64_t (*fn_p0_t)(void*);
            fn_p0_t fn = NULL;
            sh_copy(&fn, &code.rx_base, sizeof(fn));
            ret = fn(scratch);
        } else if (i64_argc == 1U) {
            typedef int64_t (*fn_p1_t)(void*, int64_t);
            fn_p1_t fn = NULL;
            sh_copy(&fn, &code.rx_base, sizeof(fn));
            ret = fn(scratch, a0);
        } else {
            typedef int64_t (*fn_p2_t)(void*, int64_t, int64_t);
            fn_p2_t fn = NULL;
            sh_copy(&fn, &code.rx_base, sizeof(fn));
            ret = fn(scratch, a0, a1);
        }
    } else if (i64_argc == 0U) {
        typedef int64_t (*fn0_t)(void);
        fn0_t fn = NULL;
        sh_copy(&fn, &code.rx_base, sizeof(fn));
        ret = fn();
    } else if (i64_argc == 1U) {
        typedef int64_t (*fn1_t)(int64_t);
        fn1_t fn = NULL;
        sh_copy(&fn, &code.rx_base, sizeof(fn));
        ret = fn(a0);
    } else if (i64_argc == 2U) {
        typedef int64_t (*fn2_t)(int64_t, int64_t);
        fn2_t fn = NULL;
        sh_copy(&fn, &code.rx_base, sizeof(fn));
        ret = fn(a0, a1);
    } else {
        typedef int64_t (*fn3_t)(int64_t, int64_t, int64_t);
        fn3_t fn = NULL;
        sh_copy(&fn, &code.rx_base, sizeof(fn));
        ret = fn(a0, a1, a2);
    }

    nomos_aot_free_code_arena(&code);
    *ret_out = (mod->ret_type == (uint8_t)NIR_TY_VOID) ? 0 : ret;
    return true;
}
#endif

void nomos_nsh_set_nir_executor(nomos_nsh_t* sh, nomos_nsh_exec_nir_fn_t fn, void* ctx) {
    if (sh == NULL) {
        return;
    }
    sh->exec_nir_fn  = fn;
    sh->exec_nir_ctx = ctx;
}

void nomos_nsh_set_persister(nomos_nsh_t* sh, nomos_nsh_persist_fn_t fn, void* ctx) {
    if (sh == NULL) {
        return;
    }
    sh->persist_fn  = fn;
    sh->persist_ctx = ctx;
}

void nomos_nsh_init(nomos_nsh_t*     sh,
                    nomos_kernel_t*  kernel,
                    nomos_store_t*   store,
                    uint32_t         shell_pid,
                    nomos_root_cap_t active_root_cap) {
    if (sh == NULL) {
        return;
    }
    sh_zero(sh, sizeof(*sh));
    sh->kernel          = kernel;
    sh->store           = store;
    sh->shell_pid       = shell_pid;
    sh->active_root_cap = active_root_cap;
#ifndef NOMOS_FREESTANDING
    sh->exec_nir_fn = default_host_exec_nir;
#endif

    /* Node 0 is canonical NIL */
    sh->node_count    = 1U;
    sh->nodes[0].kind = (uint8_t)NSH_VAL_NIL;

    reg_builtin(sh, "+", BI_ADD, 2U);
    reg_builtin(sh, "add", BI_ADD, 2U);
    reg_builtin(sh, "-", BI_SUB, 2U);
    reg_builtin(sh, "sub", BI_SUB, 2U);
    reg_builtin(sh, "*", BI_MUL, 2U);
    reg_builtin(sh, "mul", BI_MUL, 2U);
    reg_builtin(sh, "/", BI_DIV, 2U);
    reg_builtin(sh, "div", BI_DIV, 2U);
    reg_builtin(sh, "=", BI_EQ, 2U);
    reg_builtin(sh, "<", BI_LT, 2U);
    reg_builtin(sh, ">", BI_GT, 2U);
    reg_builtin(sh, "not", BI_NOT, 1U);
    reg_builtin(sh, "list", BI_LIST, 1U);
    reg_builtin(sh, "count", BI_COUNT, 1U);
    reg_builtin(sh, "first", BI_FIRST, 1U);
    reg_builtin(sh, "take", BI_TAKE, 2U);
    reg_builtin(sh, "map", BI_MAP, 2U);
    reg_builtin(sh, "filter", BI_FILTER, 2U);
    reg_builtin(sh, "get", BI_GET, 2U);
    reg_builtin(sh, "ps", BI_PS, 0U);
    reg_builtin(sh, "spawn", BI_SPAWN, 1U);
    reg_builtin(sh, "query-tag", BI_QUERY_TAG, 1U);
    reg_builtin(sh, "compile-c", BI_COMPILE_C, 2U);
    reg_builtin(sh, "compile-scm", BI_COMPILE_SCM, 2U);
    reg_builtin(sh, "run-el0", BI_RUN_EL0, 1U);
    reg_builtin(sh, "run-pkg", BI_RUN_EL0, 1U);
    reg_builtin(sh, "save-store", BI_SAVE_STORE, 0U);

    /* Automatically expose any `.nir` `^Package`s already present in `stored` as direct commands! */
    nomos_nsh_sync_store_packages(sh);
}

static nsh_ref_t map_lookup_kw(const nomos_nsh_t* sh, nsh_ref_t obj, const char* kw, size_t kw_len) {
    if (sh->nodes[obj].kind == (uint8_t)NSH_VAL_TAGGED) {
        obj = sh->nodes[obj].car;
    }
    if (sh->nodes[obj].kind != (uint8_t)NSH_VAL_MAP) {
        return NSH_NIL_REF;
    }
    nsh_ref_t cur = sh->nodes[obj].car;
    while (cur != NSH_NIL_REF && sh->nodes[cur].kind == (uint8_t)NSH_VAL_CONS) {
        nsh_ref_t pair = sh->nodes[cur].car;
        nsh_ref_t k    = sh->nodes[pair].car;
        if (sh->nodes[k].kind == (uint8_t)NSH_VAL_KW &&
            sh_memeq(sh->str_pool + sh->nodes[k].str_off, sh->nodes[k].str_len, kw, kw_len)) {
            return sh->nodes[pair].cdr;
        }
        cur = sh->nodes[cur].cdr;
    }
    return NSH_NIL_REF;
}

static nsh_ref_t dron_to_nsh_val(nomos_nsh_t* sh, const void* arena, const ndron_val_t* v) {
    if (v == NULL) {
        return NSH_NIL_REF;
    }
    switch ((ndron_kind_t)v->kind) {
    case NDRON_NIL:
        return NSH_NIL_REF;
    case NDRON_BOOL:
        return mk_bool(sh, v->as.u64 != 0ULL);
    case NDRON_INT64:
        return mk_int(sh, v->as.i64);
    case NDRON_STRING: {
        uint32_t       len = 0U;
        const uint8_t* p   = ndron_bytes_ptr(v, &len);
        return mk_text(sh, NSH_VAL_STR, (const char*)p, len);
    }
    case NDRON_KEYWORD: {
        uint32_t    len = 0U;
        const char* p   = ndron_sym_lookup(arena, v->sym_or_len, &len);
        return mk_text(sh, NSH_VAL_KW, p, len);
    }
    case NDRON_SYMBOL:
    case NDRON_REF: {
        uint32_t    len = 0U;
        const char* p   = ndron_sym_lookup(arena, v->sym_or_len, &len);
        return mk_text(sh, NSH_VAL_SYM, p, len);
    }
    case NDRON_TAGGED: {
        uint32_t    len = 0U;
        const char* t   = ndron_sym_lookup(arena, v->sym_or_len, &len);
        return mk_tagged(sh, t, len, dron_to_nsh_val(sh, arena, ndron_tagged_inner(v)));
    }
    case NDRON_LIST: {
        nsh_ref_t rev = NSH_NIL_REF;
        for (uint32_t i = 0U; i < v->sym_or_len; ++i) {
            rev = mk_cons(sh, dron_to_nsh_val(sh, arena, ndron_list_get(v, i)), rev);
        }
        return reverse_list(sh, rev);
    }
    case NDRON_MAP: {
        nsh_ref_t rev = NSH_NIL_REF;
        for (uint32_t i = 0U; i < v->sym_or_len; ++i) {
            nsh_ref_t k   = dron_to_nsh_val(sh, arena, ndron_map_key_at(v, i));
            nsh_ref_t val = dron_to_nsh_val(sh, arena, ndron_map_val_at(v, i));
            rev           = mk_cons(sh, mk_cons(sh, k, val), rev);
        }
        return mk_map(sh, reverse_list(sh, rev));
    }
    case NDRON_BYTES:
        return mk_text(sh, NSH_VAL_STR, "<nir-bytecode>", 14U);
    default:
        return NSH_NIL_REF;
    }
}

static nsh_status_t run_package_by_name(nomos_nsh_t*     sh,
                                        const char*      pkg_name,
                                        size_t           pn_len,
                                        const nsh_ref_t* user_args,
                                        uint32_t         user_argc,
                                        nsh_ref_t*       out) {
    if (sh == NULL || sh->store == NULL || sh->exec_nir_fn == NULL || pkg_name == NULL || pn_len == 0U) {
        return NSH_ERR_EXEC;
    }
    nomos_dl_query_t q;
    sh_zero(&q, sizeof(q));
    q.clause_count  = 2U;
    q.clauses[0].op = NOMOS_DL_TAG_EQ;
    sh_copy(q.clauses[0].str_val, "Package", 8U);
    q.clauses[1].op = NOMOS_DL_STR_EQ;
    sh_copy(q.clauses[1].key, "name", 5U);
    size_t clen = pn_len < 31U ? pn_len : 31U;
    sh_copy(q.clauses[1].str_val, pkg_name, clen);
    q.clauses[1].str_val[clen] = '\0';

    const void* arenas[32];
    uint32_t    count = 0U;
    if (nomos_store_query(sh->store, &sh->active_root_cap, 1U, &q, NULL, arenas, 32U, &count) != NOMOS_OK ||
        count == 0U) {
        return NSH_ERR_UNBOUND;
    }
    uint32_t     latest_idx = (count <= 32U ? count : 32U) - 1U;
    nir_module_t mod;
    if (nomos_package_extract_nir(arenas[latest_idx], NDRON_ARENA_QUANTUM, &mod, NULL, 0U) != NOMOS_OK) {
        return NSH_ERR_EXEC;
    }
    if ((mod.flags & NIR_MOD_DRIVER) != 0U ||
        (mod.ret_type != (uint8_t)NIR_TY_I64 && mod.ret_type != (uint8_t)NIR_TY_VOID)) {
        return NSH_ERR_TYPE;
    }

    bool     inject_ptr = (mod.param_count >= 1U && mod.param_types[0] == (uint8_t)NIR_TY_PTR);
    uint32_t need_i64   = inject_ptr ? ((uint32_t)mod.param_count - 1U) : (uint32_t)mod.param_count;
    if (user_argc != need_i64 || user_argc > 3U) {
        return NSH_ERR_ARITY;
    }
    for (uint8_t p = inject_ptr ? 1U : 0U; p < mod.param_count; ++p) {
        if (mod.param_types[p] != (uint8_t)NIR_TY_I64) {
            return NSH_ERR_TYPE;
        }
    }
    int64_t iargs[3] = {0, 0, 0};
    for (uint32_t i = 0U; i < user_argc; ++i) {
        if (sh->nodes[user_args[i]].kind != (uint8_t)NSH_VAL_INT) {
            return NSH_ERR_TYPE;
        }
        iargs[i] = sh->nodes[user_args[i]].i64;
    }

    int64_t ret_val = 0;
    if (!sh->exec_nir_fn(sh->exec_nir_ctx, &mod, inject_ptr, iargs, user_argc, &ret_val)) {
        return NSH_ERR_EXEC;
    }
    *out = mk_int(sh, ret_val);
    return NSH_OK;
}

nsh_status_t
nomos_nsh_apply_callable(nomos_nsh_t* sh, nsh_ref_t fn_val, const nsh_ref_t* args, uint32_t argc, nsh_ref_t* out) {
    uint8_t fk = sh->nodes[fn_val].kind;

    /* Clojure/Scheme ergonomics: `(:pid proc)` looks up keyword in map or tagged map */
    if (fk == (uint8_t)NSH_VAL_KW) {
        if (argc != 1U) {
            return NSH_ERR_ARITY;
        }
        *out = map_lookup_kw(sh, args[0], sh->str_pool + sh->nodes[fn_val].str_off, sh->nodes[fn_val].str_len);
        return NSH_OK;
    }

    if (fk == (uint8_t)NSH_VAL_PKG_PROC) {
        return run_package_by_name(
            sh, sh->str_pool + sh->nodes[fn_val].str_off, sh->nodes[fn_val].str_len, args, argc, out);
    }

    if (fk == (uint8_t)NSH_VAL_CLOSURE) {
        const nsh_node_t* cl = &sh->nodes[fn_val];
        if (argc != cl->param_count) {
            return NSH_ERR_ARITY;
        }
        local_frame_t frame;
        sh_zero(&frame, sizeof(frame));
        frame.count = cl->param_count;
        for (uint8_t i = 0U; i < cl->param_count; ++i) {
            frame.names[i] = sh->str_pool + cl->param_syms[i];
            frame.lens[i]  = cl->param_lens[i];
            frame.vals[i]  = args[i];
        }
        return nomos_nsh_eval_ast(sh, &frame, cl->car, out);
    }

    if (fk != (uint8_t)NSH_VAL_BUILTIN) {
        return NSH_ERR_TYPE;
    }

    switch ((enum nsh_builtin_id)sh->nodes[fn_val].i64) {
    case BI_ADD: {
        int64_t sum = 0;
        for (uint32_t i = 0U; i < argc; ++i) {
            if (sh->nodes[args[i]].kind != (uint8_t)NSH_VAL_INT) {
                return NSH_ERR_TYPE;
            }
            sum += sh->nodes[args[i]].i64;
        }
        *out = mk_int(sh, sum);
        return NSH_OK;
    }
    case BI_SUB:
        if (argc != 2U || sh->nodes[args[0]].kind != (uint8_t)NSH_VAL_INT ||
            sh->nodes[args[1]].kind != (uint8_t)NSH_VAL_INT) {
            return NSH_ERR_TYPE;
        }
        *out = mk_int(sh, sh->nodes[args[0]].i64 - sh->nodes[args[1]].i64);
        return NSH_OK;
    case BI_MUL: {
        int64_t prod = 1;
        for (uint32_t i = 0U; i < argc; ++i) {
            if (sh->nodes[args[i]].kind != (uint8_t)NSH_VAL_INT) {
                return NSH_ERR_TYPE;
            }
            prod *= sh->nodes[args[i]].i64;
        }
        *out = mk_int(sh, prod);
        return NSH_OK;
    }
    case BI_DIV:
        if (argc != 2U || sh->nodes[args[0]].kind != (uint8_t)NSH_VAL_INT ||
            sh->nodes[args[1]].kind != (uint8_t)NSH_VAL_INT || sh->nodes[args[1]].i64 == 0) {
            return NSH_ERR_TYPE;
        }
        *out = mk_int(sh, sh->nodes[args[0]].i64 / sh->nodes[args[1]].i64);
        return NSH_OK;
    case BI_EQ:
        if (argc != 2U) {
            return NSH_ERR_ARITY;
        }
        if (sh->nodes[args[0]].kind != sh->nodes[args[1]].kind) {
            *out = mk_bool(sh, false);
            return NSH_OK;
        }
        if (sh->nodes[args[0]].kind == (uint8_t)NSH_VAL_INT || sh->nodes[args[0]].kind == (uint8_t)NSH_VAL_BOOL) {
            *out = mk_bool(sh, sh->nodes[args[0]].i64 == sh->nodes[args[1]].i64);
        } else {
            *out = mk_bool(sh,
                           sh_memeq(sh->str_pool + sh->nodes[args[0]].str_off,
                                    sh->nodes[args[0]].str_len,
                                    sh->str_pool + sh->nodes[args[1]].str_off,
                                    sh->nodes[args[1]].str_len));
        }
        return NSH_OK;
    case BI_LT:
    case BI_GT:
        if (argc != 2U || sh->nodes[args[0]].kind != (uint8_t)NSH_VAL_INT ||
            sh->nodes[args[1]].kind != (uint8_t)NSH_VAL_INT) {
            return NSH_ERR_TYPE;
        }
        *out = mk_bool(sh,
                       sh->nodes[fn_val].i64 == BI_LT ? (sh->nodes[args[0]].i64 < sh->nodes[args[1]].i64)
                                                      : (sh->nodes[args[0]].i64 > sh->nodes[args[1]].i64));
        return NSH_OK;
    case BI_NOT:
        if (argc != 1U) {
            return NSH_ERR_ARITY;
        }
        *out = mk_bool(sh, !is_truthy(sh, args[0]));
        return NSH_OK;
    case BI_LIST: {
        nsh_ref_t acc = NSH_NIL_REF;
        for (uint32_t i = argc; i > 0U; --i) {
            acc = mk_cons(sh, args[i - 1U], acc);
        }
        *out = acc;
        return NSH_OK;
    }
    case BI_COUNT: {
        if (argc != 1U) {
            return NSH_ERR_ARITY;
        }
        int64_t   n   = 0;
        nsh_ref_t cur = args[0];
        while (cur != NSH_NIL_REF && sh->nodes[cur].kind == (uint8_t)NSH_VAL_CONS) {
            n++;
            cur = sh->nodes[cur].cdr;
        }
        *out = mk_int(sh, n);
        return NSH_OK;
    }
    case BI_FIRST:
        if (argc != 1U) {
            return NSH_ERR_ARITY;
        }
        *out = (args[0] != NSH_NIL_REF && sh->nodes[args[0]].kind == (uint8_t)NSH_VAL_CONS) ? sh->nodes[args[0]].car
                                                                                            : NSH_NIL_REF;
        return NSH_OK;
    case BI_TAKE: {
        if (argc != 2U || sh->nodes[args[0]].kind != (uint8_t)NSH_VAL_INT) {
            return NSH_ERR_TYPE;
        }
        int64_t   limit = sh->nodes[args[0]].i64;
        nsh_ref_t cur   = args[1];
        nsh_ref_t rev   = NSH_NIL_REF;
        while (limit > 0 && cur != NSH_NIL_REF && sh->nodes[cur].kind == (uint8_t)NSH_VAL_CONS) {
            rev = mk_cons(sh, sh->nodes[cur].car, rev);
            cur = sh->nodes[cur].cdr;
            limit--;
        }
        *out = reverse_list(sh, rev);
        return NSH_OK;
    }
    case BI_MAP: {
        if (argc != 2U) {
            return NSH_ERR_ARITY;
        }
        nsh_ref_t cur = args[1];
        nsh_ref_t rev = NSH_NIL_REF;
        while (cur != NSH_NIL_REF && sh->nodes[cur].kind == (uint8_t)NSH_VAL_CONS) {
            nsh_ref_t    item   = sh->nodes[cur].car;
            nsh_ref_t    mapped = NSH_NIL_REF;
            nsh_status_t st     = nomos_nsh_apply_callable(sh, args[0], &item, 1U, &mapped);
            if (st != NSH_OK) {
                return st;
            }
            rev = mk_cons(sh, mapped, rev);
            cur = sh->nodes[cur].cdr;
        }
        *out = reverse_list(sh, rev);
        return NSH_OK;
    }
    case BI_FILTER: {
        if (argc != 2U) {
            return NSH_ERR_ARITY;
        }
        nsh_ref_t cur = args[1];
        nsh_ref_t rev = NSH_NIL_REF;
        while (cur != NSH_NIL_REF && sh->nodes[cur].kind == (uint8_t)NSH_VAL_CONS) {
            nsh_ref_t    item = sh->nodes[cur].car;
            nsh_ref_t    pred = NSH_NIL_REF;
            nsh_status_t st   = nomos_nsh_apply_callable(sh, args[0], &item, 1U, &pred);
            if (st != NSH_OK) {
                return st;
            }
            if (is_truthy(sh, pred)) {
                rev = mk_cons(sh, item, rev);
            }
            cur = sh->nodes[cur].cdr;
        }
        *out = reverse_list(sh, rev);
        return NSH_OK;
    }
    case BI_GET:
        if (argc != 2U || sh->nodes[args[1]].kind != (uint8_t)NSH_VAL_KW) {
            return NSH_ERR_TYPE;
        }
        *out = map_lookup_kw(sh, args[0], sh->str_pool + sh->nodes[args[1]].str_off, sh->nodes[args[1]].str_len);
        return NSH_OK;
    case BI_PS: {
        if (sh->kernel == NULL) {
            *out = NSH_NIL_REF;
            return NSH_OK;
        }
        nsh_ref_t rev     = NSH_NIL_REF;
        nsh_ref_t kw_pid  = mk_text(sh, NSH_VAL_KW, "pid", 3U);
        nsh_ref_t kw_name = mk_text(sh, NSH_VAL_KW, "name", 4U);
        nsh_ref_t kw_caps = mk_text(sh, NSH_VAL_KW, "caps", 4U);
        for (uint32_t p = 1U; p < NOMOS_MAX_PROCS; ++p) {
            if (!sh->kernel->procs[p].active) {
                continue;
            }
            int64_t cap_cnt = 0;
            for (uint32_t s = 1U; s < NOMOS_CSPACE_SLOTS; ++s) {
                if (sh->kernel->procs[p].cspace[s].obj_kind != (uint8_t)NOMOS_KOBJ_NONE) {
                    cap_cnt++;
                }
            }
            nsh_ref_t pairs = NSH_NIL_REF;
            pairs           = mk_cons(sh, mk_cons(sh, kw_caps, mk_int(sh, cap_cnt)), pairs);
            pairs           = mk_cons(
                sh,
                mk_cons(sh,
                        kw_name,
                        mk_text(sh, NSH_VAL_STR, sh->kernel->procs[p].name, sh_strlen(sh->kernel->procs[p].name))),
                pairs);
            pairs = mk_cons(sh, mk_cons(sh, kw_pid, mk_int(sh, (int64_t)p)), pairs);
            rev   = mk_cons(sh, mk_tagged(sh, "Process", 7U, mk_map(sh, pairs)), rev);
        }
        *out = reverse_list(sh, rev);
        return NSH_OK;
    }
    case BI_SPAWN: {
        if (argc != 1U || sh->kernel == NULL ||
            (sh->nodes[args[0]].kind != (uint8_t)NSH_VAL_STR && sh->nodes[args[0]].kind != (uint8_t)NSH_VAL_SYM)) {
            return NSH_ERR_TYPE;
        }
        uint32_t child_pid = 0U;
        if (nomos_sys_spawn(sh->kernel,
                            sh->shell_pid,
                            sh->str_pool + sh->nodes[args[0]].str_off,
                            NOMOS_CAP_INVALID,
                            NOMOS_XFER_MOVE,
                            &child_pid,
                            NULL,
                            NULL) != NOMOS_OK) {
            return NSH_ERR_OOM;
        }
        *out = mk_int(sh, (int64_t)child_pid);
        return NSH_OK;
    }
    case BI_QUERY_TAG: {
        if (argc != 1U || sh->store == NULL) {
            return NSH_ERR_TYPE;
        }
        nomos_dl_query_t q;
        sh_zero(&q, sizeof(q));
        q.clause_count  = 1U;
        q.clauses[0].op = NOMOS_DL_TAG_EQ;
        size_t tlen     = sh->nodes[args[0]].str_len < 31U ? sh->nodes[args[0]].str_len : 31U;
        sh_copy(q.clauses[0].str_val, sh->str_pool + sh->nodes[args[0]].str_off, tlen);
        q.clauses[0].str_val[tlen] = '\0';

        const void* arenas[16];
        uint32_t    count = 0U;
        if (nomos_store_query(sh->store, &sh->active_root_cap, 1U, &q, NULL, arenas, 16U, &count) != NOMOS_OK) {
            *out = NSH_NIL_REF;
            return NSH_OK;
        }
        nsh_ref_t rev = NSH_NIL_REF;
        uint32_t  n   = count < 16U ? count : 16U;
        for (uint32_t i = 0U; i < n; ++i) {
            rev = mk_cons(sh, dron_to_nsh_val(sh, arenas[i], ndron_root(arenas[i])), rev);
        }
        *out = reverse_list(sh, rev);
        return NSH_OK;
    }
    case BI_COMPILE_C:
    case BI_COMPILE_SCM: {
        bool is_scm = ((enum nsh_builtin_id)sh->nodes[fn_val].i64 == BI_COMPILE_SCM);
        if (argc != 2U || sh->kernel == NULL || sh->store == NULL) {
            return NSH_ERR_ARITY;
        }
        uint8_t nk = sh->nodes[args[0]].kind;
        if ((nk != (uint8_t)NSH_VAL_SYM && nk != (uint8_t)NSH_VAL_STR) ||
            sh->nodes[args[1]].kind != (uint8_t)NSH_VAL_STR) {
            return NSH_ERR_TYPE;
        }
        char   pkg_name[32];
        size_t pn_len = sh->nodes[args[0]].str_len < 31U ? sh->nodes[args[0]].str_len : 31U;
        sh_copy(pkg_name, sh->str_pool + sh->nodes[args[0]].str_off, pn_len);
        pkg_name[pn_len] = '\0';

        const char* src     = sh->str_pool + sh->nodes[args[1]].str_off;
        size_t      src_len = sh->nodes[args[1]].str_len;

        nir_module_t        mod;
        nomos_lang_diag_t   diag;
        nomos_lang_status_t cst = is_scm ? nomos_scm2nir_compile(src, src_len, &mod, NULL, 0U, &diag)
                                         : nomos_c2nir_compile(src, src_len, &mod, NULL, 0U, &diag);
        if (cst != NOMOS_LANG_OK) {
            return NSH_ERR_EXEC;
        }

        nomos_cap_t pkg_cap = NOMOS_CAP_INVALID;
        void*       pkg_mem = NULL;
        if (nomos_sys_arena_create(sh->kernel, sh->shell_pid, &pkg_cap, &pkg_mem) != NOMOS_OK) {
            return NSH_ERR_OOM;
        }
        const char* lang_tag = is_scm ? "scheme" : "c23";
        if (nomos_package_build_nir(pkg_mem, pkg_name, lang_tag, &mod, NULL) != NOMOS_OK) {
            (void)nomos_sys_cap_drop(sh->kernel, sh->shell_pid, pkg_cap);
            return NSH_ERR_OOM;
        }
        nomos_oid_t    pkg_oid;
        nomos_status_t pst = nomos_store_put(sh->store, sh->shell_pid, &pkg_cap, &pkg_oid);
        (void)nomos_sys_cap_drop(sh->kernel, sh->shell_pid, pkg_cap);
        if (pst != NOMOS_OK) {
            return NSH_ERR_OOM;
        }
        if (nomos_store_attach_to_root(sh->store, sh->shell_pid, sh->active_root_cap, &pkg_oid) != NOMOS_OK) {
            return NSH_ERR_OOM;
        }
        bool    inject_ptr = (mod.param_count >= 1U && mod.param_types[0] == (uint8_t)NIR_TY_PTR);
        uint8_t user_arity = (uint8_t)(inject_ptr ? (mod.param_count - 1U) : mod.param_count);
        nomos_nsh_bind_package(sh, pkg_name, user_arity);

        char oid_hex[65];
        nomos_blake3_hex(pkg_oid.bytes, oid_hex);
        char oid_tag[24] = "blake3/";
        sh_copy(oid_tag + 7U, oid_hex, 16U);
        oid_tag[23] = '\0';

        nsh_ref_t pairs = NSH_NIL_REF;
        pairs           = mk_cons(
            sh, mk_cons(sh, mk_text(sh, NSH_VAL_KW, "oid", 3U), mk_text(sh, NSH_VAL_STR, oid_tag, 23U)), pairs);
        pairs = mk_cons(
            sh, mk_cons(sh, mk_text(sh, NSH_VAL_KW, "arity", 5U), mk_int(sh, (int64_t)mod.param_count)), pairs);
        pairs = mk_cons(
            sh,
            mk_cons(sh, mk_text(sh, NSH_VAL_KW, "lang", 4U), mk_text(sh, NSH_VAL_STR, lang_tag, sh_strlen(lang_tag))),
            pairs);
        pairs = mk_cons(
            sh, mk_cons(sh, mk_text(sh, NSH_VAL_KW, "name", 4U), mk_text(sh, NSH_VAL_STR, pkg_name, pn_len)), pairs);
        *out = mk_tagged(sh, "Package", 7U, mk_map(sh, pairs));
        return NSH_OK;
    }
    case BI_RUN_EL0: {
        if (argc < 1U || sh->store == NULL || sh->exec_nir_fn == NULL) {
            return NSH_ERR_ARITY;
        }
        uint8_t nk = sh->nodes[args[0]].kind;
        if (nk != (uint8_t)NSH_VAL_SYM && nk != (uint8_t)NSH_VAL_STR) {
            return NSH_ERR_TYPE;
        }
        return run_package_by_name(
            sh, sh->str_pool + sh->nodes[args[0]].str_off, sh->nodes[args[0]].str_len, args + 1U, argc - 1U, out);
    }
    case BI_SAVE_STORE: {
        if (argc != 0U) {
            return NSH_ERR_ARITY;
        }
        if (sh->persist_fn == NULL) {
            *out = mk_int(sh, 0);
            return NSH_OK;
        }
        uint32_t sectors = 0U;
        if (!sh->persist_fn(sh->persist_ctx, &sectors)) {
            return NSH_ERR_EXEC;
        }
        *out = mk_int(sh, (int64_t)sectors);
        return NSH_OK;
    }
    default:
        return NSH_ERR_TYPE;
    }
}
