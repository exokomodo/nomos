#include "lang_nir_internal.h"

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
    if (scm_is_sym(sc, head, "sys-arena-create") && argc == 0U) {
        nir_emit_sys_arena_create(sc->env.mod, &res.id);
        res.ty = NIR_TY_CAP;
        return res;
    }
    if (scm_is_sym(sc, head, "sys-arena-map") && argc == 2U && ev[0].ty == NIR_TY_CAP && ev[1].ty == NIR_TY_I64) {
        nir_emit_sys_arena_map(sc->env.mod, ev[0].id, ev[1].id, &res.id);
        res.ty          = NIR_TY_PTR;
        res.elem_stride = 8U;
        return res;
    }
    if (scm_is_sym(sc, head, "sys-arena-seal") && argc == 1U && ev[0].ty == NIR_TY_CAP) {
        nir_emit_sys_arena_seal(sc->env.mod, ev[0].id, &res.id);
        res.ty = NIR_TY_CAP;
        return res;
    }
    if (scm_is_sym(sc, head, "sys-chan-send") && argc == 3U && ev[0].ty == NIR_TY_CAP && ev[1].ty == NIR_TY_CAP &&
        ev[2].ty == NIR_TY_I64) {
        nir_emit_sys_chan_send(sc->env.mod, ev[0].id, ev[1].id, ev[2].id, &res.id);
        res.ty = NIR_TY_I64;
        return res;
    }
    if (scm_is_sym(sc, head, "sys-chan-recv") && argc == 1U && ev[0].ty == NIR_TY_CAP) {
        nir_emit_sys_chan_recv(sc->env.mod, ev[0].id, &res.id);
        res.ty = NIR_TY_CAP;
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
