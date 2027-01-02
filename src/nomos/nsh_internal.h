#ifndef NOMOS_NSH_INTERNAL_H
#define NOMOS_NSH_INTERNAL_H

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

inline static void sh_zero(void* dst, size_t n) {
    uint8_t* p = (uint8_t*)dst;
    for (size_t i = 0U; i < n; ++i) {
        p[i] = 0U;
    }
}

inline static void sh_copy(void* dst, const void* src, size_t n) {
    uint8_t*       d = (uint8_t*)dst;
    const uint8_t* s = (const uint8_t*)src;
    for (size_t i = 0U; i < n; ++i) {
        d[i] = s[i];
    }
}

inline static size_t sh_strlen(const char* s) {
    size_t n = 0U;
    while (s != NULL && s[n] != '\0') {
        ++n;
    }
    return n;
}

inline static bool sh_memeq(const char* a, size_t alen, const char* b, size_t blen) {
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

inline static bool sh_streq_lit(const char* a, size_t alen, const char* lit) {
    return sh_memeq(a, alen, lit, sh_strlen(lit));
}

inline static bool alloc_str(nomos_nsh_t* sh, const char* s, size_t len, uint32_t* off_out) {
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

inline static nsh_ref_t alloc_node(nomos_nsh_t* sh, nsh_val_kind_t kind) {
    if (sh->node_count >= NSH_MAX_NODES) {
        return NSH_NIL_REF;
    }
    nsh_ref_t r = sh->node_count++;
    sh_zero(&sh->nodes[r], sizeof(sh->nodes[r]));
    sh->nodes[r].kind = (uint8_t)kind;
    return r;
}

inline static nsh_ref_t mk_bool(nomos_nsh_t* sh, bool b) {
    nsh_ref_t r = alloc_node(sh, NSH_VAL_BOOL);
    if (r != NSH_NIL_REF) {
        sh->nodes[r].i64 = b ? 1 : 0;
    }
    return r;
}

inline static nsh_ref_t mk_int(nomos_nsh_t* sh, int64_t v) {
    nsh_ref_t r = alloc_node(sh, NSH_VAL_INT);
    if (r != NSH_NIL_REF) {
        sh->nodes[r].i64 = v;
    }
    return r;
}

inline static nsh_ref_t mk_text(nomos_nsh_t* sh, nsh_val_kind_t kind, const char* s, size_t len) {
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

inline static nsh_ref_t mk_cons(nomos_nsh_t* sh, nsh_ref_t car, nsh_ref_t cdr) {
    nsh_ref_t r = alloc_node(sh, NSH_VAL_CONS);
    if (r != NSH_NIL_REF) {
        sh->nodes[r].car = car;
        sh->nodes[r].cdr = cdr;
    }
    return r;
}

inline static nsh_ref_t mk_map(nomos_nsh_t* sh, nsh_ref_t pairs_list) {
    nsh_ref_t r = alloc_node(sh, NSH_VAL_MAP);
    if (r != NSH_NIL_REF) {
        sh->nodes[r].car = pairs_list;
    }
    return r;
}

inline static nsh_ref_t mk_tagged(nomos_nsh_t* sh, const char* tag, size_t tag_len, nsh_ref_t inner) {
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

inline static void bind_global(nomos_nsh_t* sh, const char* name, size_t len, nsh_ref_t val) {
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

/* ---------------- Reader (S-expressions, 'quote, {:maps}, ^Tags) ---------------- */

typedef struct nsh_lexer {
    const char*  src;
    size_t       len;
    size_t       pos;
    nomos_nsh_t* sh;
} nsh_lexer_t;

inline static bool l_ws(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }

inline static bool l_delim(char c) {
    return l_ws(c) || c == '(' || c == ')' || c == '{' || c == '}' || c == '"' || c == ';' || c == '|';
}

inline static void l_skip(nsh_lexer_t* lx) {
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

inline static nsh_ref_t reverse_list(nomos_nsh_t* sh, nsh_ref_t list) {
    nsh_ref_t acc = NSH_NIL_REF;
    while (list != NSH_NIL_REF && sh->nodes[list].kind == (uint8_t)NSH_VAL_CONS) {
        acc  = mk_cons(sh, sh->nodes[list].car, acc);
        list = sh->nodes[list].cdr;
    }
    return acc;
}

/* ---------------- Evaluator ---------------- */

typedef struct local_frame {
    const struct local_frame* parent;
    uint8_t                   count;
    const char*               names[NSH_MAX_CLOSURE_PARAMS];
    uint16_t                  lens[NSH_MAX_CLOSURE_PARAMS];
    nsh_ref_t                 vals[NSH_MAX_CLOSURE_PARAMS];
} local_frame_t;

inline static bool is_truthy(const nomos_nsh_t* sh, nsh_ref_t r) {
    if (r == NSH_NIL_REF) {
        return false;
    }
    if (sh->nodes[r].kind == (uint8_t)NSH_VAL_BOOL && sh->nodes[r].i64 == 0) {
        return false;
    }
    return true;
}

nsh_status_t nomos_nsh_read_expr(nsh_lexer_t* lx, nsh_ref_t* out, bool* was_parens_out);
nsh_status_t
nomos_nsh_apply_callable(nomos_nsh_t* sh, nsh_ref_t fn_val, const nsh_ref_t* args, uint32_t argc, nsh_ref_t* out);
nsh_status_t nomos_nsh_eval_ast(nomos_nsh_t* sh, const local_frame_t* env, nsh_ref_t expr, nsh_ref_t* out);

#endif /* NOMOS_NSH_INTERNAL_H */
