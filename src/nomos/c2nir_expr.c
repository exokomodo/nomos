#include "lang_nir_internal.h"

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

void nomos_c2nir_next_tok(c_parser_t* p) {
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

bool nomos_c2nir_parse_type(c_parser_t* p, nir_type_t* ty_out, uint8_t* stride_out) {
    while (c_is_kw(&p->cur, "const") || c_is_kw(&p->cur, "unsigned") || c_is_kw(&p->cur, "signed")) {
        nomos_c2nir_next_tok(p);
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
    nomos_c2nir_next_tok(p);
    if (c_is_kw(&p->cur, "long") || c_is_kw(&p->cur, "int")) {
        nomos_c2nir_next_tok(p); /* `long long` or `unsigned int` */
    }
    while (c_is_kw(&p->cur, "const")) {
        nomos_c2nir_next_tok(p);
    }
    if (p->cur.kind == CT_STAR) {
        nomos_c2nir_next_tok(p);
        while (p->cur.kind == CT_STAR || c_is_kw(&p->cur, "const")) {
            if (p->cur.kind == CT_STAR) {
                stride = 8U;
            }
            nomos_c2nir_next_tok(p);
        }
        base_ty = NIR_TY_PTR;
    }
    *ty_out     = base_ty;
    *stride_out = stride;
    return true;
}

uint16_t nomos_c2nir_scale_index(c_parser_t* p, uint16_t idx_val, uint8_t stride) {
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
        nomos_c2nir_next_tok(p);
        nir_emit_const_i64(p->env.mod, v, &res.id);
        return res;
    }

    if (p->cur.kind == CT_LPAREN) {
        nomos_c2nir_next_tok(p);
        /* Check for C pointer/integer type cast `(long*)expr` or `(long)expr` */
        if (c_starts_type(&p->cur)) {
            nir_type_t cast_ty     = NIR_TY_I64;
            uint8_t    cast_stride = 8U;
            if (!nomos_c2nir_parse_type(p, &cast_ty, &cast_stride)) {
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
        res = nomos_c2nir_parse_expr(p);
        (void)c_expect(p, CT_RPAREN, "expected ')'");
        return res;
    }

    if (p->cur.kind == CT_IDENT) {
        const char* id_ptr = p->cur.ptr;
        size_t      id_len = p->cur.len;
        nomos_c2nir_next_tok(p);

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
            nomos_c2nir_next_tok(p);
            ln_val_t args[3];
            uint32_t argc = 0U;
            if (p->cur.kind != CT_RPAREN) {
                while (true) {
                    if (argc >= 3U) {
                        c_fail(p, NOMOS_LANG_ERR_LIMIT, "intrinsic takes at most 3 args");
                        return res;
                    }
                    args[argc++] = nomos_c2nir_parse_expr(p);
                    if (p->cur.kind == CT_COMMA) {
                        nomos_c2nir_next_tok(p);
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
            if (ln_eq_lit(id_ptr, id_len, "sys_arena_create") && argc == 0U) {
                nir_emit_sys_arena_create(p->env.mod, &res.id);
                res.ty = NIR_TY_CAP;
                return res;
            }
            if (ln_eq_lit(id_ptr, id_len, "sys_arena_map") && argc == 2U && args[0].ty == NIR_TY_CAP &&
                args[1].ty == NIR_TY_I64) {
                nir_emit_sys_arena_map(p->env.mod, args[0].id, args[1].id, &res.id);
                res.ty          = NIR_TY_PTR;
                res.elem_stride = 8U;
                return res;
            }
            if (ln_eq_lit(id_ptr, id_len, "sys_arena_seal") && argc == 1U && args[0].ty == NIR_TY_CAP) {
                nir_emit_sys_arena_seal(p->env.mod, args[0].id, &res.id);
                res.ty = NIR_TY_CAP;
                return res;
            }
            if (ln_eq_lit(id_ptr, id_len, "sys_chan_send") && argc == 3U && args[0].ty == NIR_TY_CAP &&
                args[1].ty == NIR_TY_CAP && args[2].ty == NIR_TY_I64) {
                nir_emit_sys_chan_send(p->env.mod, args[0].id, args[1].id, args[2].id, &res.id);
                res.ty = NIR_TY_I64;
                return res;
            }
            if (ln_eq_lit(id_ptr, id_len, "sys_chan_recv") && argc == 1U && args[0].ty == NIR_TY_CAP) {
                nir_emit_sys_chan_recv(p->env.mod, args[0].id, &res.id);
                res.ty = NIR_TY_CAP;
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
            nomos_c2nir_next_tok(p);
            ln_val_t idx = nomos_c2nir_parse_expr(p);
            if (!c_expect(p, CT_RBRACK, "expected ']'")) {
                return res;
            }
            uint16_t byte_off = nomos_c2nir_scale_index(p, idx.id, res.elem_stride);
            uint16_t elem_ptr = 0U;
            nir_emit_ptr_offset(p->env.mod, res.id, byte_off, &elem_ptr);
            nir_op_t lop = (res.elem_stride == 4U) ? NIR_OP_LOAD_U32 : NIR_OP_LOAD_I64;
            nir_emit_load(p->env.mod, lop, elem_ptr, 0, &res.id);
            res.ty = NIR_TY_I64;
        }
        if ((p->cur.kind == CT_PLUSPLUS || p->cur.kind == CT_MINUSMINUS) && v->is_local && v->ty == NIR_TY_I64) {
            nir_op_t op = (p->cur.kind == CT_PLUSPLUS) ? NIR_OP_ADD : NIR_OP_SUB;
            nomos_c2nir_next_tok(p);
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

ln_val_t nomos_c2nir_parse_unary(c_parser_t* p) {
    if (p->cur.kind == CT_MINUS) {
        nomos_c2nir_next_tok(p);
        ln_val_t rhs  = nomos_c2nir_parse_unary(p);
        uint16_t zero = 0U;
        ln_val_t out  = {0U, NIR_TY_I64, 8U};
        nir_emit_const_i64(p->env.mod, 0, &zero);
        nir_emit_binop(p->env.mod, NIR_OP_SUB, zero, rhs.id, &out.id);
        return out;
    }
    if (p->cur.kind == CT_TILDE) {
        nomos_c2nir_next_tok(p);
        ln_val_t rhs   = nomos_c2nir_parse_unary(p);
        uint16_t all_f = 0U;
        ln_val_t out   = {0U, NIR_TY_I64, 8U};
        nir_emit_const_i64(p->env.mod, -1, &all_f);
        nir_emit_binop(p->env.mod, NIR_OP_XOR, rhs.id, all_f, &out.id);
        return out;
    }
    if (p->cur.kind == CT_BANG) {
        nomos_c2nir_next_tok(p);
        ln_val_t rhs = nomos_c2nir_parse_unary(p);
        ln_val_t out = {ln_emit_not_bool(p->env.mod, rhs.id), NIR_TY_I64, 8U};
        return out;
    }
    if (p->cur.kind == CT_STAR) {
        nomos_c2nir_next_tok(p);
        ln_val_t ptr = nomos_c2nir_parse_unary(p);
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
        nomos_c2nir_next_tok(p);
        if (p->cur.kind != CT_IDENT) {
            c_fail(p, NOMOS_LANG_ERR_SYNTAX, "expected variable after ++/--");
            return (ln_val_t){0U, NIR_TY_I64, 8U};
        }
        ln_var_t* v = ln_lookup_var(&p->env, p->cur.ptr, p->cur.len);
        nomos_c2nir_next_tok(p);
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
    ln_val_t lhs = nomos_c2nir_parse_unary(p);
    while (p->err == NOMOS_LANG_OK) {
        c_tok_kind_t op   = p->cur.kind;
        int          prec = c_bin_prec(op);
        if (prec < min_prec) {
            break;
        }
        nomos_c2nir_next_tok(p);
        ln_val_t rhs = c_parse_bin_rhs(p, prec + 1);
        if (p->err != NOMOS_LANG_OK) {
            return lhs;
        }

        if (op == CT_PLUS && lhs.ty == NIR_TY_PTR && rhs.ty == NIR_TY_I64) {
            uint16_t off = nomos_c2nir_scale_index(p, rhs.id, lhs.elem_stride);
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

ln_val_t nomos_c2nir_parse_expr(c_parser_t* p) {
    ln_val_t cond = c_parse_bin_rhs(p, 1);
    if (p->cur.kind == CT_QMARK) {
        nomos_c2nir_next_tok(p);
        ln_val_t vt = nomos_c2nir_parse_expr(p);
        if (!c_expect(p, CT_COLON, "expected ':' in ternary expression")) {
            return cond;
        }
        ln_val_t vf = nomos_c2nir_parse_expr(p);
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
