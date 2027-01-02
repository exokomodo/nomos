#include "ndron_internal.h"

/* ---------------- S-Expression DRON Text Parser ---------------- */

typedef struct text_parser {
    const char*      src;
    size_t           len;
    size_t           pos;
    ndron_builder_t* b;
} text_parser_t;

static bool is_ws(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == ','; }

static bool is_delim(char c) {
    return is_ws(c) || c == '(' || c == ')' || c == '{' || c == '}' || c == '[' || c == ']' || c == '"' || c == ';';
}

static void skip_ws_and_comments(text_parser_t* p) {
    while (p->pos < p->len) {
        char c = p->src[p->pos];
        if (is_ws(c)) {
            p->pos++;
        } else if (c == ';') {
            while (p->pos < p->len && p->src[p->pos] != '\n') {
                p->pos++;
            }
        } else {
            break;
        }
    }
}

static int hex_nibble(char c) {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return 10 + (c - 'a');
    }
    if (c >= 'A' && c <= 'F') {
        return 10 + (c - 'A');
    }
    return -1;
}

static ndron_status_t parse_value_into(text_parser_t* p, uint32_t slot_off, uint32_t depth);

static ndron_status_t skip_one_value(text_parser_t* p, uint32_t depth) {
    if (depth > NDRON_MAX_DEPTH) {
        return NDRON_ERR_DEPTH;
    }
    skip_ws_and_comments(p);
    if (p->pos >= p->len) {
        return NDRON_ERR_SYNTAX;
    }
    char c = p->src[p->pos];
    if (c == '(' || c == '[' || c == '{') {
        char close = (c == '(') ? ')' : ((c == '[') ? ']' : '}');
        p->pos++;
        uint32_t count = 0;
        while (true) {
            skip_ws_and_comments(p);
            if (p->pos >= p->len) {
                return NDRON_ERR_SYNTAX;
            }
            if (p->src[p->pos] == close) {
                p->pos++;
                if (close == '}' && (count & 1U) != 0U) {
                    return NDRON_ERR_SYNTAX;
                }
                return NDRON_OK;
            }
            ndron_status_t st = skip_one_value(p, depth + 1U);
            if (st != NDRON_OK) {
                return st;
            }
            count++;
        }
    }
    if (c == '^') {
        p->pos++;
        while (p->pos < p->len && !is_delim(p->src[p->pos])) {
            p->pos++;
        }
        return skip_one_value(p, depth + 1U);
    }
    if (c == '"') {
        p->pos++;
        while (p->pos < p->len) {
            char ch = p->src[p->pos++];
            if (ch == '\\') {
                if (p->pos >= p->len) {
                    return NDRON_ERR_SYNTAX;
                }
                p->pos++;
            } else if (ch == '"') {
                return NDRON_OK;
            }
        }
        return NDRON_ERR_SYNTAX;
    }
    if (c == '#' && p->pos + 1U < p->len && p->src[p->pos + 1U] == 'x' && p->pos + 2U < p->len &&
        p->src[p->pos + 2U] == '"') {
        p->pos += 3U;
        while (p->pos < p->len && p->src[p->pos] != '"') {
            p->pos++;
        }
        if (p->pos >= p->len) {
            return NDRON_ERR_SYNTAX;
        }
        p->pos++;
        return NDRON_OK;
    }
    if (c == ')' || c == ']' || c == '}') {
        return NDRON_ERR_SYNTAX;
    }
    while (p->pos < p->len && !is_delim(p->src[p->pos])) {
        p->pos++;
    }
    return NDRON_OK;
}

static bool try_parse_int64(const char* tok, size_t len, int64_t* out) {
    if (len == 0U) {
        return false;
    }
    size_t i   = 0;
    bool   neg = false;
    if (tok[0] == '-' || tok[0] == '+') {
        neg = (tok[0] == '-');
        i   = 1U;
        if (i >= len) {
            return false;
        }
    }
    uint64_t acc = 0;
    if (i + 2U <= len && tok[i] == '0' && (tok[i + 1U] == 'x' || tok[i + 1U] == 'X')) {
        i += 2U;
        if (i >= len) {
            return false;
        }
        for (; i < len; ++i) {
            int nib = hex_nibble(tok[i]);
            if (nib < 0) {
                return false;
            }
            acc = (acc << 4U) | (uint64_t)nib;
        }
    } else {
        for (; i < len; ++i) {
            if (tok[i] < '0' || tok[i] > '9') {
                return false;
            }
            acc = acc * 10ULL + (uint64_t)(tok[i] - '0');
        }
    }
    *out = neg ? -(int64_t)acc : (int64_t)acc;
    return true;
}

