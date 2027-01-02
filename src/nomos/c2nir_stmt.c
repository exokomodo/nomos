#include "lang_nir_internal.h"

/* Parses an assignment/expression without consuming trailing `;` (for `for` headers & statements) */
static void c_parse_simple_action(c_parser_t* p) {
    if (p->err != NOMOS_LANG_OK || ln_cur_terminated(p->env.mod)) {
        return;
    }
    if (c_starts_type(&p->cur)) {
        nir_type_t vty    = NIR_TY_I64;
        uint8_t    stride = 8U;
        if (!nomos_c2nir_parse_type(p, &vty, &stride) || vty == NIR_TY_VOID) {
            c_fail(p, NOMOS_LANG_ERR_TYPE, "invalid local variable type");
            return;
        }
        if (p->cur.kind != CT_IDENT) {
            c_fail(p, NOMOS_LANG_ERR_SYNTAX, "expected variable name");
            return;
        }
        const char* vname = p->cur.ptr;
        size_t      vlen  = p->cur.len;
        nomos_c2nir_next_tok(p);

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
            nomos_c2nir_next_tok(p);
            ln_val_t init = nomos_c2nir_parse_expr(p);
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
        nomos_c2nir_next_tok(p);
        ln_val_t ptr = nomos_c2nir_parse_unary(p);
        if (!c_expect(p, CT_ASSIGN, "expected '=' after pointer dereference")) {
            return;
        }
        ln_val_t val = nomos_c2nir_parse_expr(p);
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
        nomos_c2nir_next_tok(p);

        if (p->cur.kind == CT_ASSIGN || p->cur.kind == CT_PLUSEQ || p->cur.kind == CT_MINUSEQ) {
            c_tok_kind_t aop = p->cur.kind;
            nomos_c2nir_next_tok(p);
            ln_var_t* v = ln_lookup_var(&p->env, nm, nlen);
            if (v == NULL || !v->is_local) {
                c_fail(p, NOMOS_LANG_ERR_TYPE, "assignment target must be a mutable variable");
                return;
            }
            ln_val_t rhs = nomos_c2nir_parse_expr(p);
            uint16_t src = rhs.id;
            if (aop != CT_ASSIGN) {
                uint16_t cur = 0U;
                nir_emit_local_get(p->env.mod, v->ty, v->slot_or_ssa, &cur);
                if (v->ty == NIR_TY_PTR && rhs.ty == NIR_TY_I64 && aop == CT_PLUSEQ) {
                    uint16_t off = nomos_c2nir_scale_index(p, rhs.id, v->elem_stride);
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
                nomos_c2nir_next_tok(p);
                ln_val_t idx = nomos_c2nir_parse_expr(p);
                if (p->cur.kind == CT_RBRACK) {
                    nomos_c2nir_next_tok(p);
                    if (p->cur.kind == CT_ASSIGN) {
                        nomos_c2nir_next_tok(p);
                        ln_val_t val = nomos_c2nir_parse_expr(p);
                        if (val.ty != NIR_TY_I64) {
                            c_fail(p, NOMOS_LANG_ERR_TYPE, "array store value must be integer");
                            return;
                        }
                        uint16_t base_id = v->slot_or_ssa;
                        if (v->is_local) {
                            nir_emit_local_get(p->env.mod, NIR_TY_PTR, v->slot_or_ssa, &base_id);
                        }
                        uint16_t off = nomos_c2nir_scale_index(p, idx.id, v->elem_stride);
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

    (void)nomos_c2nir_parse_expr(p);
}

static void c_parse_stmt(c_parser_t* p);

static void c_skip_dead_stmt(c_parser_t* p) {
    int depth = 0;
    while (p->cur.kind != CT_EOF) {
        if (p->cur.kind == CT_LBRACE) {
            depth++;
            nomos_c2nir_next_tok(p);
            if (depth == 0) {
                return;
            }
        } else if (p->cur.kind == CT_RBRACE) {
            if (depth <= 0) {
                return;
            }
            depth--;
            nomos_c2nir_next_tok(p);
            if (depth == 0) {
                return;
            }
        } else if (p->cur.kind == CT_SEMI && depth == 0) {
            nomos_c2nir_next_tok(p);
            return;
        } else {
            nomos_c2nir_next_tok(p);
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
        nomos_c2nir_next_tok(p);
        return;
    }

    if (p->cur.kind == CT_LBRACE) {
        nomos_c2nir_next_tok(p);
        ln_push_scope(&p->env);
        while (p->err == NOMOS_LANG_OK && p->cur.kind != CT_RBRACE && p->cur.kind != CT_EOF) {
            c_parse_stmt(p);
        }
        ln_pop_scope(&p->env);
        (void)c_expect(p, CT_RBRACE, "expected '}'");
        return;
    }

    if (c_is_kw(&p->cur, "return")) {
        nomos_c2nir_next_tok(p);
        if (p->cur.kind == CT_SEMI) {
            nomos_c2nir_next_tok(p);
            if (p->ret_type != NIR_TY_VOID) {
                c_fail(p, NOMOS_LANG_ERR_TYPE, "non-void function must return a value");
                return;
            }
            nir_emit_ret_void(p->env.mod);
            return;
        }
        ln_val_t rv = nomos_c2nir_parse_expr(p);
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
        nomos_c2nir_next_tok(p);
        if (!c_expect(p, CT_LPAREN, "expected '(' after if")) {
            return;
        }
        ln_val_t cond = nomos_c2nir_parse_expr(p);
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
            nomos_c2nir_next_tok(p);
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
        nomos_c2nir_next_tok(p);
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

        ln_val_t cond = nomos_c2nir_parse_expr(p);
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
        nomos_c2nir_next_tok(p);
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
            cond = nomos_c2nir_parse_expr(p);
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
            nomos_c2nir_next_tok(p);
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
            nomos_c2nir_next_tok(&scan);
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
        nomos_c2nir_next_tok(&scan);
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
    nomos_c2nir_next_tok(&p);

    uint32_t mod_flags = NIR_MOD_DEFAULT;
    if (c_is_kw(&p.cur, "__driver")) {
        mod_flags |= NIR_MOD_DRIVER;
        nomos_c2nir_next_tok(&p);
    }

    uint8_t ret_stride = 8U;
    if (!nomos_c2nir_parse_type(&p, &p.ret_type, &ret_stride)) {
        return p.err;
    }
    if (p.cur.kind != CT_IDENT) {
        c_fail(&p, NOMOS_LANG_ERR_SYNTAX, "expected C23 function name");
        return p.err;
    }
    if (fn_name_out != NULL && fn_name_cap > 0U) {
        ln_strlcpy(fn_name_out, fn_name_cap, p.cur.ptr, p.cur.len);
    }
    nomos_c2nir_next_tok(&p);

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
                if (!nomos_c2nir_parse_type(&p, &ptypes[pcount], &pstrides[pcount]) || ptypes[pcount] == NIR_TY_VOID) {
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
                nomos_c2nir_next_tok(&p);
                if (p.cur.kind == CT_COMMA) {
                    nomos_c2nir_next_tok(&p);
                } else {
                    break;
                }
            }
        }
    } else {
        nomos_c2nir_next_tok(&p);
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
