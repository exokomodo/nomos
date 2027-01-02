#include <nomos/aot_x86_64.h>
#include <nomos/blake3.h>
#include <nomos/nsh.h>

enum nsh_builtin_id {
    BI_ADD = 1,
    BI_SUB,
    BI_MUL,
    BI_DIV,
    BI_EQ,
    BI_LT,
    BI_GT,
    BI_NOT,
    BI_LIST,
    BI_COUNT,
    BI_FIRST,
    BI_TAKE,
    BI_MAP,
    BI_FILTER,
    BI_GET,
    BI_PS,
    BI_SPAWN,
    BI_QUERY_TAG,
    BI_COMPILE_C,
    BI_COMPILE_SCM,
    BI_RUN_EL0,
    BI_SAVE_STORE,
};

static void sh_zero(void* dst, size_t n) {
    uint8_t* p = (uint8_t*)dst;
    for (size_t i = 0U; i < n; ++i) {
        p[i] = 0U;
    }
}

static void sh_copy(void* dst, const void* src, size_t n) {
    uint8_t*       d = (uint8_t*)dst;
    const uint8_t* s = (const uint8_t*)src;
    for (size_t i = 0U; i < n; ++i) {
        d[i] = s[i];
    }
}

static size_t sh_strlen(const char* s) {
    size_t n = 0U;
    while (s != NULL && s[n] != '\0') {
        ++n;
    }
    return n;
}

static bool sh_memeq(const char* a, size_t alen, const char* b, size_t blen) {
    if (alen != blen) {
        return false;
    }
    for (size_t i = 0U; i < alen; ++i) {
        if (a[i] != b[i]) {
            return false;
        }
    }
    return true;
}

static bool sh_streq_lit(const char* a, size_t alen, const char* lit) {
    return sh_memeq(a, alen, lit, sh_strlen(lit));
}

static bool alloc_str(nomos_nsh_t* sh, const char* s, size_t len, uint32_t* off_out) {
    if (sh->str_used + len + 1U > NSH_STR_POOL_BYTES) {
        return false;
    }
    uint32_t off = sh->str_used;
    if (len > 0U && s != NULL) {
        sh_copy(sh->str_pool + off, s, len);
    }
    sh->str_pool[off + len] = '\0';
    sh->str_used += (uint32_t)len + 1U;
    *off_out = off;
    return true;
}

static nsh_ref_t alloc_node(nomos_nsh_t* sh, nsh_val_kind_t kind) {
    if (sh->node_count >= NSH_MAX_NODES) {
        return NSH_NIL_REF;
    }
    nsh_ref_t r = sh->node_count++;
    sh_zero(&sh->nodes[r], sizeof(sh->nodes[r]));
    sh->nodes[r].kind = (uint8_t)kind;
    return r;
}

static nsh_ref_t mk_bool(nomos_nsh_t* sh, bool b) {
    nsh_ref_t r = alloc_node(sh, NSH_VAL_BOOL);
    if (r != NSH_NIL_REF) {
        sh->nodes[r].i64 = b ? 1 : 0;
    }
    return r;
}

static nsh_ref_t mk_int(nomos_nsh_t* sh, int64_t v) {
    nsh_ref_t r = alloc_node(sh, NSH_VAL_INT);
    if (r != NSH_NIL_REF) {
        sh->nodes[r].i64 = v;
    }
    return r;
}

static nsh_ref_t mk_text(nomos_nsh_t* sh, nsh_val_kind_t kind, const char* s, size_t len) {
    uint32_t off = 0U;
    if (!alloc_str(sh, s, len, &off)) {
        return NSH_NIL_REF;
    }
    nsh_ref_t r = alloc_node(sh, kind);
    if (r != NSH_NIL_REF) {
        sh->nodes[r].str_off = off;
        sh->nodes[r].str_len = (uint16_t)len;
    }
    return r;
}

static nsh_ref_t mk_cons(nomos_nsh_t* sh, nsh_ref_t car, nsh_ref_t cdr) {
    nsh_ref_t r = alloc_node(sh, NSH_VAL_CONS);
    if (r != NSH_NIL_REF) {
        sh->nodes[r].car = car;
        sh->nodes[r].cdr = cdr;
    }
    return r;
}

static nsh_ref_t mk_map(nomos_nsh_t* sh, nsh_ref_t pairs_list) {
    nsh_ref_t r = alloc_node(sh, NSH_VAL_MAP);
    if (r != NSH_NIL_REF) {
        sh->nodes[r].car = pairs_list;
    }
    return r;
}