static bool try_parse_float64(const char* tok, size_t len, double* out) {
    if (len == 0U) {
        return false;
    }
    size_t i    = 0;
    double sign = 1.0;
    if (tok[0] == '-' || tok[0] == '+') {
        if (tok[0] == '-') {
            sign = -1.0;
        }
        i = 1U;
    }
    bool   saw_digit  = false;
    bool   saw_dot    = false;
    double val        = 0.0;
    double frac_scale = 0.1;
    for (; i < len; ++i) {
        char c = tok[i];
        if (c >= '0' && c <= '9') {
            saw_digit = true;
            if (!saw_dot) {
                val = val * 10.0 + (double)(c - '0');
            } else {
                val += (double)(c - '0') * frac_scale;
                frac_scale *= 0.1;
            }
        } else if (c == '.' && !saw_dot) {
            saw_dot = true;
        } else {
            return false;
        }
    }
    if (!saw_digit || !saw_dot) {
        return false;
    }
    *out = sign * val;
    return true;
}

static ndron_status_t parse_string_into(text_parser_t* p, uint32_t slot_off) {
    p->pos++; /* skip opening '"' */
    size_t   scan        = p->pos;
    uint32_t decoded_len = 0;
    while (scan < p->len && p->src[scan] != '"') {
        if (p->src[scan] == '\\') {
            scan++;
            if (scan >= p->len) {
                return NDRON_ERR_SYNTAX;
            }
        }
        scan++;
        decoded_len++;
    }
    if (scan >= p->len) {
        return NDRON_ERR_SYNTAX;
    }

    uint32_t       payload_off = 0;
    ndron_status_t st          = builder_alloc_raw(p->b, decoded_len + 1U, true, &payload_off);
    if (st != NDRON_OK) {
        return st;
    }
    uint8_t* dst = p->b->buf + payload_off;
    uint32_t w   = 0;
    while (p->pos < scan) {
        char ch = p->src[p->pos++];
        if (ch == '\\') {
            char esc = p->src[p->pos++];
            switch (esc) {
            case 'n':
                dst[w++] = '\n';
                break;
            case 'r':
                dst[w++] = '\r';
                break;
            case 't':
                dst[w++] = '\t';
                break;
            case '"':
                dst[w++] = '"';
                break;
            case '\\':
                dst[w++] = '\\';
                break;
            default:
                dst[w++] = (uint8_t)esc;
                break;
            }
        } else {
            dst[w++] = (uint8_t)ch;
        }
    }
    dst[w] = '\0';
    p->pos++; /* skip closing '"' */

    ndron_val_t* v    = ndron_slot_at(p->b, slot_off);
    v->kind           = (uint8_t)NDRON_STRING;
    v->sym_or_len     = w;
    v->as.ref.rel_off = (int32_t)payload_off - (int32_t)slot_off;
    return NDRON_OK;
}

