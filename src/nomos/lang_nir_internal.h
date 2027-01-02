#ifndef NOMOS_LANG_NIR_INTERNAL_H
#define NOMOS_LANG_NIR_INTERNAL_H

#include <nomos/lang_nir.h>

inline static void ln_zero(void* dst, size_t n) {
    uint8_t* p = (uint8_t*)dst;
    for (size_t i = 0U; i < n; ++i) {
        p[i] = 0U;
    }
}

inline static void ln_copy(void* dst, const void* src, size_t n) {
    uint8_t*       d = (uint8_t*)dst;
    const uint8_t* s = (const uint8_t*)src;
    for (size_t i = 0U; i < n; ++i) {
        d[i] = s[i];
    }
}

inline static size_t ln_strlen(const char* s) {
    size_t n = 0U;
    while (s != NULL && s[n] != '\0') {
        ++n;
    }
    return n;
}

inline static void ln_strlcpy(char* dst, size_t cap, const char* src, size_t len) {
    if (cap == 0U) {
        return;
    }
    size_t n = (src != NULL && len < cap - 1U) ? len : (src != NULL ? cap - 1U : 0U);
    if (n > 0U) {
        ln_copy(dst, src, n);
    }
    dst[n] = '\0';
}

inline static bool ln_memeq(const char* a, size_t alen, const char* b, size_t blen) {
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

inline static bool ln_eq_lit(const char* a, size_t alen, const char* lit) {
    return ln_memeq(a, alen, lit, ln_strlen(lit));
}

inline static void ln_set_diag(nomos_lang_diag_t* d, uint32_t line, uint32_t col, const char* msg) {
    if (d == NULL) {
        return;
    }
    d->line = line;
    d->col  = col;
    ln_strlcpy(d->msg, sizeof(d->msg), msg, ln_strlen(msg));
}

inline static bool ln_is_term_op(uint8_t op) {
    return op == (uint8_t)NIR_OP_BR || op == (uint8_t)NIR_OP_CONDBR || op == (uint8_t)NIR_OP_RET;
}

inline static bool ln_cur_terminated(const nir_module_t* m) {
    if (m->block_count == 0U) {
        return false;
    }
    const nir_block_t* blk = &m->blocks[m->current_block];
    if (blk->inst_count == 0U) {
        return false;
    }
    return ln_is_term_op(m->insts[blk->first_inst + blk->inst_count - 1U].op);
}

typedef struct ln_val {
    uint16_t   id;
    nir_type_t ty;
    uint8_t    elem_stride; /* For NIR_TY_PTR: 1, 4, or 8 */
} ln_val_t;

typedef struct ln_var {
    bool       active;
    bool       is_local;
    char       name[32];
    size_t     name_len;
    nir_type_t ty;
    uint8_t    elem_stride;
    uint16_t   slot_or_ssa;
    uint8_t    scope_depth;
} ln_var_t;

typedef struct ln_env {
    nir_module_t* mod;
    bool          loc_in_use[NIR_MAX_LOCALS];
    ln_var_t      vars[24];
    uint8_t       scope_depth;
} ln_env_t;

inline static bool ln_alloc_local(ln_env_t* env, nir_type_t ty, uint16_t* loc_out) {
    for (uint8_t i = 0U; i < env->mod->local_count; ++i) {
        if (!env->loc_in_use[i] && env->mod->local_types[i] == (uint8_t)ty) {
            env->loc_in_use[i] = true;
            *loc_out           = i;
            return true;
        }
    }
    if (nir_decl_local(env->mod, ty, loc_out) != NIR_OK) {
        return false;
    }
    env->loc_in_use[*loc_out] = true;
    return true;
}

inline static void ln_free_local(ln_env_t* env, uint16_t loc) {
    if (loc < NIR_MAX_LOCALS) {
        env->loc_in_use[loc] = false;
    }
}

inline static void ln_push_scope(ln_env_t* env) { env->scope_depth++; }

inline static void ln_pop_scope(ln_env_t* env) {
    for (size_t i = 0U; i < 24U; ++i) {
        if (env->vars[i].active && env->vars[i].scope_depth == env->scope_depth) {
            if (env->vars[i].is_local) {
                ln_free_local(env, env->vars[i].slot_or_ssa);
            }
            env->vars[i].active = false;
        }
    }
    if (env->scope_depth > 0U) {
        env->scope_depth--;
    }
}

inline static ln_var_t* ln_lookup_var(ln_env_t* env, const char* name, size_t len) {
    ln_var_t* best = NULL;
    for (size_t i = 0U; i < 24U; ++i) {
        if (env->vars[i].active && ln_memeq(env->vars[i].name, env->vars[i].name_len, name, len)) {
            if (best == NULL || env->vars[i].scope_depth >= best->scope_depth) {
                best = &env->vars[i];
            }
        }
    }
    return best;
}

inline static ln_var_t* ln_bind_var(
    ln_env_t* env, const char* name, size_t len, nir_type_t ty, uint8_t stride, bool is_local, uint16_t slot_or_ssa) {
    for (size_t i = 0U; i < 24U; ++i) {
        if (!env->vars[i].active) {
            ln_zero(&env->vars[i], sizeof(env->vars[i]));
            env->vars[i].active      = true;
            env->vars[i].is_local    = is_local;
            env->vars[i].ty          = ty;
            env->vars[i].elem_stride = stride > 0U ? stride : 8U;
            env->vars[i].slot_or_ssa = slot_or_ssa;
            env->vars[i].scope_depth = env->scope_depth;
            ln_strlcpy(env->vars[i].name, sizeof(env->vars[i].name), name, len);
            env->vars[i].name_len = ln_strlen(env->vars[i].name);
            return &env->vars[i];
        }
    }
    return NULL;
}

inline static uint16_t ln_emit_not_bool(nir_module_t* m, uint16_t bool_v) {
    uint16_t z   = 0U;
    uint16_t out = 0U;
    nir_emit_const_i64(m, 0, &z);
    nir_emit_binop(m, NIR_OP_CMP_EQ, bool_v, z, &out);
    return out;
}

/* ============================================================================

 * PART 1: Freestanding C23 Subset -> `.nir` Compiler (`nomos_c2nir_compile`)
 * ============================================================================ */

typedef enum c_tok_kind {
    CT_EOF = 0,
    CT_IDENT,
    CT_NUM,
    CT_LPAREN,
    CT_RPAREN,
    CT_LBRACE,
    CT_RBRACE,
    CT_LBRACK,
    CT_RBRACK,
    CT_SEMI,
    CT_COMMA,
    CT_QMARK,
    CT_COLON,
    CT_TILDE,
    CT_BANG,
    CT_PLUS,
    CT_MINUS,
    CT_STAR,
    CT_SLASH,
    CT_AMP,
    CT_PIPE,
    CT_CARET,
    CT_ASSIGN,
    CT_PLUSEQ,
    CT_MINUSEQ,
    CT_PLUSPLUS,
    CT_MINUSMINUS,
    CT_EQ,
    CT_NE,
    CT_LT,
    CT_GT,
    CT_LE,
    CT_GE,
    CT_SHL,
    CT_SHR,
    CT_ANDAND,
    CT_OROR,
} c_tok_kind_t;

typedef struct c_tok {
    c_tok_kind_t kind;
    const char*  ptr;
    size_t       len;
    int64_t      num;
    uint32_t     line;
    uint32_t     col;
} c_tok_t;

typedef struct c_parser {
    const char*         src;
    size_t              len;
    size_t              pos;
    uint32_t            line;
    uint32_t            col;
    c_tok_t             cur;
    ln_env_t            env;
    nir_type_t          ret_type;
    nomos_lang_status_t err;
    nomos_lang_diag_t*  diag;
} c_parser_t;

inline static bool c_is_alpha(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; }
inline static bool c_is_digit(char c) { return c >= '0' && c <= '9'; }
inline static bool c_is_alnum(char c) { return c_is_alpha(c) || c_is_digit(c); }
inline static char c_peek_ch(const c_parser_t* p, size_t ahead) {
    return (p->pos + ahead < p->len) ? p->src[p->pos + ahead] : '\0';
}

void     nomos_c2nir_next_tok(c_parser_t* p);
bool     nomos_c2nir_parse_type(c_parser_t* p, nir_type_t* ty_out, uint8_t* stride_out);
uint16_t nomos_c2nir_scale_index(c_parser_t* p, uint16_t idx_val, uint8_t stride);
ln_val_t nomos_c2nir_parse_unary(c_parser_t* p);
ln_val_t nomos_c2nir_parse_expr(c_parser_t* p);

inline static void c_fail(c_parser_t* p, nomos_lang_status_t st, const char* msg) {
    if (p->err == NOMOS_LANG_OK) {
        p->err = st;
        ln_set_diag(p->diag, p->cur.line, p->cur.col, msg);
    }
}

inline static bool c_expect(c_parser_t* p, c_tok_kind_t k, const char* msg) {
    if (p->cur.kind != k) {
        c_fail(p, NOMOS_LANG_ERR_SYNTAX, msg);
        return false;
    }
    nomos_c2nir_next_tok(p);
    return true;
}

inline static bool c_is_kw(const c_tok_t* t, const char* kw) {
    return t->kind == CT_IDENT && ln_eq_lit(t->ptr, t->len, kw);
}

inline static bool c_starts_type(const c_tok_t* t) {
    return c_is_kw(t, "long") || c_is_kw(t, "int64_t") || c_is_kw(t, "uint64_t") || c_is_kw(t, "int") ||
           c_is_kw(t, "uint32_t") || c_is_kw(t, "int32_t") || c_is_kw(t, "size_t") || c_is_kw(t, "uintptr_t") ||
           c_is_kw(t, "uint8_t") || c_is_kw(t, "char") || c_is_kw(t, "void") || c_is_kw(t, "bool") ||
           c_is_kw(t, "cap_t") || c_is_kw(t, "nomos_cap_t") || c_is_kw(t, "const") || c_is_kw(t, "unsigned") ||
           c_is_kw(t, "signed");
}

#endif /* NOMOS_LANG_NIR_INTERNAL_H */