static nsh_ref_t mk_tagged(nomos_nsh_t* sh, const char* tag, size_t tag_len, nsh_ref_t inner) {
    uint32_t off = 0U;
    if (!alloc_str(sh, tag, tag_len, &off)) {
        return NSH_NIL_REF;
    }
    nsh_ref_t r = alloc_node(sh, NSH_VAL_TAGGED);
    if (r != NSH_NIL_REF) {
        sh->nodes[r].str_off = off;
        sh->nodes[r].str_len = (uint16_t)tag_len;
        sh->nodes[r].car     = inner;
    }
    return r;
}

static void bind_global(nomos_nsh_t* sh, const char* name, size_t len, nsh_ref_t val) {
    size_t clen = len < 31U ? len : 31U;
    for (uint32_t i = 0U; i < NSH_MAX_ENV_VARS; ++i) {
        if (sh->globals[i].used && sh_memeq(sh->globals[i].name, sh_strlen(sh->globals[i].name), name, clen)) {
            sh->globals[i].val = val;
            return;
        }
    }
    for (uint32_t i = 0U; i < NSH_MAX_ENV_VARS; ++i) {
        if (!sh->globals[i].used) {
            sh->globals[i].used = true;
            sh_copy(sh->globals[i].name, name, clen);
            sh->globals[i].name[clen] = '\0';
            sh->globals[i].val        = val;
            return;
        }
    }
}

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

/* ---------------- Reader (S-expressions, 'quote, {:maps}, ^Tags) ---------------- */

typedef struct nsh_lexer {
    const char*  src;
    size_t       len;
    size_t       pos;
    nomos_nsh_t* sh;
} nsh_lexer_t;

static bool l_ws(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }

static bool l_delim(char c) {
    return l_ws(c) || c == '(' || c == ')' || c == '{' || c == '}' || c == '"' || c == ';' || c == '|';
}

static void l_skip(nsh_lexer_t* lx) {
    while (lx->pos < lx->len) {
        char c = lx->src[lx->pos];
        if (l_ws(c)) {
            lx->pos++;
        } else if (c == ';') {
            while (lx->pos < lx->len && lx->src[lx->pos] != '\n') {
                lx->pos++;
            }
        } else {
            break;
        }
    }
}

static nsh_status_t read_expr(nsh_lexer_t* lx, nsh_ref_t* out, bool* was_parens_out);

static nsh_ref_t reverse_list(nomos_nsh_t* sh, nsh_ref_t list) {
    nsh_ref_t acc = NSH_NIL_REF;
    while (list != NSH_NIL_REF && sh->nodes[list].kind == (uint8_t)NSH_VAL_CONS) {
        acc  = mk_cons(sh, sh->nodes[list].car, acc);
        list = sh->nodes[list].cdr;
    }
    return acc;
}

