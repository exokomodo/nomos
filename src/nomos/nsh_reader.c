#include "nsh_internal.h"

nsh_status_t nomos_nsh_read_expr(nsh_lexer_t* lx, nsh_ref_t* out, bool* was_parens_out) {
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
        nsh_status_t st    = nomos_nsh_read_expr(lx, &inner, NULL);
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
        nsh_status_t st    = nomos_nsh_read_expr(lx, &inner, NULL);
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
            nsh_status_t st   = nomos_nsh_read_expr(lx, &item, NULL);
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
            if (nomos_nsh_read_expr(lx, &k, NULL) != NSH_OK || nomos_nsh_read_expr(lx, &v, NULL) != NSH_OK) {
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