static ndron_status_t parse_value_into(text_parser_t* p, uint32_t slot_off, uint32_t depth) {
    if (depth > NDRON_MAX_DEPTH) {
        return NDRON_ERR_DEPTH;
    }
    skip_ws_and_comments(p);
    if (p->pos >= p->len) {
        return NDRON_ERR_SYNTAX;
    }
    char c = p->src[p->pos];

    if (c == '"') {
        return parse_string_into(p, slot_off);
    }

    if (c == '#' && p->pos + 2U < p->len && p->src[p->pos + 1U] == 'x' && p->src[p->pos + 2U] == '"') {
        p->pos += 3U;
        size_t start = p->pos;
        while (p->pos < p->len && p->src[p->pos] != '"') {
            if (hex_nibble(p->src[p->pos]) < 0) {
                return NDRON_ERR_SYNTAX;
            }
            p->pos++;
        }
        if (p->pos >= p->len || ((p->pos - start) & 1U) != 0U) {
            return NDRON_ERR_SYNTAX;
        }
        uint32_t byte_len = (uint32_t)((p->pos - start) / 2U);
        p->pos++; /* skip '"' */
        uint32_t       payload_off = 0;
        ndron_status_t st          = builder_alloc_raw(p->b, byte_len, true, &payload_off);
        if (st != NDRON_OK) {
            return st;
        }
        for (uint32_t i = 0; i < byte_len; ++i) {
            int hi                     = hex_nibble(p->src[start + i * 2U]);
            int lo                     = hex_nibble(p->src[start + i * 2U + 1U]);
            p->b->buf[payload_off + i] = (uint8_t)((hi << 4) | lo);
        }
        ndron_val_t* v    = ndron_slot_at(p->b, slot_off);
        v->kind           = (uint8_t)NDRON_BYTES;
        v->sym_or_len     = byte_len;
        v->as.ref.rel_off = (int32_t)payload_off - (int32_t)slot_off;
        return NDRON_OK;
    }

    if (c == '^') {
        p->pos++;
        size_t start = p->pos;
        while (p->pos < p->len && !is_delim(p->src[p->pos])) {
            p->pos++;
        }
        if (p->pos == start) {
            return NDRON_ERR_SYNTAX;
        }
        uint32_t       inner_off = 0;
        ndron_status_t st = ndron_set_tagged(p->b, slot_off, p->src + start, (uint32_t)(p->pos - start), &inner_off);
        if (st != NDRON_OK) {
            return st;
        }
        return parse_value_into(p, inner_off, depth + 1U);
    }

    if (c == '(' || c == '[' || c == '{') {
        char close = (c == '(') ? ')' : ((c == '[') ? ']' : '}');
        p->pos++;
        size_t   saved = p->pos;
        uint32_t count = 0;
        while (true) {
            skip_ws_and_comments(p);
            if (p->pos >= p->len) {
                return NDRON_ERR_SYNTAX;
            }
            if (p->src[p->pos] == close) {
                p->pos++;
                break;
            }
            ndron_status_t st = skip_one_value(p, depth + 1U);
            if (st != NDRON_OK) {
                return st;
            }
            count++;
        }
        p->pos                = saved;
        uint32_t children_off = 0;
        if (close == '}') {
            if ((count & 1U) != 0U) {
                return NDRON_ERR_SYNTAX;
            }
            ndron_status_t st = ndron_set_map(p->b, slot_off, count / 2U, &children_off);
            if (st != NDRON_OK) {
                return st;
            }
        } else {
            ndron_status_t st = ndron_set_list(p->b, slot_off, count, &children_off);
            if (st != NDRON_OK) {
                return st;
            }
        }
        for (uint32_t i = 0; i < count; ++i) {
            ndron_status_t st = parse_value_into(p, children_off + i * (uint32_t)sizeof(ndron_val_t), depth + 1U);
            if (st != NDRON_OK) {
                return st;
            }
        }
        skip_ws_and_comments(p);
        if (p->pos >= p->len || p->src[p->pos] != close) {
            return NDRON_ERR_SYNTAX;
        }
        p->pos++;
        return NDRON_OK;
    }

    if (c == ')' || c == ']' || c == '}') {
        return NDRON_ERR_SYNTAX;
    }

    size_t start = p->pos;
    while (p->pos < p->len && !is_delim(p->src[p->pos])) {
        p->pos++;
    }
    const char* tok  = p->src + start;
    size_t      tlen = p->pos - start;

    if (tlen == 3U && mem_eq(tok, "nil", 3U)) {
        return ndron_set_nil(p->b, slot_off);
    }
    if (tlen == 2U && mem_eq(tok, "#t", 2U)) {
        return ndron_set_bool(p->b, slot_off, true);
    }
    if (tlen == 2U && mem_eq(tok, "#f", 2U)) {
        return ndron_set_bool(p->b, slot_off, false);
    }
    if (tok[0] == ':' && tlen > 1U) {
        return ndron_set_sym_kind(p->b, slot_off, NDRON_KEYWORD, tok + 1U, (uint32_t)(tlen - 1U));
    }
    if (tlen > 5U && mem_eq(tok, "@cap/", 5U)) {
        int64_t cap_idx = 0;
        if (!try_parse_int64(tok + 5U, tlen - 5U, &cap_idx) || cap_idx < 0) {
            return NDRON_ERR_SYNTAX;
        }
        return ndron_set_cap(p->b, slot_off, (uint32_t)cap_idx);
    }
    if (tok[0] == '@' && tlen > 1U) {
        return ndron_set_sym_kind(p->b, slot_off, NDRON_REF, tok + 1U, (uint32_t)(tlen - 1U));
    }

    int64_t iv = 0;
    if (try_parse_int64(tok, tlen, &iv)) {
        return ndron_set_int(p->b, slot_off, iv);
    }
    double fv = 0.0;
    if (try_parse_float64(tok, tlen, &fv)) {
        return ndron_set_float(p->b, slot_off, fv);
    }
    return ndron_set_sym_kind(p->b, slot_off, NDRON_SYMBOL, tok, (uint32_t)tlen);
}