static nsh_status_t read_expr(nsh_lexer_t* lx, nsh_ref_t* out, bool* was_parens_out) {
    if (was_parens_out != NULL) {
        *was_parens_out = false;
    }
    l_skip(lx);
    if (lx->pos >= lx->len) {
        return NSH_ERR_SYNTAX;
    }
    char c = lx->src[lx->pos];

    if (c == '\'') {
        lx->pos++;
        nsh_ref_t    inner = NSH_NIL_REF;
        nsh_status_t st    = read_expr(lx, &inner, NULL);
        if (st != NSH_OK) {
            return st;
        }
        nsh_ref_t qsym = mk_text(lx->sh, NSH_VAL_SYM, "quote", 5U);
        *out           = mk_cons(lx->sh, qsym, mk_cons(lx->sh, inner, NSH_NIL_REF));
        if (was_parens_out != NULL) {
            *was_parens_out = true;
        }
        return NSH_OK;
    }

    if (c == '"') {
        lx->pos++;
        char   decoded[2048];
        size_t dlen = 0U;
        while (lx->pos < lx->len && lx->src[lx->pos] != '"') {
            char ch = lx->src[lx->pos++];
            if (ch == '\\' && lx->pos < lx->len) {
                char esc = lx->src[lx->pos++];
                if (esc == 'n') {
                    ch = '\n';
                } else if (esc == 't') {
                    ch = '\t';
                } else if (esc == 'r') {
                    ch = '\r';
                } else {
                    ch = esc;
                }
            }
            if (dlen + 1U >= sizeof(decoded)) {
                return NSH_ERR_OOM;
            }
            decoded[dlen++] = ch;
        }
        if (lx->pos >= lx->len) {
            return NSH_ERR_SYNTAX;
        }
        *out = mk_text(lx->sh, NSH_VAL_STR, decoded, dlen);
        lx->pos++;
        return NSH_OK;
    }

    if (c == '^') {
        lx->pos++;
        size_t start = lx->pos;
        while (lx->pos < lx->len && !l_delim(lx->src[lx->pos])) {
            lx->pos++;
        }
        if (lx->pos == start) {
            return NSH_ERR_SYNTAX;
        }
        size_t       tlen  = lx->pos - start;
        nsh_ref_t    inner = NSH_NIL_REF;
        nsh_status_t st    = read_expr(lx, &inner, NULL);
        if (st != NSH_OK) {
            return st;
        }
        *out = mk_tagged(lx->sh, lx->src + start, tlen, inner);
        return NSH_OK;
    }

    if (c == '(') {
        if (was_parens_out != NULL) {
            *was_parens_out = true;
        }
        lx->pos++;
        nsh_ref_t rev = NSH_NIL_REF;
        while (true) {
            l_skip(lx);
            if (lx->pos >= lx->len) {
                return NSH_ERR_SYNTAX;
            }
            if (lx->src[lx->pos] == ')') {
                lx->pos++;
                *out = reverse_list(lx->sh, rev);
                return NSH_OK;
            }
            nsh_ref_t    item = NSH_NIL_REF;
            nsh_status_t st   = read_expr(lx, &item, NULL);
            if (st != NSH_OK) {
                return st;
            }
            rev = mk_cons(lx->sh, item, rev);
        }
    }

    if (c == '{') {
        lx->pos++;
        nsh_ref_t rev_pairs = NSH_NIL_REF;
        while (true) {
            l_skip(lx);
            if (lx->pos >= lx->len) {
                return NSH_ERR_SYNTAX;
            }
            if (lx->src[lx->pos] == '}') {
                lx->pos++;
                *out = mk_map(lx->sh, reverse_list(lx->sh, rev_pairs));
                return NSH_OK;
            }
            nsh_ref_t k = NSH_NIL_REF;
            nsh_ref_t v = NSH_NIL_REF;
            if (read_expr(lx, &k, NULL) != NSH_OK || read_expr(lx, &v, NULL) != NSH_OK) {
                return NSH_ERR_SYNTAX;
            }
            rev_pairs = mk_cons(lx->sh, mk_cons(lx->sh, k, v), rev_pairs);
        }
    }

    if (c == ')' || c == '}' || c == '|') {
        return NSH_ERR_SYNTAX;
    }

    size_t start = lx->pos;
    while (lx->pos < lx->len && !l_delim(lx->src[lx->pos])) {
        lx->pos++;
    }
    const char* tok  = lx->src + start;
    size_t      tlen = lx->pos - start;

    if (sh_streq_lit(tok, tlen, "nil")) {
        *out = NSH_NIL_REF;
        return NSH_OK;
    }
    if (sh_streq_lit(tok, tlen, "#t")) {
        *out = mk_bool(lx->sh, true);
        return NSH_OK;
    }
    if (sh_streq_lit(tok, tlen, "#f")) {
        *out = mk_bool(lx->sh, false);
        return NSH_OK;
    }
    if (tok[0] == ':' && tlen > 1U) {
        *out = mk_text(lx->sh, NSH_VAL_KW, tok + 1U, tlen - 1U);
        return NSH_OK;
    }

    /* Signed decimal integer check */
    size_t di = (tok[0] == '-' || tok[0] == '+') ? 1U : 0U;
    if (di < tlen) {
        bool    all_digits = true;
        int64_t acc        = 0;
        for (size_t i = di; i < tlen; ++i) {
            if (tok[i] < '0' || tok[i] > '9') {
                all_digits = false;
                break;
            }
            acc = acc * 10 + (tok[i] - '0');
        }
        if (all_digits) {
            *out = mk_int(lx->sh, tok[0] == '-' ? -acc : acc);
            return NSH_OK;
        }
    }

    *out = mk_text(lx->sh, NSH_VAL_SYM, tok, tlen);
    return NSH_OK;
}

/* ---------------- Evaluator ---------------- */

typedef struct local_frame {
    const struct local_frame* parent;
    uint8_t                   count;
    const char*               names[NSH_MAX_CLOSURE_PARAMS];
    uint16_t                  lens[NSH_MAX_CLOSURE_PARAMS];
    nsh_ref_t                 vals[NSH_MAX_CLOSURE_PARAMS];
} local_frame_t;

