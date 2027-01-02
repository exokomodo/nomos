#include <nomos/lang_nir.h>

static void ln_zero(void* dst, size_t n) {
    uint8_t* p = (uint8_t*)dst;
    for (size_t i = 0U; i < n; ++i) {
        p[i] = 0U;
    }
}

static void ln_copy(void* dst, const void* src, size_t n) {
    uint8_t*       d = (uint8_t*)dst;
    const uint8_t* s = (const uint8_t*)src;
    for (size_t i = 0U; i < n; ++i) {
        d[i] = s[i];
    }
}

static size_t ln_strlen(const char* s) {
    size_t n = 0U;
    while (s != NULL && s[n] != '\0') {
        ++n;
    }
    return n;
}

static void ln_strlcpy(char* dst, size_t cap, const char* src, size_t len) {
    if (cap == 0U) {
        return;
    }
    size_t n = (src != NULL && len < cap - 1U) ? len : (src != NULL ? cap - 1U : 0U);
    if (n > 0U) {
        ln_copy(dst, src, n);
    }
    dst[n] = '\0';
}

static bool ln_memeq(const char* a, size_t alen, const char* b, size_t blen) {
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

static bool ln_eq_lit(const char* a, size_t alen, const char* lit) { return ln_memeq(a, alen, lit, ln_strlen(lit)); }

static void ln_set_diag(nomos_lang_diag_t* d, uint32_t line, uint32_t col, const char* msg) {
    if (d == NULL) {
        return;
    }
    d->line = line;
    d->col  = col;
    ln_strlcpy(d->msg, sizeof(d->msg), msg, ln_strlen(msg));
}

static bool ln_is_term_op(uint8_t op) {
    return op == (uint8_t)NIR_OP_BR || op == (uint8_t)NIR_OP_CONDBR || op == (uint8_t)NIR_OP_RET;
}

static bool ln_cur_terminated(const nir_module_t* m) {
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

static bool ln_alloc_local(ln_env_t* env, nir_type_t ty, uint16_t* loc_out) {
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

static void ln_free_local(ln_env_t* env, uint16_t loc) {
    if (loc < NIR_MAX_LOCALS) {
        env->loc_in_use[loc] = false;
    }
}

static void ln_push_scope(ln_env_t* env) { env->scope_depth++; }

static void ln_pop_scope(ln_env_t* env) {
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

static ln_var_t* ln_lookup_var(ln_env_t* env, const char* name, size_t len) {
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

static ln_var_t* ln_bind_var(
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

static uint16_t ln_emit_not_bool(nir_module_t* m, uint16_t bool_v) {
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

static bool c_is_alpha(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; }
static bool c_is_digit(char c) { return c >= '0' && c <= '9'; }
static bool c_is_alnum(char c) { return c_is_alpha(c) || c_is_digit(c); }

static char c_peek_ch(const c_parser_t* p, size_t ahead) {
    return (p->pos + ahead < p->len) ? p->src[p->pos + ahead] : '\0';
}

static char c_adv_ch(c_parser_t* p) {
    char c = c_peek_ch(p, 0U);
    if (c != '\0') {
        p->pos++;
        if (c == '\n') {
            p->line++;
            p->col = 1U;
        } else {
            p->col++;
        }
    }
    return c;
}

static void c_next_tok(c_parser_t* p) {
    while (p->pos < p->len) {
        char c  = c_peek_ch(p, 0U);
        char c2 = c_peek_ch(p, 1U);
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            (void)c_adv_ch(p);
        } else if (c == '/' && c2 == '/') {
            while (p->pos < p->len && c_peek_ch(p, 0U) != '\n') {
                (void)c_adv_ch(p);
            }
        } else if (c == '/' && c2 == '*') {
            (void)c_adv_ch(p);
            (void)c_adv_ch(p);
            while (p->pos < p->len && !(c_peek_ch(p, 0U) == '*' && c_peek_ch(p, 1U) == '/')) {
                (void)c_adv_ch(p);
            }
            (void)c_adv_ch(p);
            (void)c_adv_ch(p);
        } else {
            break;
        }
    }

    c_tok_t t;
    ln_zero(&t, sizeof(t));
    t.line = p->line;
    t.col  = p->col;
    t.ptr  = p->src + p->pos;

    if (p->pos >= p->len) {
        t.kind = CT_EOF;
        p->cur = t;
        return;
    }

    char c  = c_peek_ch(p, 0U);
    char c2 = c_peek_ch(p, 1U);

    if (c_is_alpha(c)) {
        size_t start = p->pos;
        while (c_is_alnum(c_peek_ch(p, 0U))) {
            (void)c_adv_ch(p);
        }
        t.kind = CT_IDENT;
        t.len  = p->pos - start;
        p->cur = t;
        return;
    }

    if (c_is_digit(c)) {
        int64_t val = 0;
        if (c == '0' && (c2 == 'x' || c2 == 'X')) {
            (void)c_adv_ch(p);
            (void)c_adv_ch(p);
            while (true) {
                char h = c_peek_ch(p, 0U);
                int  d = -1;
                if (h >= '0' && h <= '9') {
                    d = h - '0';
                } else if (h >= 'a' && h <= 'f') {
                    d = 10 + (h - 'a');
                } else if (h >= 'A' && h <= 'F') {
                    d = 10 + (h - 'A');
                } else {
                    break;
                }
                val = (val << 4) | d;
                (void)c_adv_ch(p);
            }
        } else {
            while (c_is_digit(c_peek_ch(p, 0U))) {
                val = val * 10 + (c_adv_ch(p) - '0');
            }
        }
        while (c_peek_ch(p, 0U) == 'u' || c_peek_ch(p, 0U) == 'U' || c_peek_ch(p, 0U) == 'l' ||
               c_peek_ch(p, 0U) == 'L') {
            (void)c_adv_ch(p);
        }
        t.kind = CT_NUM;
        t.num  = val;
        t.len  = (size_t)((p->src + p->pos) - t.ptr);
        p->cur = t;
        return;
    }

    (void)c_adv_ch(p);
    t.len = 1U;
    if (c == '+' && c2 == '+') {
        (void)c_adv_ch(p);
        t.kind = CT_PLUSPLUS;
        t.len  = 2U;
    } else if (c == '-' && c2 == '-') {
        (void)c_adv_ch(p);
        t.kind = CT_MINUSMINUS;
        t.len  = 2U;
    } else if (c == '+' && c2 == '=') {
        (void)c_adv_ch(p);
        t.kind = CT_PLUSEQ;
        t.len  = 2U;
    } else if (c == '-' && c2 == '=') {
        (void)c_adv_ch(p);
        t.kind = CT_MINUSEQ;
        t.len  = 2U;
    } else if (c == '=' && c2 == '=') {
        (void)c_adv_ch(p);
        t.kind = CT_EQ;
        t.len  = 2U;
    } else if (c == '!' && c2 == '=') {
        (void)c_adv_ch(p);
        t.kind = CT_NE;
        t.len  = 2U;
    } else if (c == '<' && c2 == '=') {
        (void)c_adv_ch(p);
        t.kind = CT_LE;
        t.len  = 2U;
    } else if (c == '>' && c2 == '=') {
        (void)c_adv_ch(p);
        t.kind = CT_GE;
        t.len  = 2U;
    } else if (c == '<' && c2 == '<') {
        (void)c_adv_ch(p);
        t.kind = CT_SHL;
        t.len  = 2U;
    } else if (c == '>' && c2 == '>') {
        (void)c_adv_ch(p);
        t.kind = CT_SHR;
        t.len  = 2U;
    } else if (c == '&' && c2 == '&') {
        (void)c_adv_ch(p);
        t.kind = CT_ANDAND;
        t.len  = 2U;
    } else if (c == '|' && c2 == '|') {
        (void)c_adv_ch(p);
        t.kind = CT_OROR;
        t.len  = 2U;
    } else {
        switch (c) {
        case '(':
            t.kind = CT_LPAREN;
            break;
        case ')':
            t.kind = CT_RPAREN;
            break;
        case '{':
            t.kind = CT_LBRACE;
            break;
        case '}':
            t.kind = CT_RBRACE;
            break;
        case '[':
            t.kind = CT_LBRACK;
            break;
        case ']':
            t.kind = CT_RBRACK;
            break;
        case ';':
            t.kind = CT_SEMI;
            break;
        case ',':
            t.kind = CT_COMMA;
            break;
        case '?':
            t.kind = CT_QMARK;
            break;
        case ':':
            t.kind = CT_COLON;
            break;
        case '~':
            t.kind = CT_TILDE;
            break;
        case '!':
            t.kind = CT_BANG;
            break;
        case '+':
            t.kind = CT_PLUS;
            break;
        case '-':
            t.kind = CT_MINUS;
            break;
        case '*':
            t.kind = CT_STAR;
            break;
        case '/':
            t.kind = CT_SLASH;
            break;
        case '&':
            t.kind = CT_AMP;
            break;
        case '|':
            t.kind = CT_PIPE;
            break;
        case '^':
            t.kind = CT_CARET;
            break;
        case '=':
            t.kind = CT_ASSIGN;
            break;
        case '<':
            t.kind = CT_LT;
            break;
        case '>':
            t.kind = CT_GT;
            break;
        default:
            p->err = NOMOS_LANG_ERR_SYNTAX;
            ln_set_diag(p->diag, t.line, t.col, "unexpected character in C23 source");
            break;
        }
    }
    p->cur = t;
}

static void c_fail(c_parser_t* p, nomos_lang_status_t st, const char* msg) {
    if (p->err == NOMOS_LANG_OK) {
        p->err = st;
        ln_set_diag(p->diag, p->cur.line, p->cur.col, msg);
    }
}

static bool c_expect(c_parser_t* p, c_tok_kind_t k, const char* msg) {
    if (p->cur.kind != k) {
        c_fail(p, NOMOS_LANG_ERR_SYNTAX, msg);
        return false;
    }
    c_next_tok(p);
    return true;
}

static bool c_is_kw(const c_tok_t* t, const char* kw) { return t->kind == CT_IDENT && ln_eq_lit(t->ptr, t->len, kw); }

static bool c_starts_type(const c_tok_t* t) {
    return c_is_kw(t, "long") || c_is_kw(t, "int64_t") || c_is_kw(t, "uint64_t") || c_is_kw(t, "int") ||
           c_is_kw(t, "uint32_t") || c_is_kw(t, "int32_t") || c_is_kw(t, "size_t") || c_is_kw(t, "uintptr_t") ||
           c_is_kw(t, "uint8_t") || c_is_kw(t, "char") || c_is_kw(t, "void") || c_is_kw(t, "bool") ||
           c_is_kw(t, "cap_t") || c_is_kw(t, "nomos_cap_t") || c_is_kw(t, "const") || c_is_kw(t, "unsigned") ||
           c_is_kw(t, "signed");
}

static bool c_parse_type(c_parser_t* p, nir_type_t* ty_out, uint8_t* stride_out) {
    while (c_is_kw(&p->cur, "const") || c_is_kw(&p->cur, "unsigned") || c_is_kw(&p->cur, "signed")) {
        c_next_tok(p);
    }
    if (p->cur.kind != CT_IDENT) {
        c_fail(p, NOMOS_LANG_ERR_SYNTAX, "expected C23 type specifier");
        return false;
    }
    nir_type_t base_ty = NIR_TY_I64;
    uint8_t    stride  = 8U;
    if (c_is_kw(&p->cur, "void")) {
        base_ty = NIR_TY_VOID;
        stride  = 1U;
    } else if (c_is_kw(&p->cur, "cap_t") || c_is_kw(&p->cur, "nomos_cap_t")) {
        base_ty = NIR_TY_CAP;
        stride  = 8U;
    } else if (c_is_kw(&p->cur, "int") || c_is_kw(&p->cur, "uint32_t") || c_is_kw(&p->cur, "int32_t")) {
        base_ty = NIR_TY_I64;
        stride  = 4U;
    } else if (c_is_kw(&p->cur, "char") || c_is_kw(&p->cur, "uint8_t") || c_is_kw(&p->cur, "bool")) {
        base_ty = NIR_TY_I64;
        stride  = 1U;
    } else if (c_is_kw(&p->cur, "long") || c_is_kw(&p->cur, "int64_t") || c_is_kw(&p->cur, "uint64_t") ||
               c_is_kw(&p->cur, "size_t") || c_is_kw(&p->cur, "uintptr_t")) {
        base_ty = NIR_TY_I64;
        stride  = 8U;
    } else {
        c_fail(p, NOMOS_LANG_ERR_TYPE, "unknown C23 type name");
        return false;
    }
    c_next_tok(p);
    if (c_is_kw(&p->cur, "long") || c_is_kw(&p->cur, "int")) {
        c_next_tok(p); /* `long long` or `unsigned int` */
    }
    while (c_is_kw(&p->cur, "const")) {
        c_next_tok(p);
    }
    if (p->cur.kind == CT_STAR) {
        c_next_tok(p);
        while (p->cur.kind == CT_STAR || c_is_kw(&p->cur, "const")) {
            if (p->cur.kind == CT_STAR) {
                stride = 8U;
            }
            c_next_tok(p);
        }
        base_ty = NIR_TY_PTR;
    }
    *ty_out     = base_ty;
    *stride_out = stride;
    return true;
}

static ln_val_t c_parse_expr(c_parser_t* p);

static uint16_t c_scale_index(c_parser_t* p, uint16_t idx_val, uint8_t stride) {
    if (stride <= 1U) {
        return idx_val;
    }
    uint16_t st_v  = 0U;
    uint16_t off_v = 0U;
    nir_emit_const_i64(p->env.mod, (int64_t)stride, &st_v);
    nir_emit_binop(p->env.mod, NIR_OP_MUL, idx_val, st_v, &off_v);
    return off_v;
}

static ln_val_t c_parse_primary(c_parser_t* p) {
    ln_val_t res = {0U, NIR_TY_I64, 8U};
    if (p->err != NOMOS_LANG_OK) {
        return res;
    }

    if (p->cur.kind == CT_NUM) {
        int64_t v = p->cur.num;
        c_next_tok(p);
        nir_emit_const_i64(p->env.mod, v, &res.id);
        return res;
    }

    if (p->cur.kind == CT_LPAREN) {
        c_next_tok(p);
        /* Check for C pointer/integer type cast `(long*)expr` or `(long)expr` */
        if (c_starts_type(&p->cur)) {
            nir_type_t cast_ty     = NIR_TY_I64;
            uint8_t    cast_stride = 8U;
            if (!c_parse_type(p, &cast_ty, &cast_stride)) {
                return res;
            }
            if (!c_expect(p, CT_RPAREN, "expected ')' after type cast")) {
                return res;
            }
            ln_val_t inner = c_parse_primary(p);
            if (cast_ty == NIR_TY_CAP && inner.ty != NIR_TY_CAP) {
                c_fail(p, NOMOS_LANG_ERR_VERIFY, "NIR forbids forging capability from integer/pointer");
                return res;
            }
            if (cast_ty == NIR_TY_PTR && inner.ty == NIR_TY_PTR) {
                inner.elem_stride = cast_stride;
                return inner;
            }
            return inner;
        }
        res = c_parse_expr(p);
        (void)c_expect(p, CT_RPAREN, "expected ')'");
        return res;
    }

    if (p->cur.kind == CT_IDENT) {
        const char* id_ptr = p->cur.ptr;
        size_t      id_len = p->cur.len;
        c_next_tok(p);

        if (ln_eq_lit(id_ptr, id_len, "true")) {
            nir_emit_const_i64(p->env.mod, 1, &res.id);
            return res;
        }
        if (ln_eq_lit(id_ptr, id_len, "false")) {
            nir_emit_const_i64(p->env.mod, 0, &res.id);
            return res;
        }

        /* Built-in Nomos NIR intrinsics */
        if (p->cur.kind == CT_LPAREN) {
            c_next_tok(p);
            ln_val_t args[3];
            uint32_t argc = 0U;
            if (p->cur.kind != CT_RPAREN) {
                while (true) {
                    if (argc >= 3U) {
                        c_fail(p, NOMOS_LANG_ERR_LIMIT, "intrinsic takes at most 3 args");
                        return res;
                    }
                    args[argc++] = c_parse_expr(p);
                    if (p->cur.kind == CT_COMMA) {
                        c_next_tok(p);
                    } else {
                        break;
                    }
                }
            }
            if (!c_expect(p, CT_RPAREN, "expected ')' after intrinsic call")) {
                return res;
            }

            if (ln_eq_lit(id_ptr, id_len, "dron_rel_ptr") && argc == 1U && args[0].ty == NIR_TY_PTR) {
                nir_emit_dron_rel_ptr(p->env.mod, args[0].id, &res.id);
                res.ty          = NIR_TY_PTR;
                res.elem_stride = 1U;
                return res;
            }
            if (ln_eq_lit(id_ptr, id_len, "ptr_add") && argc == 2U && args[0].ty == NIR_TY_PTR &&
                args[1].ty == NIR_TY_I64) {
                nir_emit_ptr_offset(p->env.mod, args[0].id, args[1].id, &res.id);
                res.ty          = NIR_TY_PTR;
                res.elem_stride = args[0].elem_stride;
                return res;
            }
            if ((ln_eq_lit(id_ptr, id_len, "load_i64") || ln_eq_lit(id_ptr, id_len, "load_u32")) && argc == 2U &&
                args[0].ty == NIR_TY_PTR && args[1].ty == NIR_TY_I64) {
                uint16_t p_off = 0U;
                nir_emit_ptr_offset(p->env.mod, args[0].id, args[1].id, &p_off);
                nir_op_t lop = ln_eq_lit(id_ptr, id_len, "load_i64") ? NIR_OP_LOAD_I64 : NIR_OP_LOAD_U32;
                nir_emit_load(p->env.mod, lop, p_off, 0, &res.id);
                return res;
            }
            if ((ln_eq_lit(id_ptr, id_len, "store_i64") || ln_eq_lit(id_ptr, id_len, "store_u32")) && argc == 3U &&
                args[0].ty == NIR_TY_PTR && args[1].ty == NIR_TY_I64 && args[2].ty == NIR_TY_I64) {
                uint16_t p_off = 0U;
                nir_emit_ptr_offset(p->env.mod, args[0].id, args[1].id, &p_off);
                nir_op_t sop = ln_eq_lit(id_ptr, id_len, "store_i64") ? NIR_OP_STORE_I64 : NIR_OP_STORE_U32;
                nir_emit_store(p->env.mod, sop, p_off, args[2].id, 0);
                res.ty = NIR_TY_VOID;
                return res;
            }
            if (ln_eq_lit(id_ptr, id_len, "cap_rights") && argc == 1U && args[0].ty == NIR_TY_CAP) {
                nir_emit_cap_rights(p->env.mod, args[0].id, &res.id);
                return res;
            }
            if (ln_eq_lit(id_ptr, id_len, "mmio_load32") && argc == 2U && args[0].ty == NIR_TY_CAP &&
                args[1].ty == NIR_TY_I64) {
                nir_emit_hw_mmio_load32(p->env.mod, args[0].id, args[1].id, &res.id);
                return res;
            }
            if (ln_eq_lit(id_ptr, id_len, "mmio_store32") && argc == 3U && args[0].ty == NIR_TY_CAP &&
                args[1].ty == NIR_TY_I64 && args[2].ty == NIR_TY_I64) {
                nir_emit_hw_mmio_store32(p->env.mod, args[0].id, args[1].id, args[2].id);
                res.ty = NIR_TY_VOID;
                return res;
            }
            c_fail(p, NOMOS_LANG_ERR_TYPE, "unknown or mistyped NIR intrinsic call");
            return res;
        }

        ln_var_t* v = ln_lookup_var(&p->env, id_ptr, id_len);
        if (v == NULL) {
            c_fail(p, NOMOS_LANG_ERR_UNBOUND, "undeclared identifier");
            return res;
        }
        res.ty          = v->ty;
        res.elem_stride = v->elem_stride;
        if (v->is_local) {
            nir_emit_local_get(p->env.mod, v->ty, v->slot_or_ssa, &res.id);
        } else {
            res.id = v->slot_or_ssa;
        }

        /* Postfix indexing `ptr[idx]` or `v++` / `v--` */
        while (p->cur.kind == CT_LBRACK) {
            if (res.ty != NIR_TY_PTR) {
                c_fail(p, NOMOS_LANG_ERR_TYPE, "subscripted value is not a pointer");
                return res;
            }
            c_next_tok(p);
            ln_val_t idx = c_parse_expr(p);
            if (!c_expect(p, CT_RBRACK, "expected ']'")) {
                return res;
            }
            uint16_t byte_off = c_scale_index(p, idx.id, res.elem_stride);
            uint16_t elem_ptr = 0U;
            nir_emit_ptr_offset(p->env.mod, res.id, byte_off, &elem_ptr);
            nir_op_t lop = (res.elem_stride == 4U) ? NIR_OP_LOAD_U32 : NIR_OP_LOAD_I64;
            nir_emit_load(p->env.mod, lop, elem_ptr, 0, &res.id);
            res.ty = NIR_TY_I64;
        }
        if ((p->cur.kind == CT_PLUSPLUS || p->cur.kind == CT_MINUSMINUS) && v->is_local && v->ty == NIR_TY_I64) {
            nir_op_t op = (p->cur.kind == CT_PLUSPLUS) ? NIR_OP_ADD : NIR_OP_SUB;
            c_next_tok(p);
            uint16_t one = 0U;
            uint16_t upd = 0U;
            nir_emit_const_i64(p->env.mod, 1, &one);
            nir_emit_binop(p->env.mod, op, res.id, one, &upd);
            nir_emit_local_set(p->env.mod, v->slot_or_ssa, upd);
        }
        return res;
    }

    c_fail(p, NOMOS_LANG_ERR_SYNTAX, "expected primary expression");
    return res;
}

static ln_val_t c_parse_unary(c_parser_t* p) {
    if (p->cur.kind == CT_MINUS) {
        c_next_tok(p);
        ln_val_t rhs  = c_parse_unary(p);
        uint16_t zero = 0U;
        ln_val_t out  = {0U, NIR_TY_I64, 8U};
        nir_emit_const_i64(p->env.mod, 0, &zero);
        nir_emit_binop(p->env.mod, NIR_OP_SUB, zero, rhs.id, &out.id);
        return out;
    }
    if (p->cur.kind == CT_TILDE) {
        c_next_tok(p);
        ln_val_t rhs   = c_parse_unary(p);
        uint16_t all_f = 0U;
        ln_val_t out   = {0U, NIR_TY_I64, 8U};
        nir_emit_const_i64(p->env.mod, -1, &all_f);
        nir_emit_binop(p->env.mod, NIR_OP_XOR, rhs.id, all_f, &out.id);
        return out;
    }
    if (p->cur.kind == CT_BANG) {
        c_next_tok(p);
        ln_val_t rhs = c_parse_unary(p);
        ln_val_t out = {ln_emit_not_bool(p->env.mod, rhs.id), NIR_TY_I64, 8U};
        return out;
    }
    if (p->cur.kind == CT_STAR) {
        c_next_tok(p);
        ln_val_t ptr = c_parse_unary(p);
        ln_val_t out = {0U, NIR_TY_I64, 8U};
        if (ptr.ty != NIR_TY_PTR) {
            c_fail(p, NOMOS_LANG_ERR_TYPE, "cannot dereference non-pointer");
            return out;
        }
        nir_op_t lop = (ptr.elem_stride == 4U) ? NIR_OP_LOAD_U32 : NIR_OP_LOAD_I64;
        nir_emit_load(p->env.mod, lop, ptr.id, 0, &out.id);
        return out;
    }
    if (p->cur.kind == CT_PLUSPLUS || p->cur.kind == CT_MINUSMINUS) {
        nir_op_t op = (p->cur.kind == CT_PLUSPLUS) ? NIR_OP_ADD : NIR_OP_SUB;
        c_next_tok(p);
        if (p->cur.kind != CT_IDENT) {
            c_fail(p, NOMOS_LANG_ERR_SYNTAX, "expected variable after ++/--");
            return (ln_val_t){0U, NIR_TY_I64, 8U};
        }
        ln_var_t* v = ln_lookup_var(&p->env, p->cur.ptr, p->cur.len);
        c_next_tok(p);
        if (v == NULL || !v->is_local || v->ty != NIR_TY_I64) {
            c_fail(p, NOMOS_LANG_ERR_TYPE, "invalid prefix ++/-- target");
            return (ln_val_t){0U, NIR_TY_I64, 8U};
        }
        uint16_t cur = 0U;
        uint16_t one = 0U;
        uint16_t upd = 0U;
        nir_emit_local_get(p->env.mod, NIR_TY_I64, v->slot_or_ssa, &cur);
        nir_emit_const_i64(p->env.mod, 1, &one);
        nir_emit_binop(p->env.mod, op, cur, one, &upd);
        nir_emit_local_set(p->env.mod, v->slot_or_ssa, upd);
        return (ln_val_t){upd, NIR_TY_I64, 8U};
    }
    return c_parse_primary(p);
}

static int c_bin_prec(c_tok_kind_t k) {
    switch (k) {
    case CT_STAR:
    case CT_SLASH:
        return 10;
    case CT_PLUS:
    case CT_MINUS:
        return 9;
    case CT_SHL:
    case CT_SHR:
        return 8;
    case CT_LT:
    case CT_GT:
    case CT_LE:
    case CT_GE:
        return 7;
    case CT_EQ:
    case CT_NE:
        return 6;
    case CT_AMP:
        return 5;
    case CT_CARET:
        return 4;
    case CT_PIPE:
        return 3;
    case CT_ANDAND:
        return 2;
    case CT_OROR:
        return 1;
    default:
        return 0;
    }
}

static ln_val_t c_parse_bin_rhs(c_parser_t* p, int min_prec) {
    ln_val_t lhs = c_parse_unary(p);
    while (p->err == NOMOS_LANG_OK) {
        c_tok_kind_t op   = p->cur.kind;
        int          prec = c_bin_prec(op);
        if (prec < min_prec) {
            break;
        }
        c_next_tok(p);
        ln_val_t rhs = c_parse_bin_rhs(p, prec + 1);
        if (p->err != NOMOS_LANG_OK) {
            return lhs;
        }

        if (op == CT_PLUS && lhs.ty == NIR_TY_PTR && rhs.ty == NIR_TY_I64) {
            uint16_t off = c_scale_index(p, rhs.id, lhs.elem_stride);
            uint16_t out = 0U;
            nir_emit_ptr_offset(p->env.mod, lhs.id, off, &out);
            lhs.id = out;
            continue;
        }
        if (lhs.ty != NIR_TY_I64 || rhs.ty != NIR_TY_I64) {
            c_fail(p, NOMOS_LANG_ERR_TYPE, "binary operator requires integer operands");
            return lhs;
        }

        uint16_t out = 0U;
        switch (op) {
        case CT_STAR:
            nir_emit_binop(p->env.mod, NIR_OP_MUL, lhs.id, rhs.id, &out);
            break;
        case CT_SLASH:
            nir_emit_binop(p->env.mod, NIR_OP_UDIV, lhs.id, rhs.id, &out);
            break;
        case CT_PLUS:
            nir_emit_binop(p->env.mod, NIR_OP_ADD, lhs.id, rhs.id, &out);
            break;
        case CT_MINUS:
            nir_emit_binop(p->env.mod, NIR_OP_SUB, lhs.id, rhs.id, &out);
            break;
        case CT_SHL:
            nir_emit_binop(p->env.mod, NIR_OP_SHL, lhs.id, rhs.id, &out);
            break;
        case CT_SHR:
            nir_emit_binop(p->env.mod, NIR_OP_LSR, lhs.id, rhs.id, &out);
            break;
        case CT_LT:
            nir_emit_binop(p->env.mod, NIR_OP_CMP_LT, lhs.id, rhs.id, &out);
            break;
        case CT_GT:
            nir_emit_binop(p->env.mod, NIR_OP_CMP_GT, lhs.id, rhs.id, &out);
            break;
        case CT_LE:
            nir_emit_binop(p->env.mod, NIR_OP_CMP_GT, lhs.id, rhs.id, &out);
            out = ln_emit_not_bool(p->env.mod, out);
            break;
        case CT_GE:
            nir_emit_binop(p->env.mod, NIR_OP_CMP_LT, lhs.id, rhs.id, &out);
            out = ln_emit_not_bool(p->env.mod, out);
            break;
        case CT_EQ:
            nir_emit_binop(p->env.mod, NIR_OP_CMP_EQ, lhs.id, rhs.id, &out);
            break;
        case CT_NE:
            nir_emit_binop(p->env.mod, NIR_OP_CMP_EQ, lhs.id, rhs.id, &out);
            out = ln_emit_not_bool(p->env.mod, out);
            break;
        case CT_AMP:
            nir_emit_binop(p->env.mod, NIR_OP_AND, lhs.id, rhs.id, &out);
            break;
        case CT_CARET:
            nir_emit_binop(p->env.mod, NIR_OP_XOR, lhs.id, rhs.id, &out);
            break;
        case CT_PIPE:
            nir_emit_binop(p->env.mod, NIR_OP_OR, lhs.id, rhs.id, &out);
            break;
        case CT_ANDAND: {
            uint16_t z  = 0U;
            uint16_t b1 = 0U;
            uint16_t b2 = 0U;
            nir_emit_const_i64(p->env.mod, 0, &z);
            nir_emit_binop(p->env.mod, NIR_OP_CMP_EQ, lhs.id, z, &b1);
            b1 = ln_emit_not_bool(p->env.mod, b1);
            nir_emit_binop(p->env.mod, NIR_OP_CMP_EQ, rhs.id, z, &b2);
            b2 = ln_emit_not_bool(p->env.mod, b2);
            nir_emit_binop(p->env.mod, NIR_OP_AND, b1, b2, &out);
            break;
        }
        case CT_OROR: {
            uint16_t or_v = 0U;
            uint16_t z    = 0U;
            nir_emit_binop(p->env.mod, NIR_OP_OR, lhs.id, rhs.id, &or_v);
            nir_emit_const_i64(p->env.mod, 0, &z);
            nir_emit_binop(p->env.mod, NIR_OP_CMP_EQ, or_v, z, &out);
            out = ln_emit_not_bool(p->env.mod, out);
            break;
        }
        default:
            break;
        }
        lhs.id = out;
    }
    return lhs;
}

static ln_val_t c_parse_expr(c_parser_t* p) {
    ln_val_t cond = c_parse_bin_rhs(p, 1);
    if (p->cur.kind == CT_QMARK) {
        c_next_tok(p);
        ln_val_t vt = c_parse_expr(p);
        if (!c_expect(p, CT_COLON, "expected ':' in ternary expression")) {
            return cond;
        }
        ln_val_t vf = c_parse_expr(p);
        if (vt.ty != vf.ty) {
            c_fail(p, NOMOS_LANG_ERR_TYPE, "ternary branches must have matching types");
            return cond;
        }
        ln_val_t out = {0U, vt.ty, vt.elem_stride};
        nir_emit_select(p->env.mod, vt.ty, cond.id, vt.id, vf.id, &out.id);
        return out;
    }
    return cond;
}

/* Parses an assignment/expression without consuming trailing `;` (for `for` headers & statements) */
static void c_parse_simple_action(c_parser_t* p) {
    if (p->err != NOMOS_LANG_OK || ln_cur_terminated(p->env.mod)) {
        return;
    }
    if (c_starts_type(&p->cur)) {
        nir_type_t vty    = NIR_TY_I64;
        uint8_t    stride = 8U;
        if (!c_parse_type(p, &vty, &stride) || vty == NIR_TY_VOID) {
            c_fail(p, NOMOS_LANG_ERR_TYPE, "invalid local variable type");
            return;
        }
        if (p->cur.kind != CT_IDENT) {
            c_fail(p, NOMOS_LANG_ERR_SYNTAX, "expected variable name");
            return;
        }
        const char* vname = p->cur.ptr;
        size_t      vlen  = p->cur.len;
        c_next_tok(p);

        uint16_t loc = 0U;
        if (!ln_alloc_local(&p->env, vty, &loc)) {
            c_fail(p, NOMOS_LANG_ERR_LIMIT, "exceeded NIR register local limit (8)");
            return;
        }
        if (ln_bind_var(&p->env, vname, vlen, vty, stride, true, loc) == NULL) {
            c_fail(p, NOMOS_LANG_ERR_LIMIT, "too many variables in scope");
            return;
        }
        if (p->cur.kind == CT_ASSIGN) {
            c_next_tok(p);
            ln_val_t init = c_parse_expr(p);
            if (init.ty != vty) {
                c_fail(p, NOMOS_LANG_ERR_TYPE, "local initializer type mismatch");
                return;
            }
            nir_emit_local_set(p->env.mod, loc, init.id);
        }
        return;
    }

    if (p->cur.kind == CT_STAR) {
        /* `*ptr_expr = val_expr` */
        c_next_tok(p);
        ln_val_t ptr = c_parse_unary(p);
        if (!c_expect(p, CT_ASSIGN, "expected '=' after pointer dereference")) {
            return;
        }
        ln_val_t val = c_parse_expr(p);
        if (ptr.ty != NIR_TY_PTR || val.ty != NIR_TY_I64) {
            c_fail(p, NOMOS_LANG_ERR_TYPE, "invalid pointer store types");
            return;
        }
        nir_op_t sop = (ptr.elem_stride == 4U) ? NIR_OP_STORE_U32 : NIR_OP_STORE_I64;
        nir_emit_store(p->env.mod, sop, ptr.id, val.id, 0);
        return;
    }

    /* Check `ident = ...`, `ident += ...`, `ident -= ...`, or `ident[idx] = ...` */
    if (p->cur.kind == CT_IDENT) {
        c_parser_t  saved = *p;
        const char* nm    = p->cur.ptr;
        size_t      nlen  = p->cur.len;
        c_next_tok(p);

        if (p->cur.kind == CT_ASSIGN || p->cur.kind == CT_PLUSEQ || p->cur.kind == CT_MINUSEQ) {
            c_tok_kind_t aop = p->cur.kind;
            c_next_tok(p);
            ln_var_t* v = ln_lookup_var(&p->env, nm, nlen);
            if (v == NULL || !v->is_local) {
                c_fail(p, NOMOS_LANG_ERR_TYPE, "assignment target must be a mutable variable");
                return;
            }
            ln_val_t rhs = c_parse_expr(p);
            uint16_t src = rhs.id;
            if (aop != CT_ASSIGN) {
                uint16_t cur = 0U;
                nir_emit_local_get(p->env.mod, v->ty, v->slot_or_ssa, &cur);
                if (v->ty == NIR_TY_PTR && rhs.ty == NIR_TY_I64 && aop == CT_PLUSEQ) {
                    uint16_t off = c_scale_index(p, rhs.id, v->elem_stride);
                    nir_emit_ptr_offset(p->env.mod, cur, off, &src);
                } else if (v->ty == NIR_TY_I64 && rhs.ty == NIR_TY_I64) {
                    nir_emit_binop(p->env.mod, aop == CT_PLUSEQ ? NIR_OP_ADD : NIR_OP_SUB, cur, rhs.id, &src);
                } else {
                    c_fail(p, NOMOS_LANG_ERR_TYPE, "invalid compound assignment types");
                    return;
                }
            } else if (rhs.ty != v->ty) {
                c_fail(p, NOMOS_LANG_ERR_TYPE, "assignment type mismatch");
                return;
            }
            nir_emit_local_set(p->env.mod, v->slot_or_ssa, src);
            return;
        }

        if (p->cur.kind == CT_LBRACK) {
            ln_var_t* v = ln_lookup_var(&p->env, nm, nlen);
            if (v != NULL && v->ty == NIR_TY_PTR) {
                c_next_tok(p);
                ln_val_t idx = c_parse_expr(p);
                if (p->cur.kind == CT_RBRACK) {
                    c_next_tok(p);
                    if (p->cur.kind == CT_ASSIGN) {
                        c_next_tok(p);
                        ln_val_t val = c_parse_expr(p);
                        if (val.ty != NIR_TY_I64) {
                            c_fail(p, NOMOS_LANG_ERR_TYPE, "array store value must be integer");
                            return;
                        }
                        uint16_t base_id = v->slot_or_ssa;
                        if (v->is_local) {
                            nir_emit_local_get(p->env.mod, NIR_TY_PTR, v->slot_or_ssa, &base_id);
                        }
                        uint16_t off = c_scale_index(p, idx.id, v->elem_stride);
                        uint16_t ep  = 0U;
                        nir_emit_ptr_offset(p->env.mod, base_id, off, &ep);
                        nir_op_t sop = (v->elem_stride == 4U) ? NIR_OP_STORE_U32 : NIR_OP_STORE_I64;
                        nir_emit_store(p->env.mod, sop, ep, val.id, 0);
                        return;
                    }
                }
            }
        }
        *p = saved;
    }

    (void)c_parse_expr(p);
}

static void c_parse_stmt(c_parser_t* p);

static void c_skip_dead_stmt(c_parser_t* p) {
    int depth = 0;
    while (p->cur.kind != CT_EOF) {
        if (p->cur.kind == CT_LBRACE) {
            depth++;
            c_next_tok(p);
            if (depth == 0) {
                return;
            }
        } else if (p->cur.kind == CT_RBRACE) {
            if (depth <= 0) {
                return;
            }
            depth--;
            c_next_tok(p);
            if (depth == 0) {
                return;
            }
        } else if (p->cur.kind == CT_SEMI && depth == 0) {
            c_next_tok(p);
            return;
        } else {
            c_next_tok(p);
        }
    }
}

static void c_parse_stmt(c_parser_t* p) {
    if (p->err != NOMOS_LANG_OK) {
        return;
    }
    if (ln_cur_terminated(p->env.mod)) {
        c_skip_dead_stmt(p);
        return;
    }

    if (p->cur.kind == CT_SEMI) {
        c_next_tok(p);
        return;
    }

    if (p->cur.kind == CT_LBRACE) {
        c_next_tok(p);
        ln_push_scope(&p->env);
        while (p->err == NOMOS_LANG_OK && p->cur.kind != CT_RBRACE && p->cur.kind != CT_EOF) {
            c_parse_stmt(p);
        }
        ln_pop_scope(&p->env);
        (void)c_expect(p, CT_RBRACE, "expected '}'");
        return;
    }

    if (c_is_kw(&p->cur, "return")) {
        c_next_tok(p);
        if (p->cur.kind == CT_SEMI) {
            c_next_tok(p);
            if (p->ret_type != NIR_TY_VOID) {
                c_fail(p, NOMOS_LANG_ERR_TYPE, "non-void function must return a value");
                return;
            }
            nir_emit_ret_void(p->env.mod);
            return;
        }
        ln_val_t rv = c_parse_expr(p);
        if (!c_expect(p, CT_SEMI, "expected ';' after return")) {
            return;
        }
        if (rv.ty != p->ret_type) {
            c_fail(p, NOMOS_LANG_ERR_TYPE, "return value type mismatch");
            return;
        }
        nir_emit_ret(p->env.mod, rv.id);
        return;
    }

    if (c_is_kw(&p->cur, "if")) {
        c_next_tok(p);
        if (!c_expect(p, CT_LPAREN, "expected '(' after if")) {
            return;
        }
        ln_val_t cond = c_parse_expr(p);
        if (!c_expect(p, CT_RPAREN, "expected ')' after if condition")) {
            return;
        }

        uint32_t cbr_idx = p->env.mod->inst_count;
        nir_emit_condbr(p->env.mod, cond.id, 0U, 0U);

        uint16_t then_blk = 0U;
        if (nir_add_block(p->env.mod, &then_blk) != NIR_OK) {
            c_fail(p, NOMOS_LANG_ERR_LIMIT, "exceeded NIR block limit");
            return;
        }
        p->env.mod->insts[cbr_idx].src1 = then_blk;
        c_parse_stmt(p);
        bool     then_open   = !ln_cur_terminated(p->env.mod);
        uint32_t then_br_idx = 0U;
        if (then_open) {
            then_br_idx = p->env.mod->inst_count;
            nir_emit_br(p->env.mod, 0U);
        }

        if (c_is_kw(&p->cur, "else")) {
            c_next_tok(p);
            uint16_t else_blk = 0U;
            if (nir_add_block(p->env.mod, &else_blk) != NIR_OK) {
                c_fail(p, NOMOS_LANG_ERR_LIMIT, "exceeded NIR block limit");
                return;
            }
            p->env.mod->insts[cbr_idx].src2 = else_blk;
            c_parse_stmt(p);
            bool     else_open   = !ln_cur_terminated(p->env.mod);
            uint32_t else_br_idx = 0U;
            if (else_open) {
                else_br_idx = p->env.mod->inst_count;
                nir_emit_br(p->env.mod, 0U);
            }
            if (then_open || else_open) {
                uint16_t merge_blk = 0U;
                if (nir_add_block(p->env.mod, &merge_blk) != NIR_OK) {
                    c_fail(p, NOMOS_LANG_ERR_LIMIT, "exceeded NIR block limit");
                    return;
                }
                if (then_open) {
                    p->env.mod->insts[then_br_idx].aux = merge_blk;
                }
                if (else_open) {
                    p->env.mod->insts[else_br_idx].aux = merge_blk;
                }
            }
        } else {
            uint16_t merge_blk = 0U;
            if (nir_add_block(p->env.mod, &merge_blk) != NIR_OK) {
                c_fail(p, NOMOS_LANG_ERR_LIMIT, "exceeded NIR block limit");
                return;
            }
            p->env.mod->insts[cbr_idx].src2 = merge_blk;
            if (then_open) {
                p->env.mod->insts[then_br_idx].aux = merge_blk;
            }
        }
        return;
    }

    if (c_is_kw(&p->cur, "while")) {
        c_next_tok(p);
        if (!c_expect(p, CT_LPAREN, "expected '(' after while")) {
            return;
        }
        uint32_t entry_br = p->env.mod->inst_count;
        nir_emit_br(p->env.mod, 0U);

        uint16_t hdr_blk = 0U;
        if (nir_add_block(p->env.mod, &hdr_blk) != NIR_OK) {
            c_fail(p, NOMOS_LANG_ERR_LIMIT, "exceeded NIR block limit");
            return;
        }
        p->env.mod->insts[entry_br].aux = hdr_blk;

        ln_val_t cond = c_parse_expr(p);
        if (!c_expect(p, CT_RPAREN, "expected ')' after while condition")) {
            return;
        }
        uint32_t cbr_idx = p->env.mod->inst_count;
        nir_emit_condbr(p->env.mod, cond.id, 0U, 0U);

        uint16_t body_blk = 0U;
        if (nir_add_block(p->env.mod, &body_blk) != NIR_OK) {
            c_fail(p, NOMOS_LANG_ERR_LIMIT, "exceeded NIR block limit");
            return;
        }
        p->env.mod->insts[cbr_idx].src1 = body_blk;
        c_parse_stmt(p);
        if (!ln_cur_terminated(p->env.mod)) {
            nir_emit_br(p->env.mod, hdr_blk);
        }

        uint16_t exit_blk = 0U;
        if (nir_add_block(p->env.mod, &exit_blk) != NIR_OK) {
            c_fail(p, NOMOS_LANG_ERR_LIMIT, "exceeded NIR block limit");
            return;
        }
        p->env.mod->insts[cbr_idx].src2 = exit_blk;
        return;
    }

    if (c_is_kw(&p->cur, "for")) {
        c_next_tok(p);
        if (!c_expect(p, CT_LPAREN, "expected '(' after for")) {
            return;
        }
        ln_push_scope(&p->env);
        if (p->cur.kind != CT_SEMI) {
            c_parse_simple_action(p);
        }
        if (!c_expect(p, CT_SEMI, "expected ';' after for init")) {
            ln_pop_scope(&p->env);
            return;
        }

        uint32_t entry_br = p->env.mod->inst_count;
        nir_emit_br(p->env.mod, 0U);
        uint16_t hdr_blk = 0U;
        if (nir_add_block(p->env.mod, &hdr_blk) != NIR_OK) {
            c_fail(p, NOMOS_LANG_ERR_LIMIT, "exceeded NIR block limit");
            ln_pop_scope(&p->env);
            return;
        }
        p->env.mod->insts[entry_br].aux = hdr_blk;

        ln_val_t cond = {0U, NIR_TY_I64, 8U};
        if (p->cur.kind == CT_SEMI) {
            nir_emit_const_i64(p->env.mod, 1, &cond.id);
        } else {
            cond = c_parse_expr(p);
        }
        if (!c_expect(p, CT_SEMI, "expected ';' after for condition")) {
            ln_pop_scope(&p->env);
            return;
        }
        uint32_t cbr_idx = p->env.mod->inst_count;
        nir_emit_condbr(p->env.mod, cond.id, 0U, 0U);

        /* Snapshot step tokens so we can emit step AFTER body! */
        c_parser_t step_snap = *p;
        bool       has_step  = (p->cur.kind != CT_RPAREN);
        int        pdepth    = 0;
        while (p->cur.kind != CT_EOF) {
            if (p->cur.kind == CT_LPAREN) {
                pdepth++;
            } else if (p->cur.kind == CT_RPAREN) {
                if (pdepth == 0) {
                    break;
                }
                pdepth--;
            }
            c_next_tok(p);
        }
        if (!c_expect(p, CT_RPAREN, "expected ')' after for step")) {
            ln_pop_scope(&p->env);
            return;
        }

        uint16_t body_blk = 0U;
        if (nir_add_block(p->env.mod, &body_blk) != NIR_OK) {
            c_fail(p, NOMOS_LANG_ERR_LIMIT, "exceeded NIR block limit");
            ln_pop_scope(&p->env);
            return;
        }
        p->env.mod->insts[cbr_idx].src1 = body_blk;
        c_parse_stmt(p);

        if (!ln_cur_terminated(p->env.mod)) {
            if (has_step) {
                c_parser_t after_body = *p;
                p->pos                = step_snap.pos;
                p->line               = step_snap.line;
                p->col                = step_snap.col;
                p->cur                = step_snap.cur;
                c_parse_simple_action(p);
                p->pos  = after_body.pos;
                p->line = after_body.line;
                p->col  = after_body.col;
                p->cur  = after_body.cur;
            }
            nir_emit_br(p->env.mod, hdr_blk);
        }

        uint16_t exit_blk = 0U;
        if (nir_add_block(p->env.mod, &exit_blk) != NIR_OK) {
            c_fail(p, NOMOS_LANG_ERR_LIMIT, "exceeded NIR block limit");
            ln_pop_scope(&p->env);
            return;
        }
        p->env.mod->insts[cbr_idx].src2 = exit_blk;
        ln_pop_scope(&p->env);
        return;
    }

    c_parse_simple_action(p);
    (void)c_expect(p, CT_SEMI, "expected ';' after statement");
}

/* Pre-scans token stream after `{` to check if parameter `nm` is ever mutated */
static bool c_param_is_mutated(const c_parser_t* p, const char* nm, size_t nlen) {
    c_parser_t scan = *p;
    c_tok_t    prev;
    ln_zero(&prev, sizeof(prev));
    while (scan.cur.kind != CT_EOF) {
        if ((scan.cur.kind == CT_PLUSPLUS || scan.cur.kind == CT_MINUSMINUS) && scan.err == NOMOS_LANG_OK) {
            if (prev.kind == CT_IDENT && ln_memeq(prev.ptr, prev.len, nm, nlen)) {
                return true;
            }
            c_next_tok(&scan);
            if (scan.cur.kind == CT_IDENT && ln_memeq(scan.cur.ptr, scan.cur.len, nm, nlen)) {
                return true;
            }
            prev = scan.cur;
            continue;
        }
        if (prev.kind == CT_IDENT && ln_memeq(prev.ptr, prev.len, nm, nlen)) {
            if (scan.cur.kind == CT_ASSIGN || scan.cur.kind == CT_PLUSEQ || scan.cur.kind == CT_MINUSEQ) {
                return true;
            }
        }
        prev = scan.cur;
        c_next_tok(&scan);
    }
    return false;
}

nomos_lang_status_t nomos_c2nir_compile(const char*        src,
                                        size_t             src_len,
                                        nir_module_t*      out_mod,
                                        char*              fn_name_out,
                                        size_t             fn_name_cap,
                                        nomos_lang_diag_t* diag_out) {
    if (diag_out != NULL) {
        ln_zero(diag_out, sizeof(*diag_out));
    }
    if (src == NULL || out_mod == NULL) {
        return NOMOS_LANG_ERR_NULL;
    }

    c_parser_t p;
    ln_zero(&p, sizeof(p));
    p.src     = src;
    p.len     = src_len;
    p.line    = 1U;
    p.col     = 1U;
    p.diag    = diag_out;
    p.env.mod = out_mod;
    c_next_tok(&p);

    uint32_t mod_flags = NIR_MOD_DEFAULT;
    if (c_is_kw(&p.cur, "__driver")) {
        mod_flags |= NIR_MOD_DRIVER;
        c_next_tok(&p);
    }

    uint8_t ret_stride = 8U;
    if (!c_parse_type(&p, &p.ret_type, &ret_stride)) {
        return p.err;
    }
    if (p.cur.kind != CT_IDENT) {
        c_fail(&p, NOMOS_LANG_ERR_SYNTAX, "expected C23 function name");
        return p.err;
    }
    if (fn_name_out != NULL && fn_name_cap > 0U) {
        ln_strlcpy(fn_name_out, fn_name_cap, p.cur.ptr, p.cur.len);
    }
    c_next_tok(&p);

    if (!c_expect(&p, CT_LPAREN, "expected '(' after function name")) {
        return p.err;
    }

    nir_type_t  ptypes[NIR_MAX_PARAMS];
    uint8_t     pstrides[NIR_MAX_PARAMS];
    const char* pnames[NIR_MAX_PARAMS];
    size_t      plens[NIR_MAX_PARAMS];
    uint8_t     pcount = 0U;

    if (!(c_is_kw(&p.cur, "void") && c_peek_ch(&p, 0U) != '*')) {
        if (p.cur.kind != CT_RPAREN) {
            while (true) {
                if (pcount >= NIR_MAX_PARAMS) {
                    c_fail(&p, NOMOS_LANG_ERR_LIMIT, "too many function parameters");
                    return p.err;
                }
                if (!c_parse_type(&p, &ptypes[pcount], &pstrides[pcount]) || ptypes[pcount] == NIR_TY_VOID) {
                    c_fail(&p, NOMOS_LANG_ERR_TYPE, "invalid parameter type");
                    return p.err;
                }
                if (p.cur.kind != CT_IDENT) {
                    c_fail(&p, NOMOS_LANG_ERR_SYNTAX, "expected parameter name");
                    return p.err;
                }
                pnames[pcount] = p.cur.ptr;
                plens[pcount]  = p.cur.len;
                pcount++;
                c_next_tok(&p);
                if (p.cur.kind == CT_COMMA) {
                    c_next_tok(&p);
                } else {
                    break;
                }
            }
        }
    } else {
        c_next_tok(&p);
    }
    if (!c_expect(&p, CT_RPAREN, "expected ')' after parameters")) {
        return p.err;
    }
    if (p.cur.kind != CT_LBRACE) {
        c_fail(&p, NOMOS_LANG_ERR_SYNTAX, "expected '{' function body");
        return p.err;
    }

    nir_module_init(out_mod, mod_flags, p.ret_type, pcount, ptypes);
    uint16_t b_entry = 0U;
    if (nir_add_block(out_mod, &b_entry) != NIR_OK) {
        return NOMOS_LANG_ERR_LIMIT;
    }

    for (uint8_t i = 0U; i < pcount; ++i) {
        if (c_param_is_mutated(&p, pnames[i], plens[i])) {
            uint16_t loc = 0U;
            if (!ln_alloc_local(&p.env, ptypes[i], &loc)) {
                c_fail(&p, NOMOS_LANG_ERR_LIMIT, "exceeded NIR register local limit");
                return p.err;
            }
            nir_emit_local_set(out_mod, loc, (uint16_t)i);
            (void)ln_bind_var(&p.env, pnames[i], plens[i], ptypes[i], pstrides[i], true, loc);
        } else {
            (void)ln_bind_var(&p.env, pnames[i], plens[i], ptypes[i], pstrides[i], false, (uint16_t)i);
        }
    }

    c_parse_stmt(&p);
    if (p.err != NOMOS_LANG_OK) {
        return p.err;
    }

    if (!ln_cur_terminated(out_mod)) {
        if (p.ret_type == NIR_TY_VOID) {
            nir_emit_ret_void(out_mod);
        } else if (p.ret_type == NIR_TY_I64) {
            uint16_t z = 0U;
            nir_emit_const_i64(out_mod, 0, &z);
            nir_emit_ret(out_mod, z);
        } else {
            c_fail(&p, NOMOS_LANG_ERR_TYPE, "missing return in pointer/cap function");
            return p.err;
        }
    }

    if (nir_verify(out_mod, NULL) != NIR_OK) {
        ln_set_diag(diag_out, p.cur.line, p.cur.col, "NIR static capability/SSA verifier rejected output");
        return NOMOS_LANG_ERR_VERIFY;
    }
    return NOMOS_LANG_OK;
}

/* ============================================================================
 * PART 2: Freestanding R7RS Scheme -> `.nir` Compiler (`nomos_scm2nir_compile`)
 * ============================================================================ */

#define SCM_MAX_AST 256U

typedef enum scm_kind {
    SK_NIL = 0,
    SK_INT,
    SK_SYM,
    SK_CONS,
} scm_kind_t;

typedef struct scm_node {
    uint8_t     kind;
    const char* ptr;
    uint16_t    len;
    int64_t     num;
    uint16_t    car;
    uint16_t    cdr;
    uint32_t    line;
} scm_node_t;

typedef struct scm_loop_ctx {
    bool        active;
    const char* name;
    size_t      name_len;
    uint8_t     arity;
    uint16_t    var_locs[NIR_MAX_LOCALS];
    nir_type_t  var_tys[NIR_MAX_LOCALS];
    uint16_t    hdr_blk;
} scm_loop_ctx_t;

typedef struct scm_compiler {
    const char*         src;
    size_t              len;
    size_t              pos;
    uint32_t            line;
    uint16_t            node_cnt;
    scm_node_t          nodes[SCM_MAX_AST];
    ln_env_t            env;
    scm_loop_ctx_t      loop;
    nomos_lang_status_t err;
    nomos_lang_diag_t*  diag;
} scm_compiler_t;

static void scm_fail(scm_compiler_t* sc, nomos_lang_status_t st, uint32_t line, const char* msg) {
    if (sc->err == NOMOS_LANG_OK) {
        sc->err = st;
        ln_set_diag(sc->diag, line, 1U, msg);
    }
}

static uint16_t scm_alloc(scm_compiler_t* sc, scm_kind_t k) {
    if (sc->node_cnt >= SCM_MAX_AST) {
        scm_fail(sc, NOMOS_LANG_ERR_LIMIT, sc->line, "Scheme AST node limit exceeded");
        return 0U;
    }
    uint16_t id = sc->node_cnt++;
    ln_zero(&sc->nodes[id], sizeof(sc->nodes[id]));
    sc->nodes[id].kind = (uint8_t)k;
    sc->nodes[id].line = sc->line;
    return id;
}

static bool scm_is_ws(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }
static bool scm_is_delim(char c) { return scm_is_ws(c) || c == '(' || c == ')' || c == '[' || c == ']' || c == ';'; }

static void scm_skip(scm_compiler_t* sc) {
    while (sc->pos < sc->len) {
        char c = sc->src[sc->pos];
        if (c == '\n') {
            sc->line++;
            sc->pos++;
        } else if (scm_is_ws(c)) {
            sc->pos++;
        } else if (c == ';') {
            while (sc->pos < sc->len && sc->src[sc->pos] != '\n') {
                sc->pos++;
            }
        } else {
            break;
        }
    }
}

static uint16_t scm_read_list(scm_compiler_t* sc, char close_ch);

static uint16_t scm_read(scm_compiler_t* sc) {
    scm_skip(sc);
    if (sc->pos >= sc->len) {
        scm_fail(sc, NOMOS_LANG_ERR_SYNTAX, sc->line, "unexpected EOF in Scheme expression");
        return 0U;
    }
    char c = sc->src[sc->pos];
    if (c == '(' || c == '[') {
        sc->pos++;
        return scm_read_list(sc, c == '(' ? ')' : ']');
    }
    if (c == ')' || c == ']') {
        scm_fail(sc, NOMOS_LANG_ERR_SYNTAX, sc->line, "unexpected closing parenthesis");
        return 0U;
    }

    size_t start = sc->pos;
    while (sc->pos < sc->len && !scm_is_delim(sc->src[sc->pos])) {
        sc->pos++;
    }
    const char* tok  = sc->src + start;
    size_t      tlen = sc->pos - start;

    if (ln_eq_lit(tok, tlen, "#t")) {
        uint16_t n       = scm_alloc(sc, SK_INT);
        sc->nodes[n].num = 1;
        return n;
    }
    if (ln_eq_lit(tok, tlen, "#f")) {
        uint16_t n       = scm_alloc(sc, SK_INT);
        sc->nodes[n].num = 0;
        return n;
    }
    if (tlen > 2U && tok[0] == '#' && (tok[1] == 'x' || tok[1] == 'X')) {
        int64_t val = 0;
        for (size_t i = 2U; i < tlen; ++i) {
            char h = tok[i];
            int  d = (h >= '0' && h <= '9')   ? (h - '0')
                     : (h >= 'a' && h <= 'f') ? (10 + h - 'a')
                     : (h >= 'A' && h <= 'F') ? (10 + h - 'A')
                                              : -1;
            if (d < 0) {
                scm_fail(sc, NOMOS_LANG_ERR_SYNTAX, sc->line, "invalid hex literal");
                return 0U;
            }
            val = (val << 4) | d;
        }
        uint16_t n       = scm_alloc(sc, SK_INT);
        sc->nodes[n].num = val;
        return n;
    }

    size_t di = (tok[0] == '-' || tok[0] == '+') ? 1U : 0U;
    if (di < tlen) {
        bool    digits = true;
        int64_t val    = 0;
        for (size_t i = di; i < tlen; ++i) {
            if (tok[i] < '0' || tok[i] > '9') {
                digits = false;
                break;
            }
            val = val * 10 + (tok[i] - '0');
        }
        if (digits) {
            uint16_t n       = scm_alloc(sc, SK_INT);
            sc->nodes[n].num = (tok[0] == '-') ? -val : val;
            return n;
        }
    }

    uint16_t n       = scm_alloc(sc, SK_SYM);
    sc->nodes[n].ptr = tok;
    sc->nodes[n].len = (uint16_t)tlen;
    return n;
}

static uint16_t scm_read_list(scm_compiler_t* sc, char close_ch) {
    scm_skip(sc);
    if (sc->pos >= sc->len) {
        scm_fail(sc, NOMOS_LANG_ERR_SYNTAX, sc->line, "unterminated Scheme list");
        return 0U;
    }
    if (sc->src[sc->pos] == close_ch) {
        sc->pos++;
        return 0U; /* SK_NIL */
    }
    uint16_t item = scm_read(sc);
    if (sc->err != NOMOS_LANG_OK) {
        return 0U;
    }
    uint16_t tail       = scm_read_list(sc, close_ch);
    uint16_t cell       = scm_alloc(sc, SK_CONS);
    sc->nodes[cell].car = item;
    sc->nodes[cell].cdr = tail;
    return cell;
}

static bool scm_is_sym(const scm_compiler_t* sc, uint16_t n, const char* lit) {
    return n != 0U && sc->nodes[n].kind == (uint8_t)SK_SYM && ln_eq_lit(sc->nodes[n].ptr, sc->nodes[n].len, lit);
}

static uint32_t scm_list_len(const scm_compiler_t* sc, uint16_t list) {
    uint32_t c = 0U;
    while (list != 0U && sc->nodes[list].kind == (uint8_t)SK_CONS) {
        c++;
        list = sc->nodes[list].cdr;
    }
    return c;
}

static uint16_t scm_nth(const scm_compiler_t* sc, uint16_t list, uint32_t idx) {
    while (idx > 0U && list != 0U) {
        list = sc->nodes[list].cdr;
        idx--;
    }
    return list != 0U ? sc->nodes[list].car : 0U;
}

static nir_type_t scm_parse_ty_sym(const scm_compiler_t* sc, uint16_t sym_node) {
    if (scm_is_sym(sc, sym_node, ":ptr") || scm_is_sym(sc, sym_node, "ptr")) {
        return NIR_TY_PTR;
    }
    if (scm_is_sym(sc, sym_node, ":cap") || scm_is_sym(sc, sym_node, "cap")) {
        return NIR_TY_CAP;
    }
    if (scm_is_sym(sc, sym_node, ":void") || scm_is_sym(sc, sym_node, "void")) {
        return NIR_TY_VOID;
    }
    return NIR_TY_I64;
}

static ln_val_t scm_compile_expr(scm_compiler_t* sc, uint16_t expr, bool tail_pos);

static ln_val_t scm_compile_seq(scm_compiler_t* sc, uint16_t list, bool tail_pos) {
    ln_val_t last = {0U, NIR_TY_I64, 8U};
    if (list == 0U) {
        nir_emit_const_i64(sc->env.mod, 0, &last.id);
        return last;
    }
    while (list != 0U && sc->nodes[list].kind == (uint8_t)SK_CONS) {
        bool is_last = (sc->nodes[list].cdr == 0U);
        last         = scm_compile_expr(sc, sc->nodes[list].car, tail_pos && is_last);
        if (sc->err != NOMOS_LANG_OK || ln_cur_terminated(sc->env.mod)) {
            break;
        }
        list = sc->nodes[list].cdr;
    }
    return last;
}

static ln_val_t scm_compile_expr(scm_compiler_t* sc, uint16_t expr, bool tail_pos) {
    ln_val_t res = {0U, NIR_TY_I64, 8U};
    if (sc->err != NOMOS_LANG_OK || ln_cur_terminated(sc->env.mod)) {
        return res;
    }
    if (expr == 0U) {
        nir_emit_const_i64(sc->env.mod, 0, &res.id);
        return res;
    }

    const scm_node_t* nd = &sc->nodes[expr];
    if (nd->kind == (uint8_t)SK_INT) {
        nir_emit_const_i64(sc->env.mod, nd->num, &res.id);
        return res;
    }
    if (nd->kind == (uint8_t)SK_SYM) {
        ln_var_t* v = ln_lookup_var(&sc->env, nd->ptr, nd->len);
        if (v == NULL) {
            scm_fail(sc, NOMOS_LANG_ERR_UNBOUND, nd->line, "unbound Scheme variable");
            return res;
        }
        res.ty          = v->ty;
        res.elem_stride = v->elem_stride;
        if (v->is_local) {
            nir_emit_local_get(sc->env.mod, v->ty, v->slot_or_ssa, &res.id);
        } else {
            res.id = v->slot_or_ssa;
        }
        return res;
    }

    /* SK_CONS form */
    uint16_t head = nd->car;
    uint16_t args = nd->cdr;
    uint32_t argc = scm_list_len(sc, args);

    if (scm_is_sym(sc, head, "begin")) {
        return scm_compile_seq(sc, args, tail_pos);
    }

    if (scm_is_sym(sc, head, "set!")) {
        if (argc != 2U) {
            scm_fail(sc, NOMOS_LANG_ERR_SYNTAX, nd->line, "set! expects (set! var val)");
            return res;
        }
        uint16_t var_n = scm_nth(sc, args, 0U);
        if (sc->nodes[var_n].kind != (uint8_t)SK_SYM) {
            scm_fail(sc, NOMOS_LANG_ERR_SYNTAX, nd->line, "set! target must be a symbol");
            return res;
        }
        ln_var_t* v = ln_lookup_var(&sc->env, sc->nodes[var_n].ptr, sc->nodes[var_n].len);
        if (v == NULL || !v->is_local) {
            scm_fail(sc, NOMOS_LANG_ERR_TYPE, nd->line, "set! target is not a mutable local");
            return res;
        }
        ln_val_t rhs = scm_compile_expr(sc, scm_nth(sc, args, 1U), false);
        if (rhs.ty != v->ty) {
            scm_fail(sc, NOMOS_LANG_ERR_TYPE, nd->line, "set! value type mismatch");
            return res;
        }
        nir_emit_local_set(sc->env.mod, v->slot_or_ssa, rhs.id);
        return rhs;
    }

    if (scm_is_sym(sc, head, "let") || scm_is_sym(sc, head, "let*")) {
        bool is_star = scm_is_sym(sc, head, "let*");
        if (argc < 2U) {
            scm_fail(sc, NOMOS_LANG_ERR_SYNTAX, nd->line, "malformed let expression");
            return res;
        }
        uint16_t first = scm_nth(sc, args, 0U);

        /* Named-`let` zero-GC tail-loop: `(let loop ((a 0) (b 1)) body ...)`! */
        if (!is_star && first != 0U && sc->nodes[first].kind == (uint8_t)SK_SYM) {
            if (argc < 3U) {
                scm_fail(sc, NOMOS_LANG_ERR_SYNTAX, nd->line, "malformed named let");
                return res;
            }
            uint16_t       binds      = scm_nth(sc, args, 1U);
            uint16_t       body_list  = sc->nodes[sc->nodes[args].cdr].cdr;
            uint32_t       bcount     = scm_list_len(sc, binds);
            scm_loop_ctx_t saved_loop = sc->loop;
            if (bcount > NIR_MAX_LOCALS) {
                scm_fail(sc, NOMOS_LANG_ERR_LIMIT, nd->line, "too many named-let loop bindings");
                return res;
            }

            ln_val_t    inits[NIR_MAX_LOCALS];
            const char* bnames[NIR_MAX_LOCALS];
            uint16_t    blens[NIR_MAX_LOCALS];
            uint16_t    cur_b = binds;
            for (uint32_t i = 0U; i < bcount; ++i) {
                uint16_t pair = sc->nodes[cur_b].car;
                uint16_t vsym = scm_nth(sc, pair, 0U);
                uint16_t iexp = scm_nth(sc, pair, 1U);
                if (vsym == 0U || sc->nodes[vsym].kind != (uint8_t)SK_SYM) {
                    scm_fail(sc, NOMOS_LANG_ERR_SYNTAX, nd->line, "invalid named-let variable");
                    return res;
                }
                bnames[i] = sc->nodes[vsym].ptr;
                blens[i]  = sc->nodes[vsym].len;
                inits[i]  = scm_compile_expr(sc, iexp, false);
                cur_b     = sc->nodes[cur_b].cdr;
            }

            ln_push_scope(&sc->env);
            ln_zero(&sc->loop, sizeof(sc->loop));
            sc->loop.active   = true;
            sc->loop.name     = sc->nodes[first].ptr;
            sc->loop.name_len = sc->nodes[first].len;
            sc->loop.arity    = (uint8_t)bcount;

            for (uint32_t i = 0U; i < bcount; ++i) {
                uint16_t loc = 0U;
                if (!ln_alloc_local(&sc->env, inits[i].ty, &loc)) {
                    scm_fail(sc, NOMOS_LANG_ERR_LIMIT, nd->line, "exceeded NIR register local limit");
                    ln_pop_scope(&sc->env);
                    sc->loop = saved_loop;
                    return res;
                }
                nir_emit_local_set(sc->env.mod, loc, inits[i].id);
                (void)ln_bind_var(&sc->env, bnames[i], blens[i], inits[i].ty, inits[i].elem_stride, true, loc);
                sc->loop.var_locs[i] = loc;
                sc->loop.var_tys[i]  = inits[i].ty;
            }

            uint32_t entry_br = sc->env.mod->inst_count;
            nir_emit_br(sc->env.mod, 0U);
            uint16_t hdr_blk = 0U;
            if (nir_add_block(sc->env.mod, &hdr_blk) != NIR_OK) {
                scm_fail(sc, NOMOS_LANG_ERR_LIMIT, nd->line, "exceeded NIR block limit");
                ln_pop_scope(&sc->env);
                sc->loop = saved_loop;
                return res;
            }
            sc->env.mod->insts[entry_br].aux = hdr_blk;
            sc->loop.hdr_blk                 = hdr_blk;

            ln_val_t body_val = scm_compile_seq(sc, body_list, tail_pos);
            ln_pop_scope(&sc->env);
            sc->loop = saved_loop;
            return body_val;
        }

        /* Standard `(let ((x e1) ...) body ...)` / `(let* ...)` */
        uint16_t binds     = first;
        uint16_t body_list = sc->nodes[args].cdr;
        uint32_t bcount    = scm_list_len(sc, binds);
        if (bcount > NIR_MAX_LOCALS) {
            scm_fail(sc, NOMOS_LANG_ERR_LIMIT, nd->line, "too many let bindings");
            return res;
        }

        ln_push_scope(&sc->env);
        if (is_star) {
            uint16_t cur_b = binds;
            for (uint32_t i = 0U; i < bcount; ++i) {
                uint16_t pair = sc->nodes[cur_b].car;
                uint16_t vsym = scm_nth(sc, pair, 0U);
                ln_val_t iv   = scm_compile_expr(sc, scm_nth(sc, pair, 1U), false);
                uint16_t loc  = 0U;
                if (!ln_alloc_local(&sc->env, iv.ty, &loc)) {
                    scm_fail(sc, NOMOS_LANG_ERR_LIMIT, nd->line, "exceeded NIR register local limit");
                    ln_pop_scope(&sc->env);
                    return res;
                }
                nir_emit_local_set(sc->env.mod, loc, iv.id);
                (void)ln_bind_var(
                    &sc->env, sc->nodes[vsym].ptr, sc->nodes[vsym].len, iv.ty, iv.elem_stride, true, loc);
                cur_b = sc->nodes[cur_b].cdr;
            }
        } else {
            ln_val_t inits[NIR_MAX_LOCALS];
            uint16_t vsyms[NIR_MAX_LOCALS];
            uint16_t cur_b = binds;
            for (uint32_t i = 0U; i < bcount; ++i) {
                uint16_t pair = sc->nodes[cur_b].car;
                vsyms[i]      = scm_nth(sc, pair, 0U);
                inits[i]      = scm_compile_expr(sc, scm_nth(sc, pair, 1U), false);
                cur_b         = sc->nodes[cur_b].cdr;
            }
            for (uint32_t i = 0U; i < bcount; ++i) {
                uint16_t loc = 0U;
                if (!ln_alloc_local(&sc->env, inits[i].ty, &loc)) {
                    scm_fail(sc, NOMOS_LANG_ERR_LIMIT, nd->line, "exceeded NIR register local limit");
                    ln_pop_scope(&sc->env);
                    return res;
                }
                nir_emit_local_set(sc->env.mod, loc, inits[i].id);
                (void)ln_bind_var(&sc->env,
                                  sc->nodes[vsyms[i]].ptr,
                                  sc->nodes[vsyms[i]].len,
                                  inits[i].ty,
                                  inits[i].elem_stride,
                                  true,
                                  loc);
            }
        }

        ln_val_t body_val = scm_compile_seq(sc, body_list, tail_pos);
        ln_pop_scope(&sc->env);
        return body_val;
    }

    if (scm_is_sym(sc, head, "while")) {
        if (argc < 2U) {
            scm_fail(sc, NOMOS_LANG_ERR_SYNTAX, nd->line, "while expects condition and body");
            return res;
        }
        uint32_t entry_br = sc->env.mod->inst_count;
        nir_emit_br(sc->env.mod, 0U);
        uint16_t hdr_blk = 0U;
        if (nir_add_block(sc->env.mod, &hdr_blk) != NIR_OK) {
            scm_fail(sc, NOMOS_LANG_ERR_LIMIT, nd->line, "exceeded NIR block limit");
            return res;
        }
        sc->env.mod->insts[entry_br].aux = hdr_blk;

        ln_val_t cond    = scm_compile_expr(sc, scm_nth(sc, args, 0U), false);
        uint32_t cbr_idx = sc->env.mod->inst_count;
        nir_emit_condbr(sc->env.mod, cond.id, 0U, 0U);

        uint16_t body_blk = 0U;
        if (nir_add_block(sc->env.mod, &body_blk) != NIR_OK) {
            scm_fail(sc, NOMOS_LANG_ERR_LIMIT, nd->line, "exceeded NIR block limit");
            return res;
        }
        sc->env.mod->insts[cbr_idx].src1 = body_blk;
        (void)scm_compile_seq(sc, sc->nodes[args].cdr, false);
        if (!ln_cur_terminated(sc->env.mod)) {
            nir_emit_br(sc->env.mod, hdr_blk);
        }

        uint16_t exit_blk = 0U;
        if (nir_add_block(sc->env.mod, &exit_blk) != NIR_OK) {
            scm_fail(sc, NOMOS_LANG_ERR_LIMIT, nd->line, "exceeded NIR block limit");
            return res;
        }
        sc->env.mod->insts[cbr_idx].src2 = exit_blk;
        nir_emit_const_i64(sc->env.mod, 0, &res.id);
        return res;
    }

    if (scm_is_sym(sc, head, "if")) {
        if (argc < 2U || argc > 3U) {
            scm_fail(sc, NOMOS_LANG_ERR_SYNTAX, nd->line, "if expects 2 or 3 arguments");
            return res;
        }
        ln_val_t cond    = scm_compile_expr(sc, scm_nth(sc, args, 0U), false);
        uint32_t cbr_idx = sc->env.mod->inst_count;
        nir_emit_condbr(sc->env.mod, cond.id, 0U, 0U);

        uint16_t res_loc     = 0U;
        bool     has_res_loc = false;

        uint16_t then_blk = 0U;
        if (nir_add_block(sc->env.mod, &then_blk) != NIR_OK) {
            scm_fail(sc, NOMOS_LANG_ERR_LIMIT, nd->line, "exceeded NIR block limit");
            return res;
        }
        sc->env.mod->insts[cbr_idx].src1 = then_blk;
        ln_val_t tv                      = scm_compile_expr(sc, scm_nth(sc, args, 1U), tail_pos);
        bool     then_open               = !ln_cur_terminated(sc->env.mod);
        uint32_t then_br_idx             = 0U;
        if (then_open) {
            if (tv.ty != NIR_TY_VOID) {
                if (!ln_alloc_local(&sc->env, tv.ty, &res_loc)) {
                    scm_fail(sc, NOMOS_LANG_ERR_LIMIT, nd->line, "exceeded NIR register local limit");
                    return res;
                }
                has_res_loc = true;
                res.ty      = tv.ty;
                nir_emit_local_set(sc->env.mod, res_loc, tv.id);
            }
            then_br_idx = sc->env.mod->inst_count;
            nir_emit_br(sc->env.mod, 0U);
        }

        uint16_t else_blk = 0U;
        if (nir_add_block(sc->env.mod, &else_blk) != NIR_OK) {
            if (has_res_loc) {
                ln_free_local(&sc->env, res_loc);
            }
            scm_fail(sc, NOMOS_LANG_ERR_LIMIT, nd->line, "exceeded NIR block limit");
            return res;
        }
        sc->env.mod->insts[cbr_idx].src2 = else_blk;
        ln_val_t fv                      = {0U, NIR_TY_I64, 8U};
        if (argc == 3U) {
            fv = scm_compile_expr(sc, scm_nth(sc, args, 2U), tail_pos);
        } else {
            nir_emit_const_i64(sc->env.mod, 0, &fv.id);
        }
        bool     else_open   = !ln_cur_terminated(sc->env.mod);
        uint32_t else_br_idx = 0U;
        if (else_open) {
            if (fv.ty != NIR_TY_VOID) {
                if (!has_res_loc) {
                    if (!ln_alloc_local(&sc->env, fv.ty, &res_loc)) {
                        scm_fail(sc, NOMOS_LANG_ERR_LIMIT, nd->line, "exceeded NIR register local limit");
                        return res;
                    }
                    has_res_loc = true;
                    res.ty      = fv.ty;
                }
                nir_emit_local_set(sc->env.mod, res_loc, fv.id);
            }
            else_br_idx = sc->env.mod->inst_count;
            nir_emit_br(sc->env.mod, 0U);
        }

        if (then_open || else_open) {
            uint16_t merge_blk = 0U;
            if (nir_add_block(sc->env.mod, &merge_blk) != NIR_OK) {
                if (has_res_loc) {
                    ln_free_local(&sc->env, res_loc);
                }
                scm_fail(sc, NOMOS_LANG_ERR_LIMIT, nd->line, "exceeded NIR block limit");
                return res;
            }
            if (then_open) {
                sc->env.mod->insts[then_br_idx].aux = merge_blk;
            }
            if (else_open) {
                sc->env.mod->insts[else_br_idx].aux = merge_blk;
            }
            if (has_res_loc) {
                nir_emit_local_get(sc->env.mod, res.ty, res_loc, &res.id);
                ln_free_local(&sc->env, res_loc);
            } else {
                res.ty = NIR_TY_VOID;
            }
        }
        return res;
    }

    /* Named-`let` tail jump `(loop next1 next2 ...)` */
    if (sc->loop.active && head != 0U && sc->nodes[head].kind == (uint8_t)SK_SYM &&
        ln_memeq(sc->nodes[head].ptr, sc->nodes[head].len, sc->loop.name, sc->loop.name_len)) {
        if (argc != sc->loop.arity) {
            scm_fail(sc, NOMOS_LANG_ERR_SYNTAX, nd->line, "named-let loop call arity mismatch");
            return res;
        }
        ln_val_t next_vals[NIR_MAX_LOCALS];
        for (uint32_t i = 0U; i < argc; ++i) {
            next_vals[i] = scm_compile_expr(sc, scm_nth(sc, args, i), false);
            if (next_vals[i].ty != sc->loop.var_tys[i]) {
                scm_fail(sc, NOMOS_LANG_ERR_TYPE, nd->line, "named-let loop arg type mismatch");
                return res;
            }
        }
        for (uint32_t i = 0U; i < argc; ++i) {
            nir_emit_local_set(sc->env.mod, sc->loop.var_locs[i], next_vals[i].id);
        }
        nir_emit_br(sc->env.mod, sc->loop.hdr_blk);
        return res;
    }

    /* Evaluate arguments for builtin operators & NIR intrinsics */
    ln_val_t ev[8];
    if (argc > 8U) {
        scm_fail(sc, NOMOS_LANG_ERR_LIMIT, nd->line, "too many arguments in Scheme call");
        return res;
    }
    for (uint32_t i = 0U; i < argc; ++i) {
        ev[i] = scm_compile_expr(sc, scm_nth(sc, args, i), false);
    }
    if (sc->err != NOMOS_LANG_OK) {
        return res;
    }

    if (scm_is_sym(sc, head, "+") && argc >= 1U) {
        uint16_t acc = ev[0].id;
        for (uint32_t i = 1U; i < argc; ++i) {
            nir_emit_binop(sc->env.mod, NIR_OP_ADD, acc, ev[i].id, &acc);
        }
        res.id = acc;
        return res;
    }
    if (scm_is_sym(sc, head, "-") && argc >= 1U) {
        if (argc == 1U) {
            uint16_t z = 0U;
            nir_emit_const_i64(sc->env.mod, 0, &z);
            nir_emit_binop(sc->env.mod, NIR_OP_SUB, z, ev[0].id, &res.id);
            return res;
        }
        uint16_t acc = ev[0].id;
        for (uint32_t i = 1U; i < argc; ++i) {
            nir_emit_binop(sc->env.mod, NIR_OP_SUB, acc, ev[i].id, &acc);
        }
        res.id = acc;
        return res;
    }
    if (scm_is_sym(sc, head, "*") && argc >= 1U) {
        uint16_t acc = ev[0].id;
        for (uint32_t i = 1U; i < argc; ++i) {
            nir_emit_binop(sc->env.mod, NIR_OP_MUL, acc, ev[i].id, &acc);
        }
        res.id = acc;
        return res;
    }
    if ((scm_is_sym(sc, head, "quotient") || scm_is_sym(sc, head, "/")) && argc == 2U) {
        nir_emit_binop(sc->env.mod, NIR_OP_UDIV, ev[0].id, ev[1].id, &res.id);
        return res;
    }
    if (scm_is_sym(sc, head, "=") && argc == 2U) {
        nir_emit_binop(sc->env.mod, NIR_OP_CMP_EQ, ev[0].id, ev[1].id, &res.id);
        return res;
    }
    if (scm_is_sym(sc, head, "!=") && argc == 2U) {
        nir_emit_binop(sc->env.mod, NIR_OP_CMP_EQ, ev[0].id, ev[1].id, &res.id);
        res.id = ln_emit_not_bool(sc->env.mod, res.id);
        return res;
    }
    if (scm_is_sym(sc, head, "<") && argc == 2U) {
        nir_emit_binop(sc->env.mod, NIR_OP_CMP_LT, ev[0].id, ev[1].id, &res.id);
        return res;
    }
    if (scm_is_sym(sc, head, ">") && argc == 2U) {
        nir_emit_binop(sc->env.mod, NIR_OP_CMP_GT, ev[0].id, ev[1].id, &res.id);
        return res;
    }
    if (scm_is_sym(sc, head, "<=") && argc == 2U) {
        nir_emit_binop(sc->env.mod, NIR_OP_CMP_GT, ev[0].id, ev[1].id, &res.id);
        res.id = ln_emit_not_bool(sc->env.mod, res.id);
        return res;
    }
    if (scm_is_sym(sc, head, ">=") && argc == 2U) {
        nir_emit_binop(sc->env.mod, NIR_OP_CMP_LT, ev[0].id, ev[1].id, &res.id);
        res.id = ln_emit_not_bool(sc->env.mod, res.id);
        return res;
    }
    if (scm_is_sym(sc, head, "not") && argc == 1U) {
        res.id = ln_emit_not_bool(sc->env.mod, ev[0].id);
        return res;
    }
    if ((scm_is_sym(sc, head, "bit-and") || scm_is_sym(sc, head, "and")) && argc == 2U) {
        nir_emit_binop(sc->env.mod, NIR_OP_AND, ev[0].id, ev[1].id, &res.id);
        return res;
    }
    if ((scm_is_sym(sc, head, "bit-or") || scm_is_sym(sc, head, "or")) && argc == 2U) {
        nir_emit_binop(sc->env.mod, NIR_OP_OR, ev[0].id, ev[1].id, &res.id);
        return res;
    }
    if (scm_is_sym(sc, head, "bit-xor") && argc == 2U) {
        nir_emit_binop(sc->env.mod, NIR_OP_XOR, ev[0].id, ev[1].id, &res.id);
        return res;
    }
    if ((scm_is_sym(sc, head, "shl") || scm_is_sym(sc, head, "ash")) && argc == 2U) {
        nir_emit_binop(sc->env.mod, NIR_OP_SHL, ev[0].id, ev[1].id, &res.id);
        return res;
    }
    if (scm_is_sym(sc, head, "lsr") && argc == 2U) {
        nir_emit_binop(sc->env.mod, NIR_OP_LSR, ev[0].id, ev[1].id, &res.id);
        return res;
    }
    if (scm_is_sym(sc, head, "ptr+") && argc == 2U && ev[0].ty == NIR_TY_PTR && ev[1].ty == NIR_TY_I64) {
        nir_emit_ptr_offset(sc->env.mod, ev[0].id, ev[1].id, &res.id);
        res.ty = NIR_TY_PTR;
        return res;
    }
    if (scm_is_sym(sc, head, "dron-rel-ptr") && argc == 1U && ev[0].ty == NIR_TY_PTR) {
        nir_emit_dron_rel_ptr(sc->env.mod, ev[0].id, &res.id);
        res.ty = NIR_TY_PTR;
        return res;
    }
    if ((scm_is_sym(sc, head, "load-i64") || scm_is_sym(sc, head, "load-u32")) && (argc == 1U || argc == 2U) &&
        ev[0].ty == NIR_TY_PTR) {
        uint16_t ptr_id = ev[0].id;
        if (argc == 2U) {
            nir_emit_ptr_offset(sc->env.mod, ev[0].id, ev[1].id, &ptr_id);
        }
        nir_op_t lop = scm_is_sym(sc, head, "load-i64") ? NIR_OP_LOAD_I64 : NIR_OP_LOAD_U32;
        nir_emit_load(sc->env.mod, lop, ptr_id, 0, &res.id);
        return res;
    }
    if ((scm_is_sym(sc, head, "store-i64!") || scm_is_sym(sc, head, "store-u32!")) && (argc == 2U || argc == 3U) &&
        ev[0].ty == NIR_TY_PTR) {
        uint16_t ptr_id = ev[0].id;
        uint16_t val_id = ev[1].id;
        if (argc == 3U) {
            nir_emit_ptr_offset(sc->env.mod, ev[0].id, ev[1].id, &ptr_id);
            val_id = ev[2].id;
        }
        nir_op_t sop = scm_is_sym(sc, head, "store-i64!") ? NIR_OP_STORE_I64 : NIR_OP_STORE_U32;
        nir_emit_store(sc->env.mod, sop, ptr_id, val_id, 0);
        res.id = val_id;
        return res;
    }
    if (scm_is_sym(sc, head, "cap-rights") && argc == 1U && ev[0].ty == NIR_TY_CAP) {
        nir_emit_cap_rights(sc->env.mod, ev[0].id, &res.id);
        return res;
    }
    if (scm_is_sym(sc, head, "mmio-load32") && argc == 2U && ev[0].ty == NIR_TY_CAP && ev[1].ty == NIR_TY_I64) {
        nir_emit_hw_mmio_load32(sc->env.mod, ev[0].id, ev[1].id, &res.id);
        return res;
    }
    if (scm_is_sym(sc, head, "mmio-store32!") && argc == 3U && ev[0].ty == NIR_TY_CAP && ev[1].ty == NIR_TY_I64 &&
        ev[2].ty == NIR_TY_I64) {
        nir_emit_hw_mmio_store32(sc->env.mod, ev[0].id, ev[1].id, ev[2].id);
        res.id = ev[2].id;
        return res;
    }

    scm_fail(sc, NOMOS_LANG_ERR_UNBOUND, nd->line, "unknown Scheme primitive or mistyped arguments");
    return res;
}

static bool scm_tree_mutates(const scm_compiler_t* sc, uint16_t node, const char* nm, size_t nlen) {
    if (node == 0U || sc->nodes[node].kind != (uint8_t)SK_CONS) {
        return false;
    }
    uint16_t h = sc->nodes[node].car;
    if (scm_is_sym(sc, h, "set!")) {
        uint16_t target = scm_nth(sc, sc->nodes[node].cdr, 0U);
        if (target != 0U && sc->nodes[target].kind == (uint8_t)SK_SYM &&
            ln_memeq(sc->nodes[target].ptr, sc->nodes[target].len, nm, nlen)) {
            return true;
        }
    }
    uint16_t cur = node;
    while (cur != 0U && sc->nodes[cur].kind == (uint8_t)SK_CONS) {
        if (scm_tree_mutates(sc, sc->nodes[cur].car, nm, nlen)) {
            return true;
        }
        cur = sc->nodes[cur].cdr;
    }
    return false;
}

nomos_lang_status_t nomos_scm2nir_compile(const char*        src,
                                          size_t             src_len,
                                          nir_module_t*      out_mod,
                                          char*              fn_name_out,
                                          size_t             fn_name_cap,
                                          nomos_lang_diag_t* diag_out) {
    if (diag_out != NULL) {
        ln_zero(diag_out, sizeof(*diag_out));
    }
    if (src == NULL || out_mod == NULL) {
        return NOMOS_LANG_ERR_NULL;
    }

    scm_compiler_t sc;
    ln_zero(&sc, sizeof(sc));
    sc.src      = src;
    sc.len      = src_len;
    sc.line     = 1U;
    sc.node_cnt = 1U; /* 0 = NIL */
    sc.diag     = diag_out;
    sc.env.mod  = out_mod;

    uint16_t root = scm_read(&sc);
    if (sc.err != NOMOS_LANG_OK) {
        return sc.err;
    }
    if (root == 0U || sc.nodes[root].kind != (uint8_t)SK_CONS) {
        scm_fail(&sc, NOMOS_LANG_ERR_SYNTAX, 1U, "expected (define (fn ...) body)");
        return sc.err;
    }

    uint16_t def_sym   = sc.nodes[root].car;
    uint32_t mod_flags = NIR_MOD_DEFAULT;
    if (scm_is_sym(&sc, def_sym, "define-driver")) {
        mod_flags |= NIR_MOD_DRIVER;
    } else if (!scm_is_sym(&sc, def_sym, "define")) {
        scm_fail(&sc, NOMOS_LANG_ERR_SYNTAX, 1U, "top-level Scheme form must be define or define-driver");
        return sc.err;
    }

    uint16_t rest = sc.nodes[root].cdr;
    if (scm_list_len(&sc, rest) < 2U) {
        scm_fail(&sc, NOMOS_LANG_ERR_SYNTAX, 1U, "define requires signature and body");
        return sc.err;
    }
    uint16_t sig       = sc.nodes[rest].car;
    uint16_t body_list = sc.nodes[rest].cdr;
    if (sig == 0U || sc.nodes[sig].kind != (uint8_t)SK_CONS || sc.nodes[sc.nodes[sig].car].kind != (uint8_t)SK_SYM) {
        scm_fail(&sc, NOMOS_LANG_ERR_SYNTAX, 1U, "expected (define (fn-name params...) body)");
        return sc.err;
    }

    uint16_t fn_sym = sc.nodes[sig].car;
    if (fn_name_out != NULL && fn_name_cap > 0U) {
        ln_strlcpy(fn_name_out, fn_name_cap, sc.nodes[fn_sym].ptr, sc.nodes[fn_sym].len);
    }

    nir_type_t  ptypes[NIR_MAX_PARAMS];
    const char* pnames[NIR_MAX_PARAMS];
    uint16_t    plens[NIR_MAX_PARAMS];
    uint8_t     pcount = 0U;

    uint16_t pcur = sc.nodes[sig].cdr;
    while (pcur != 0U && sc.nodes[pcur].kind == (uint8_t)SK_CONS) {
        if (pcount >= NIR_MAX_PARAMS) {
            scm_fail(&sc, NOMOS_LANG_ERR_LIMIT, 1U, "too many Scheme parameters");
            return sc.err;
        }
        uint16_t pspec = sc.nodes[pcur].car;
        if (sc.nodes[pspec].kind == (uint8_t)SK_SYM) {
            pnames[pcount] = sc.nodes[pspec].ptr;
            plens[pcount]  = sc.nodes[pspec].len;
            ptypes[pcount] = NIR_TY_I64;
        } else if (sc.nodes[pspec].kind == (uint8_t)SK_CONS && scm_list_len(&sc, pspec) == 2U) {
            uint16_t psym  = scm_nth(&sc, pspec, 0U);
            uint16_t ptsym = scm_nth(&sc, pspec, 1U);
            if (sc.nodes[psym].kind != (uint8_t)SK_SYM) {
                scm_fail(&sc, NOMOS_LANG_ERR_SYNTAX, 1U, "invalid typed parameter name");
                return sc.err;
            }
            pnames[pcount] = sc.nodes[psym].ptr;
            plens[pcount]  = sc.nodes[psym].len;
            ptypes[pcount] = scm_parse_ty_sym(&sc, ptsym);
        } else {
            scm_fail(&sc, NOMOS_LANG_ERR_SYNTAX, 1U, "invalid Scheme parameter specification");
            return sc.err;
        }
        pcount++;
        pcur = sc.nodes[pcur].cdr;
    }

    nir_module_init(out_mod, mod_flags, NIR_TY_I64, pcount, ptypes);
    uint16_t b_entry = 0U;
    if (nir_add_block(out_mod, &b_entry) != NIR_OK) {
        return NOMOS_LANG_ERR_LIMIT;
    }

    for (uint8_t i = 0U; i < pcount; ++i) {
        if (scm_tree_mutates(&sc, body_list, pnames[i], plens[i])) {
            uint16_t loc = 0U;
            if (!ln_alloc_local(&sc.env, ptypes[i], &loc)) {
                scm_fail(&sc, NOMOS_LANG_ERR_LIMIT, 1U, "exceeded NIR register local limit");
                return sc.err;
            }
            nir_emit_local_set(out_mod, loc, (uint16_t)i);
            (void)ln_bind_var(&sc.env, pnames[i], plens[i], ptypes[i], 8U, true, loc);
        } else {
            (void)ln_bind_var(&sc.env, pnames[i], plens[i], ptypes[i], 8U, false, (uint16_t)i);
        }
    }

    ln_val_t body_res = scm_compile_seq(&sc, body_list, true);
    if (sc.err != NOMOS_LANG_OK) {
        return sc.err;
    }

    out_mod->ret_type = (uint8_t)body_res.ty;
    if (!ln_cur_terminated(out_mod)) {
        if (body_res.ty == NIR_TY_VOID) {
            nir_emit_ret_void(out_mod);
        } else {
            nir_emit_ret(out_mod, body_res.id);
        }
    }

    if (nir_verify(out_mod, NULL) != NIR_OK) {
        ln_set_diag(diag_out, sc.line, 1U, "NIR static capability/SSA verifier rejected Scheme output");
        return NOMOS_LANG_ERR_VERIFY;
    }
    return NOMOS_LANG_OK;
}

/* ============================================================================
 * PART 3: `^Package` `.nir` DRON v2 Arena Bundle Builder & Extractor
 * ============================================================================ */

nomos_status_t nomos_package_build_nir(
    void* arena_16k, const char* pkg_name, const char* lang_name, const nir_module_t* mod, uint32_t* total_bytes_out) {
    if (arena_16k == NULL || pkg_name == NULL || mod == NULL) {
        return NOMOS_ERR_NULL;
    }
    if (nir_verify(mod, NULL) != NIR_OK) {
        return NOMOS_ERR_INVALID_DRON;
    }

    uint8_t wire[4096];
    size_t  wire_len = 0U;
    if (nir_serialize(mod, wire, sizeof(wire), &wire_len) != NIR_OK) {
        return NOMOS_ERR_NO_MEMORY;
    }

    const char*     lang = (lang_name != NULL && lang_name[0] != '\0') ? lang_name : "nir";
    ndron_builder_t b;
    if (ndron_builder_init(&b, arena_16k, NDRON_ARENA_QUANTUM) != NDRON_OK) {
        return NOMOS_ERR_NO_MEMORY;
    }

    uint32_t root = 0U;
    uint32_t map  = 0U;
    uint32_t kv   = 0U;
    ndron_alloc_slots(&b, 1U, &root);
    ndron_set_tagged(&b, root, "Package", 7U, &map);
    ndron_set_map(&b, map, 4U, &kv);

    ndron_set_sym_kind(&b, kv + 0U, NDRON_KEYWORD, "name", 4U);
    ndron_set_bytes_kind(&b, kv + 16U, NDRON_STRING, pkg_name, (uint32_t)ln_strlen(pkg_name));

    ndron_set_sym_kind(&b, kv + 32U, NDRON_KEYWORD, "lang", 4U);
    ndron_set_bytes_kind(&b, kv + 48U, NDRON_STRING, lang, (uint32_t)ln_strlen(lang));

    ndron_set_sym_kind(&b, kv + 64U, NDRON_KEYWORD, "arity", 5U);
    ndron_set_int(&b, kv + 80U, (int64_t)mod->param_count);

    ndron_set_sym_kind(&b, kv + 96U, NDRON_KEYWORD, "nir", 3U);
    ndron_set_bytes_kind(&b, kv + 112U, NDRON_BYTES, wire, (uint32_t)wire_len);

    if (ndron_builder_finish(&b, root, NULL, total_bytes_out) != NDRON_OK) {
        return NOMOS_ERR_INVALID_DRON;
    }
    return NOMOS_OK;
}

nomos_status_t nomos_package_extract_nir(
    const void* pkg_arena, size_t arena_cap_bytes, nir_module_t* out_mod, char* name_out, size_t name_cap) {
    if (pkg_arena == NULL || out_mod == NULL) {
        return NOMOS_ERR_NULL;
    }
    if (ndron_validate(pkg_arena, arena_cap_bytes) != NDRON_OK) {
        return NOMOS_ERR_INVALID_DRON;
    }
    const ndron_val_t* root = ndron_root(pkg_arena);
    if (root == NULL || root->kind != (uint8_t)NDRON_TAGGED) {
        return NOMOS_ERR_INVALID_DRON;
    }
    uint32_t    tlen = 0U;
    const char* tag  = ndron_sym_lookup(pkg_arena, root->sym_or_len, &tlen);
    if (tag == NULL || !ln_eq_lit(tag, tlen, "Package")) {
        return NOMOS_ERR_INVALID_DRON;
    }
    const ndron_val_t* pmap = ndron_tagged_inner(root);
    if (name_out != NULL && name_cap > 0U) {
        const ndron_val_t* nv   = ndron_map_get_kw(pkg_arena, pmap, ":name");
        uint32_t           nlen = 0U;
        const uint8_t*     nptr = ndron_bytes_ptr(nv, &nlen);
        ln_strlcpy(name_out, name_cap, (const char*)nptr, nlen);
    }
    const ndron_val_t* nir_v = ndron_map_get_kw(pkg_arena, pmap, ":nir");
    if (nir_v == NULL || nir_v->kind != (uint8_t)NDRON_BYTES) {
        return NOMOS_ERR_INVALID_DRON;
    }
    uint32_t       wlen = 0U;
    const uint8_t* wptr = ndron_bytes_ptr(nir_v, &wlen);
    if (wptr == NULL || nir_deserialize(wptr, wlen, out_mod) != NIR_OK) {
        return NOMOS_ERR_INVALID_DRON;
    }
    return NOMOS_OK;
}