ndron_status_t ndron_parse_text(
    const char* text, size_t text_len, void* arena_buf, uint32_t arena_capacity, uint32_t* total_bytes_out) {
    if (text == NULL || arena_buf == NULL) {
        return NDRON_ERR_NULL;
    }
    ndron_builder_t b;
    ndron_status_t  st = ndron_builder_init(&b, arena_buf, arena_capacity);
    if (st != NDRON_OK) {
        return st;
    }
    uint32_t root_off = 0;
    st                = ndron_alloc_slots(&b, 1U, &root_off);
    if (st != NDRON_OK) {
        return st;
    }
    text_parser_t p = {.src = text, .len = text_len, .pos = 0U, .b = &b};
    st              = parse_value_into(&p, root_off, 0U);
    if (st != NDRON_OK) {
        return st;
    }
    skip_ws_and_comments(&p);
    if (p.pos != p.len) {
        return NDRON_ERR_SYNTAX;
    }
    return ndron_builder_finish(&b, root_off, NULL, total_bytes_out);
}

/* ---------------- S-Expression DRON Text Formatter ---------------- */

typedef struct text_writer {
    char*  buf;
    size_t cap;
    size_t len;
} text_writer_t;

static bool tw_putc(text_writer_t* w, char c) {
    if (w->len + 1U >= w->cap) {
        return false;
    }
    w->buf[w->len++] = c;
    return true;
}

static bool tw_puts(text_writer_t* w, const char* s, size_t n) {
    if (w->len + n >= w->cap) {
        return false;
    }
    mem_copy(w->buf + w->len, s, n);
    w->len += n;
    return true;
}

static bool tw_put_u64(text_writer_t* w, uint64_t v) {
    char   tmp[24];
    size_t n = 0;
    if (v == 0ULL) {
        return tw_putc(w, '0');
    }
    while (v > 0ULL) {
        tmp[n++] = (char)('0' + (v % 10ULL));
        v /= 10ULL;
    }
    while (n > 0U) {
        if (!tw_putc(w, tmp[--n])) {
            return false;
        }
    }
    return true;
}

static bool tw_put_i64(text_writer_t* w, int64_t v) {
    if (v < 0) {
        if (!tw_putc(w, '-')) {
            return false;
        }
        uint64_t mag = (uint64_t)(-(v + 1)) + 1ULL;
        return tw_put_u64(w, mag);
    }
    return tw_put_u64(w, (uint64_t)v);
}

