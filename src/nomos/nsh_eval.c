#include "nsh_internal.h"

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

nsh_status_t nomos_nsh_eval_ast(nomos_nsh_t* sh, const local_frame_t* env, nsh_ref_t expr, nsh_ref_t* out) {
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
        nsh_status_t st    = nomos_nsh_eval_ast(sh, env, sh->nodes[expr].car, &inner);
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
            if (nomos_nsh_eval_ast(sh, env, sh->nodes[pair].car, &ek) != NSH_OK ||
                nomos_nsh_eval_ast(sh, env, sh->nodes[pair].cdr, &ev) != NSH_OK) {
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
            return nomos_nsh_eval_ast(sh, env, sh->nodes[rest].car, out);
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
            nsh_status_t st  = nomos_nsh_eval_ast(sh, env, sh->nodes[sh->nodes[rest].cdr].car, &val);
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
            nsh_status_t st     = nomos_nsh_eval_ast(sh, env, sh->nodes[rest].car, &cond_v);
            if (st != NSH_OK) {
                return st;
            }
            nsh_ref_t tail = sh->nodes[rest].cdr;
            if (is_truthy(sh, cond_v)) {
                return nomos_nsh_eval_ast(sh, env, sh->nodes[tail].car, out);
            }
            nsh_ref_t else_part = sh->nodes[tail].cdr;
            if (else_part == NSH_NIL_REF) {
                *out = NSH_NIL_REF;
                return NSH_OK;
            }
            return nomos_nsh_eval_ast(sh, env, sh->nodes[else_part].car, out);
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
    nsh_status_t st     = nomos_nsh_eval_ast(sh, env, head, &fn_val);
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
        st = nomos_nsh_eval_ast(sh, env, sh->nodes[cur].car, &evaled_args[argc++]);
        if (st != NSH_OK) {
            return st;
        }
        cur = sh->nodes[cur].cdr;
    }
    return nomos_nsh_apply_callable(sh, fn_val, evaled_args, argc, out);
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
            nsh_status_t st = nomos_nsh_read_expr(&lx, &stage_tokens[tok_count], &wp);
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
                    nsh_status_t st       = nomos_nsh_eval_ast(sh, NULL, stage_tokens[0], &resolved);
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

        nsh_status_t est = nomos_nsh_eval_ast(sh, NULL, stage_ast, &pipe_val);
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