static bool
lookup_sym(const nomos_nsh_t* sh, const local_frame_t* env, const char* name, size_t len, nsh_ref_t* val_out) {
    for (const local_frame_t* f = env; f != NULL; f = f->parent) {
        for (uint8_t i = 0U; i < f->count; ++i) {
            if (sh_memeq(f->names[i], f->lens[i], name, len)) {
                *val_out = f->vals[i];
                return true;
            }
        }
    }
    for (uint32_t i = 0U; i < NSH_MAX_ENV_VARS; ++i) {
        if (sh->globals[i].used && sh_memeq(sh->globals[i].name, sh_strlen(sh->globals[i].name), name, len)) {
            *val_out = sh->globals[i].val;
            return true;
        }
    }
    return false;
}

static bool is_truthy(const nomos_nsh_t* sh, nsh_ref_t r) {
    if (r == NSH_NIL_REF) {
        return false;
    }
    if (sh->nodes[r].kind == (uint8_t)NSH_VAL_BOOL && sh->nodes[r].i64 == 0) {
        return false;
    }
    return true;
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

static nsh_status_t eval_ast(nomos_nsh_t* sh, const local_frame_t* env, nsh_ref_t expr, nsh_ref_t* out);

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

static nsh_status_t
apply_callable(nomos_nsh_t* sh, nsh_ref_t fn_val, const nsh_ref_t* args, uint32_t argc, nsh_ref_t* out) {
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
        return eval_ast(sh, &frame, cl->car, out);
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
            nsh_status_t st     = apply_callable(sh, args[0], &item, 1U, &mapped);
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
            nsh_status_t st   = apply_callable(sh, args[0], &item, 1U, &pred);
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

static nsh_status_t eval_ast(nomos_nsh_t* sh, const local_frame_t* env, nsh_ref_t expr, nsh_ref_t* out) {
    if (expr == NSH_NIL_REF) {
        *out = NSH_NIL_REF;
        return NSH_OK;
    }
    uint8_t k = sh->nodes[expr].kind;
    if (k == (uint8_t)NSH_VAL_BOOL || k == (uint8_t)NSH_VAL_INT || k == (uint8_t)NSH_VAL_STR ||
        k == (uint8_t)NSH_VAL_KW || k == (uint8_t)NSH_VAL_BUILTIN || k == (uint8_t)NSH_VAL_CLOSURE ||
        k == (uint8_t)NSH_VAL_PKG_PROC) {
        *out = expr;
        return NSH_OK;
    }
    if (k == (uint8_t)NSH_VAL_SYM) {
        if (!lookup_sym(sh, env, sh->str_pool + sh->nodes[expr].str_off, sh->nodes[expr].str_len, out)) {
            return NSH_ERR_UNBOUND;
        }
        return NSH_OK;
    }
    if (k == (uint8_t)NSH_VAL_TAGGED) {
        nsh_ref_t    inner = NSH_NIL_REF;
        nsh_status_t st    = eval_ast(sh, env, sh->nodes[expr].car, &inner);
        if (st != NSH_OK) {
            return st;
        }
        *out = mk_tagged(sh, sh->str_pool + sh->nodes[expr].str_off, sh->nodes[expr].str_len, inner);
        return NSH_OK;
    }
    if (k == (uint8_t)NSH_VAL_MAP) {
        nsh_ref_t cur = sh->nodes[expr].car;
        nsh_ref_t rev = NSH_NIL_REF;
        while (cur != NSH_NIL_REF) {
            nsh_ref_t pair = sh->nodes[cur].car;
            nsh_ref_t ek   = NSH_NIL_REF;
            nsh_ref_t ev   = NSH_NIL_REF;
            if (eval_ast(sh, env, sh->nodes[pair].car, &ek) != NSH_OK ||
                eval_ast(sh, env, sh->nodes[pair].cdr, &ev) != NSH_OK) {
                return NSH_ERR_TYPE;
            }
            rev = mk_cons(sh, mk_cons(sh, ek, ev), rev);
            cur = sh->nodes[cur].cdr;
        }
        *out = mk_map(sh, reverse_list(sh, rev));
        return NSH_OK;
    }

    /* CONS call or special form */
    nsh_ref_t head = sh->nodes[expr].car;
    nsh_ref_t rest = sh->nodes[expr].cdr;

    if (sh->nodes[head].kind == (uint8_t)NSH_VAL_SYM) {
        const char* sname = sh->str_pool + sh->nodes[head].str_off;
        size_t      slen  = sh->nodes[head].str_len;

        if (sh_streq_lit(sname, slen, "quote")) {
            if (rest == NSH_NIL_REF) {
                return NSH_ERR_ARITY;
            }
            *out = sh->nodes[rest].car;
            return NSH_OK;
        }
        if (sh_streq_lit(sname, slen, "values")) {
            if (rest == NSH_NIL_REF) {
                return NSH_ERR_ARITY;
            }
            return eval_ast(sh, env, sh->nodes[rest].car, out);
        }
        if (sh_streq_lit(sname, slen, "def")) {
            if (rest == NSH_NIL_REF || sh->nodes[rest].cdr == NSH_NIL_REF) {
                return NSH_ERR_ARITY;
            }
            nsh_ref_t name_sym = sh->nodes[rest].car;
            if (sh->nodes[name_sym].kind != (uint8_t)NSH_VAL_SYM) {
                return NSH_ERR_TYPE;
            }
            nsh_ref_t    val = NSH_NIL_REF;
            nsh_status_t st  = eval_ast(sh, env, sh->nodes[sh->nodes[rest].cdr].car, &val);
            if (st != NSH_OK) {
                return st;
            }
            bind_global(sh, sh->str_pool + sh->nodes[name_sym].str_off, sh->nodes[name_sym].str_len, val);
            *out = val;
            return NSH_OK;
        }
        if (sh_streq_lit(sname, slen, "if")) {
            if (rest == NSH_NIL_REF || sh->nodes[rest].cdr == NSH_NIL_REF) {
                return NSH_ERR_ARITY;
            }
            nsh_ref_t    cond_v = NSH_NIL_REF;
            nsh_status_t st     = eval_ast(sh, env, sh->nodes[rest].car, &cond_v);
            if (st != NSH_OK) {
                return st;
            }
            nsh_ref_t tail = sh->nodes[rest].cdr;
            if (is_truthy(sh, cond_v)) {
                return eval_ast(sh, env, sh->nodes[tail].car, out);
            }
            nsh_ref_t else_part = sh->nodes[tail].cdr;
            if (else_part == NSH_NIL_REF) {
                *out = NSH_NIL_REF;
                return NSH_OK;
            }
            return eval_ast(sh, env, sh->nodes[else_part].car, out);
        }
        if (sh_streq_lit(sname, slen, "fn")) {
            if (rest == NSH_NIL_REF || sh->nodes[rest].cdr == NSH_NIL_REF) {
                return NSH_ERR_ARITY;
            }
            nsh_ref_t plist   = sh->nodes[rest].car;
            nsh_ref_t body    = sh->nodes[sh->nodes[rest].cdr].car;
            nsh_ref_t cl      = alloc_node(sh, NSH_VAL_CLOSURE);
            sh->nodes[cl].car = body;
            uint8_t pc        = 0U;
            while (plist != NSH_NIL_REF && sh->nodes[plist].kind == (uint8_t)NSH_VAL_CONS) {
                if (pc >= NSH_MAX_CLOSURE_PARAMS) {
                    return NSH_ERR_ARITY;
                }
                nsh_ref_t psym = sh->nodes[plist].car;
                if (sh->nodes[psym].kind != (uint8_t)NSH_VAL_SYM) {
                    return NSH_ERR_TYPE;
                }
                sh->nodes[cl].param_syms[pc] = (uint16_t)sh->nodes[psym].str_off;
                sh->nodes[cl].param_lens[pc] = sh->nodes[psym].str_len;
                pc++;
                plist = sh->nodes[plist].cdr;
            }
            sh->nodes[cl].param_count = pc;
            *out                      = cl;
            return NSH_OK;
        }
    }

    nsh_ref_t    fn_val = NSH_NIL_REF;
    nsh_status_t st     = eval_ast(sh, env, head, &fn_val);
    if (st != NSH_OK) {
        return st;
    }
    nsh_ref_t evaled_args[12];
    uint32_t  argc = 0U;
    nsh_ref_t cur  = rest;
    while (cur != NSH_NIL_REF && sh->nodes[cur].kind == (uint8_t)NSH_VAL_CONS) {
        if (argc >= 12U) {
            return NSH_ERR_ARITY;
        }
        st = eval_ast(sh, env, sh->nodes[cur].car, &evaled_args[argc++]);
        if (st != NSH_OK) {
            return st;
        }
        cur = sh->nodes[cur].cdr;
    }
    return apply_callable(sh, fn_val, evaled_args, argc, out);
}

static bool is_zero_arg_callable(const nomos_nsh_t* sh, nsh_ref_t v) {
    if (sh->nodes[v].kind == (uint8_t)NSH_VAL_BUILTIN || sh->nodes[v].kind == (uint8_t)NSH_VAL_PKG_PROC) {
        return sh->nodes[v].min_arity == 0U;
    }
    if (sh->nodes[v].kind == (uint8_t)NSH_VAL_CLOSURE) {
        return sh->nodes[v].param_count == 0U;
    }
    return false;
}

static nsh_ref_t append_one(nomos_nsh_t* sh, nsh_ref_t list, nsh_ref_t tail_elem) {
    nsh_ref_t rev = NSH_NIL_REF;
    while (list != NSH_NIL_REF && sh->nodes[list].kind == (uint8_t)NSH_VAL_CONS) {
        rev  = mk_cons(sh, sh->nodes[list].car, rev);
        list = sh->nodes[list].cdr;
    }
    rev = mk_cons(sh, tail_elem, rev);
    return reverse_list(sh, rev);
}

typedef struct nsh_gc_ctx {
    uint32_t   node_count;
    uint32_t   str_used;
    nsh_node_t nodes[256];
    char       strs[4096];
} nsh_gc_ctx_t;

static nsh_ref_t gc_copy_ref(const nomos_nsh_t* sh, nsh_gc_ctx_t* gc, nsh_ref_t r) {
    if (r == NSH_NIL_REF || r >= sh->node_count || gc->node_count >= 256U) {
        return NSH_NIL_REF;
    }
    const nsh_node_t* src = &sh->nodes[r];
    if (src->kind == (uint8_t)NSH_VAL_NIL) {
        return NSH_NIL_REF;
    }
    nsh_ref_t  dst_idx = gc->node_count++;
    nsh_node_t nd      = *src;
    if (nd.str_len > 0U && gc->str_used + nd.str_len + 1U <= sizeof(gc->strs)) {
        uint32_t off = gc->str_used;
        sh_copy(gc->strs + off, sh->str_pool + nd.str_off, nd.str_len);
        gc->strs[off + nd.str_len] = '\0';
        gc->str_used += (uint32_t)nd.str_len + 1U;
        nd.str_off = off;
    }
    if (nd.kind == (uint8_t)NSH_VAL_CLOSURE) {
        for (uint8_t p = 0U; p < nd.param_count; ++p) {
            uint16_t plen = nd.param_lens[p];
            if (gc->str_used + plen + 1U <= sizeof(gc->strs)) {
                uint16_t poff = (uint16_t)gc->str_used;
                sh_copy(gc->strs + poff, sh->str_pool + nd.param_syms[p], plen);
                gc->strs[poff + plen] = '\0';
                gc->str_used += (uint32_t)plen + 1U;
                nd.param_syms[p] = poff;
            }
        }
        nd.car = gc_copy_ref(sh, gc, nd.car);
    } else if (nd.kind == (uint8_t)NSH_VAL_CONS) {
        nd.car = gc_copy_ref(sh, gc, nd.car);
        nd.cdr = gc_copy_ref(sh, gc, nd.cdr);
    } else if (nd.kind == (uint8_t)NSH_VAL_MAP || nd.kind == (uint8_t)NSH_VAL_TAGGED) {
        nd.car = gc_copy_ref(sh, gc, nd.car);
    }
    gc->nodes[dst_idx] = nd;
    return dst_idx;
}

static void nsh_compact_if_needed(nomos_nsh_t* sh) {
    if (sh->node_count < (NSH_MAX_NODES - 384U) && sh->str_used < (NSH_STR_POOL_BYTES - 3072U)) {
        return;
    }
    nsh_gc_ctx_t gc;
    sh_zero(&gc, sizeof(gc));
    gc.node_count    = 1U;
    gc.nodes[0].kind = (uint8_t)NSH_VAL_NIL;

    nsh_ref_t new_vals[NSH_MAX_ENV_VARS];
    for (uint32_t i = 0U; i < NSH_MAX_ENV_VARS; ++i) {
        new_vals[i] = sh->globals[i].used ? gc_copy_ref(sh, &gc, sh->globals[i].val) : NSH_NIL_REF;
    }
    sh_copy(sh->nodes, gc.nodes, gc.node_count * sizeof(nsh_node_t));
    sh_copy(sh->str_pool, gc.strs, gc.str_used);
    sh->node_count = gc.node_count;
    sh->str_used   = gc.str_used;
    for (uint32_t i = 0U; i < NSH_MAX_ENV_VARS; ++i) {
        if (sh->globals[i].used) {
            sh->globals[i].val = new_vals[i];
        }
    }
}

nsh_status_t nomos_nsh_eval_line(nomos_nsh_t* sh, const char* line, nsh_ref_t* result_out) {
    if (sh == NULL || line == NULL || result_out == NULL) {
        return NSH_ERR_SYNTAX;
    }
    nsh_compact_if_needed(sh);
    nsh_lexer_t lx = {.src = line, .len = sh_strlen(line), .pos = 0U, .sh = sh};

    bool      has_pipe_val = false;
    nsh_ref_t pipe_val     = NSH_NIL_REF;

    while (true) {
        nsh_ref_t stage_tokens[12];
        bool      first_was_parens = false;
        uint32_t  tok_count        = 0U;

        while (true) {
            l_skip(&lx);
            if (lx.pos >= lx.len || lx.src[lx.pos] == '|') {
                break;
            }
            if (tok_count >= 12U) {
                return NSH_ERR_ARITY;
            }
            bool         wp = false;
            nsh_status_t st = read_expr(&lx, &stage_tokens[tok_count], &wp);
            if (st != NSH_OK) {
                return st;
            }
            if (tok_count == 0U) {
                first_was_parens = wp;
            }
            tok_count++;
        }

        if (tok_count == 0U) {
            if (!has_pipe_val && lx.pos >= lx.len) {
                *result_out = NSH_NIL_REF;
                return NSH_OK;
            }
            return NSH_ERR_SYNTAX;
        }

        nsh_ref_t stage_ast = NSH_NIL_REF;
        if (!has_pipe_val) {
            if (tok_count == 1U) {
                if (!first_was_parens && sh->nodes[stage_tokens[0]].kind == (uint8_t)NSH_VAL_SYM) {
                    /* Bare single symbol: auto-call if 0-arg callable, else return data value! */
                    nsh_ref_t    resolved = NSH_NIL_REF;
                    nsh_status_t st       = eval_ast(sh, NULL, stage_tokens[0], &resolved);
                    if (st != NSH_OK) {
                        return st;
                    }
                    if (is_zero_arg_callable(sh, resolved)) {
                        stage_ast = mk_cons(sh, stage_tokens[0], NSH_NIL_REF);
                    } else {
                        pipe_val     = resolved;
                        has_pipe_val = true;
                        goto next_stage;
                    }
                } else {
                    stage_ast = stage_tokens[0];
                }
            } else {
                /* Bare multi-token call: `foo 1 2 (bar 3)` -> `(foo 1 2 (bar 3))` */
                for (uint32_t i = tok_count; i > 0U; --i) {
                    stage_ast = mk_cons(sh, stage_tokens[i - 1U], stage_ast);
                }
            }
        } else {
            /* Subsequent `|` pipeline stage: thread quoted/literal `pipe_val` into final arg */
            nsh_ref_t q_sym       = mk_text(sh, NSH_VAL_SYM, "quote", 5U);
            nsh_ref_t quoted_pipe = mk_cons(sh, q_sym, mk_cons(sh, pipe_val, NSH_NIL_REF));
            if (tok_count == 1U && first_was_parens && sh->nodes[stage_tokens[0]].kind == (uint8_t)NSH_VAL_CONS) {
                stage_ast = append_one(sh, stage_tokens[0], quoted_pipe);
            } else {
                stage_ast = mk_cons(sh, quoted_pipe, NSH_NIL_REF);
                for (uint32_t i = tok_count; i > 0U; --i) {
                    stage_ast = mk_cons(sh, stage_tokens[i - 1U], stage_ast);
                }
            }
        }

        nsh_status_t est = eval_ast(sh, NULL, stage_ast, &pipe_val);
        if (est != NSH_OK) {
            return est;
        }
        has_pipe_val = true;

    next_stage:
        l_skip(&lx);
        if (lx.pos < lx.len && lx.src[lx.pos] == '|') {
            lx.pos++;
            continue;
        }
        break;
    }

    *result_out = pipe_val;
    return NSH_OK;
}

nsh_val_kind_t nomos_nsh_kind(const nomos_nsh_t* sh, nsh_ref_t ref) {
    if (sh == NULL || ref >= sh->node_count) {
        return NSH_VAL_NIL;
    }
    return (nsh_val_kind_t)sh->nodes[ref].kind;
}

int64_t nomos_nsh_as_int(const nomos_nsh_t* sh, nsh_ref_t ref) {
    if (sh == NULL || ref >= sh->node_count) {
        return 0;
    }
    return sh->nodes[ref].i64;
}

typedef struct nsh_fmt {
    char*  buf;
    size_t cap;
    size_t len;
} nsh_fmt_t;

static bool nf_putc(nsh_fmt_t* f, char c) {
    if (f->len + 1U >= f->cap) {
        return false;
    }
    f->buf[f->len++] = c;
    return true;
}

static bool nf_puts(nsh_fmt_t* f, const char* s, size_t n) {
    if (f->len + n >= f->cap) {
        return false;
    }
    sh_copy(f->buf + f->len, s, n);
    f->len += n;
    return true;
}

static bool nf_put_i64(nsh_fmt_t* f, int64_t v) {
    if (v < 0) {
        if (!nf_putc(f, '-')) {
            return false;
        }
        v = -v;
    }
    if (v == 0) {
        return nf_putc(f, '0');
    }
    char   digits[24];
    size_t n = 0U;
    while (v > 0) {
        digits[n++] = (char)('0' + (v % 10));
        v /= 10;
    }
    while (n > 0U) {
        if (!nf_putc(f, digits[--n])) {
            return false;
        }
    }
    return true;
}

static bool fmt_rec(const nomos_nsh_t* sh, nsh_ref_t r, nsh_fmt_t* f) {
    if (r == NSH_NIL_REF) {
        return nf_puts(f, "nil", 3U);
    }
    const nsh_node_t* nd = &sh->nodes[r];
    switch ((nsh_val_kind_t)nd->kind) {
    case NSH_VAL_NIL:
        return nf_puts(f, "nil", 3U);
    case NSH_VAL_BOOL:
        return nf_puts(f, nd->i64 != 0 ? "#t" : "#f", 2U);
    case NSH_VAL_INT:
        return nf_put_i64(f, nd->i64);
    case NSH_VAL_STR:
        return nf_putc(f, '"') && nf_puts(f, sh->str_pool + nd->str_off, nd->str_len) && nf_putc(f, '"');
    case NSH_VAL_SYM:
        return nf_puts(f, sh->str_pool + nd->str_off, nd->str_len);
    case NSH_VAL_KW:
        return nf_putc(f, ':') && nf_puts(f, sh->str_pool + nd->str_off, nd->str_len);
    case NSH_VAL_BUILTIN:
        return nf_puts(f, "<proc:", 6U) && nf_puts(f, sh->str_pool + nd->str_off, nd->str_len) && nf_putc(f, '>');
    case NSH_VAL_CLOSURE:
        return nf_puts(f, "<fn>", 4U);
    case NSH_VAL_PKG_PROC:
        return nf_puts(f, "<pkg:", 5U) && nf_puts(f, sh->str_pool + nd->str_off, nd->str_len) && nf_putc(f, '>');
    case NSH_VAL_TAGGED:
        return nf_putc(f, '^') && nf_puts(f, sh->str_pool + nd->str_off, nd->str_len) && nf_putc(f, ' ') &&
               fmt_rec(sh, nd->car, f);
    case NSH_VAL_CONS: {
        if (!nf_putc(f, '(')) {
            return false;
        }
        nsh_ref_t cur   = r;
        bool      first = true;
        while (cur != NSH_NIL_REF && sh->nodes[cur].kind == (uint8_t)NSH_VAL_CONS) {
            if (!first && !nf_putc(f, ' ')) {
                return false;
            }
            first = false;
            if (!fmt_rec(sh, sh->nodes[cur].car, f)) {
                return false;
            }
            cur = sh->nodes[cur].cdr;
        }
        return nf_putc(f, ')');
    }
    case NSH_VAL_MAP: {
        if (!nf_putc(f, '{')) {
            return false;
        }
        nsh_ref_t cur   = nd->car;
        bool      first = true;
        while (cur != NSH_NIL_REF && sh->nodes[cur].kind == (uint8_t)NSH_VAL_CONS) {
            if (!first && !nf_putc(f, ' ')) {
                return false;
            }
            first          = false;
            nsh_ref_t pair = sh->nodes[cur].car;
            if (!fmt_rec(sh, sh->nodes[pair].car, f) || !nf_putc(f, ' ') || !fmt_rec(sh, sh->nodes[pair].cdr, f)) {
                return false;
            }
            cur = sh->nodes[cur].cdr;
        }
        return nf_putc(f, '}');
    }
    default:
        return false;
    }
}

nsh_status_t
nomos_nsh_format(const nomos_nsh_t* sh, nsh_ref_t ref, char* out_buf, size_t out_cap, size_t* written_out) {
    if (sh == NULL || out_buf == NULL || out_cap == 0U) {
        return NSH_ERR_SYNTAX;
    }
    nsh_fmt_t f = {.buf = out_buf, .cap = out_cap, .len = 0U};
    if (!fmt_rec(sh, ref, &f)) {
        return NSH_ERR_OOM;
    }
    f.buf[f.len] = '\0';
    if (written_out != NULL) {
        *written_out = f.len;
    }
    return NSH_OK;
}