static bool format_val(const void* arena, const ndron_val_t* v, text_writer_t* w) {
    static const char HEX[] = "0123456789abcdef";
    switch ((ndron_kind_t)v->kind) {
    case NDRON_NIL:
        return tw_puts(w, "nil", 3U);
    case NDRON_BOOL:
        return tw_puts(w, v->as.u64 != 0ULL ? "#t" : "#f", 2U);
    case NDRON_INT64:
        return tw_put_i64(w, v->as.i64);
    case NDRON_FLOAT64: {
        double d = v->as.f64;
        if (d < 0.0) {
            if (!tw_putc(w, '-')) {
                return false;
            }
            d = -d;
        }
        uint64_t whole = (uint64_t)d;
        double   rem   = (d - (double)whole) * 1000000.0 + 0.5;
        uint64_t frac  = (uint64_t)rem;
        if (frac >= 1000000ULL) {
            whole += 1ULL;
            frac -= 1000000ULL;
        }
        if (!tw_put_u64(w, whole) || !tw_putc(w, '.')) {
            return false;
        }
        char digits[6];
        for (int i = 5; i >= 0; --i) {
            digits[i] = (char)('0' + (frac % 10ULL));
            frac /= 10ULL;
        }
        size_t keep = 6U;
        while (keep > 1U && digits[keep - 1U] == '0') {
            keep--;
        }
        return tw_puts(w, digits, keep);
    }
    case NDRON_CAP:
        return tw_puts(w, "@cap/", 5U) && tw_put_u64(w, v->sym_or_len);
    case NDRON_SYMBOL:
    case NDRON_KEYWORD:
    case NDRON_REF: {
        if (v->kind == (uint8_t)NDRON_KEYWORD && !tw_putc(w, ':')) {
            return false;
        }
        if (v->kind == (uint8_t)NDRON_REF && !tw_putc(w, '@')) {
            return false;
        }
        uint32_t    slen = 0;
        const char* s    = ndron_sym_lookup(arena, v->sym_or_len, &slen);
        return s != NULL && tw_puts(w, s, slen);
    }
    case NDRON_STRING: {
        uint32_t       slen = 0;
        const uint8_t* s    = ndron_bytes_ptr(v, &slen);
        if (s == NULL || !tw_putc(w, '"')) {
            return false;
        }
        for (uint32_t i = 0; i < slen; ++i) {
            char c = (char)s[i];
            if (c == '"' || c == '\\') {
                if (!tw_putc(w, '\\') || !tw_putc(w, c)) {
                    return false;
                }
            } else if (c == '\n') {
                if (!tw_puts(w, "\\n", 2U)) {
                    return false;
                }
            } else if (c == '\t') {
                if (!tw_puts(w, "\\t", 2U)) {
                    return false;
                }
            } else if (!tw_putc(w, c)) {
                return false;
            }
        }
        return tw_putc(w, '"');
    }
    case NDRON_BYTES: {
        uint32_t       blen = 0;
        const uint8_t* b    = ndron_bytes_ptr(v, &blen);
        if (b == NULL || !tw_puts(w, "#x\"", 3U)) {
            return false;
        }
        for (uint32_t i = 0; i < blen; ++i) {
            if (!tw_putc(w, HEX[b[i] >> 4U]) || !tw_putc(w, HEX[b[i] & 0x0FU])) {
                return false;
            }
        }
        return tw_putc(w, '"');
    }
    case NDRON_TAGGED: {
        uint32_t           tlen  = 0;
        const char*        t     = ndron_sym_lookup(arena, v->sym_or_len, &tlen);
        const ndron_val_t* inner = ndron_tagged_inner(v);
        return t != NULL && inner != NULL && tw_putc(w, '^') && tw_puts(w, t, tlen) && tw_putc(w, ' ') &&
               format_val(arena, inner, w);
    }
    case NDRON_LIST: {
        if (!tw_putc(w, '(')) {
            return false;
        }
        for (uint32_t i = 0; i < v->sym_or_len; ++i) {
            if (i > 0U && !tw_putc(w, ' ')) {
                return false;
            }
            if (!format_val(arena, ndron_list_get(v, i), w)) {
                return false;
            }
        }
        return tw_putc(w, ')');
    }
    case NDRON_MAP: {
        if (!tw_putc(w, '{')) {
            return false;
        }
        for (uint32_t i = 0; i < v->sym_or_len; ++i) {
            if (i > 0U && !tw_putc(w, ' ')) {
                return false;
            }
            if (!format_val(arena, ndron_map_key_at(v, i), w) || !tw_putc(w, ' ') ||
                !format_val(arena, ndron_map_val_at(v, i), w)) {
                return false;
            }
        }
        return tw_putc(w, '}');
    }
    default:
        return false;
    }
}

ndron_status_t ndron_format_text(const void* arena, char* out_buf, size_t out_capacity, size_t* written_out) {
    if (arena == NULL || out_buf == NULL || out_capacity == 0U) {
        return NDRON_ERR_NULL;
    }
    text_writer_t w = {.buf = out_buf, .cap = out_capacity, .len = 0U};
    if (!format_val(arena, ndron_root(arena), &w)) {
        return NDRON_ERR_CAPACITY;
    }
    w.buf[w.len] = '\0';
    if (written_out != NULL) {
        *written_out = w.len;
    }
    return NDRON_OK;
}
