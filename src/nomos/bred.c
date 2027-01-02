#include <nomos/bred.h>

static void br_zero(void* dst, size_t n) {
    uint8_t* p = (uint8_t*)dst;
    for (size_t i = 0U; i < n; ++i) {
        p[i] = 0U;
    }
}

static void br_copy(void* dst, const void* src, size_t n) {
    uint8_t*       d = (uint8_t*)dst;
    const uint8_t* s = (const uint8_t*)src;
    for (size_t i = 0U; i < n; ++i) {
        d[i] = s[i];
    }
}

static size_t br_strlen(const char* s) {
    size_t n = 0U;
    while (s != NULL && s[n] != '\0') {
        ++n;
    }
    return n;
}

static void br_strlcpy(char* dst, size_t cap, const char* src, size_t len) {
    if (cap == 0U) {
        return;
    }
    size_t n = (src != NULL && len < cap - 1U) ? len : (src != NULL ? cap - 1U : 0U);
    if (n > 0U) {
        br_copy(dst, src, n);
    }
    dst[n] = '\0';
}

static void br_keep_cursor_visible(nomos_bred_t* ed) {
    uint32_t vis = ed->visible_rows > 0U ? ed->visible_rows : 18U;
    if (ed->cursor_line < ed->scroll_top) {
        ed->scroll_top = ed->cursor_line;
    } else if (ed->cursor_line >= ed->scroll_top + vis) {
        ed->scroll_top = ed->cursor_line - vis + 1U;
    }
}

static void br_record_undo(nomos_bred_t* ed, uint8_t kind, uint32_t line, uint32_t col, char ch) {
    if (ed->undo_cursor < ed->undo_len) {
        ed->undo_len = ed->undo_cursor; /* Drop invalidated redo branch */
    }
    if (ed->undo_len >= NOMOS_BRED_UNDO_CAP) {
        for (uint32_t i = 1U; i < NOMOS_BRED_UNDO_CAP; ++i) {
            ed->undo_ops[i - 1U] = ed->undo_ops[i];
        }
        ed->undo_len = NOMOS_BRED_UNDO_CAP - 1U;
    }
    ed->undo_ops[ed->undo_len++] = (nomos_bred_undo_op_t){
        .kind = kind,
        .line = (uint16_t)line,
        .col  = (uint16_t)col,
        .ch   = ch,
    };
    ed->undo_cursor = ed->undo_len;
}

void nomos_bred_init(nomos_bred_t* ed, const char* name, nomos_bred_lang_t lang) {
    if (ed == NULL) {
        return;
    }
    br_zero(ed, sizeof(*ed));
    const char* nm = (name != NULL && name[0] != '\0') ? name : "scratch.c";
    br_strlcpy(ed->name, sizeof(ed->name), nm, br_strlen(nm));
    ed->lang         = lang;
    ed->line_count   = 1U;
    ed->lines[0][0]  = '\0';
    ed->line_lens[0] = 0U;
    ed->visible_rows = 18U;
    ed->revision     = 1ULL;
}

void nomos_bred_set_text(nomos_bred_t* ed, const char* text) {
    if (ed == NULL) {
        return;
    }
    for (uint32_t i = 0U; i < NOMOS_BRED_MAX_LINES; ++i) {
        ed->lines[i][0]  = '\0';
        ed->line_lens[i] = 0U;
    }
    ed->line_count  = 1U;
    ed->cursor_line = 0U;
    ed->cursor_col  = 0U;
    ed->goal_col    = 0U;
    ed->scroll_top  = 0U;
    ed->undo_len    = 0U;
    ed->undo_cursor = 0U;
    ed->dirty       = false;
    ed->revision++;

    if (text == NULL) {
        return;
    }
    uint32_t ln = 0U;
    uint16_t cl = 0U;
    for (size_t i = 0U; text[i] != '\0'; ++i) {
        char c = text[i];
        if (c == '\r') {
            continue;
        }
        if (c == '\n') {
            ed->lines[ln][cl] = '\0';
            ed->line_lens[ln] = cl;
            if (ln + 1U >= NOMOS_BRED_MAX_LINES) {
                break;
            }
            ln++;
            cl                = 0U;
            ed->line_count    = ln + 1U;
            ed->lines[ln][0]  = '\0';
            ed->line_lens[ln] = 0U;
        } else if (cl + 1U < NOMOS_BRED_LINE_CAP) {
            ed->lines[ln][cl++] = c;
            ed->lines[ln][cl]   = '\0';
            ed->line_lens[ln]   = cl;
        }
    }
}

size_t nomos_bred_to_string(const nomos_bred_t* ed, char* out_buf, size_t out_cap) {
    if (ed == NULL || out_buf == NULL || out_cap == 0U) {
        return 0U;
    }
    size_t pos = 0U;
    for (uint32_t i = 0U; i < ed->line_count; ++i) {
        uint16_t ll = ed->line_lens[i];
        for (uint16_t j = 0U; j < ll && pos + 1U < out_cap; ++j) {
            out_buf[pos++] = ed->lines[i][j];
        }
        if (i + 1U < ed->line_count && pos + 1U < out_cap) {
            out_buf[pos++] = '\n';
        }
    }
    out_buf[pos] = '\0';
    return pos;
}

static bool br_raw_ins_char(nomos_bred_t* ed, uint32_t ln, uint32_t col, char ch) {
    if (ln >= ed->line_count || col > ed->line_lens[ln] || ed->line_lens[ln] + 1U >= NOMOS_BRED_LINE_CAP) {
        return false;
    }
    uint16_t ll = ed->line_lens[ln];
    for (uint16_t i = ll; i > (uint16_t)col; --i) {
        ed->lines[ln][i] = ed->lines[ln][i - 1U];
    }
    ed->lines[ln][col]     = ch;
    ed->lines[ln][ll + 1U] = '\0';
    ed->line_lens[ln]      = (uint16_t)(ll + 1U);
    ed->cursor_line        = ln;
    ed->cursor_col         = col + 1U;
    ed->goal_col           = ed->cursor_col;
    ed->dirty              = true;
    ed->revision++;
    br_keep_cursor_visible(ed);
    return true;
}

static bool br_raw_del_char(nomos_bred_t* ed, uint32_t ln, uint32_t col, char* removed_out) {
    if (ln >= ed->line_count || col >= ed->line_lens[ln]) {
        return false;
    }
    uint16_t ll = ed->line_lens[ln];
    if (removed_out != NULL) {
        *removed_out = ed->lines[ln][col];
    }
    for (uint16_t i = (uint16_t)col; i + 1U < ll; ++i) {
        ed->lines[ln][i] = ed->lines[ln][i + 1U];
    }
    ed->lines[ln][ll - 1U] = '\0';
    ed->line_lens[ln]      = (uint16_t)(ll - 1U);
    ed->cursor_line        = ln;
    ed->cursor_col         = col;
    ed->goal_col           = col;
    ed->dirty              = true;
    ed->revision++;
    br_keep_cursor_visible(ed);
    return true;
}

static bool br_raw_split_line(nomos_bred_t* ed, uint32_t ln, uint32_t col) {
    if (ln >= ed->line_count || col > ed->line_lens[ln] || ed->line_count >= NOMOS_BRED_MAX_LINES) {
        return false;
    }
    for (uint32_t i = ed->line_count; i > ln + 1U; --i) {
        br_copy(ed->lines[i], ed->lines[i - 1U], NOMOS_BRED_LINE_CAP);
        ed->line_lens[i] = ed->line_lens[i - 1U];
    }
    uint16_t tail_len = (uint16_t)(ed->line_lens[ln] - (uint16_t)col);
    if (tail_len > 0U) {
        br_copy(ed->lines[ln + 1U], ed->lines[ln] + col, tail_len);
    }
    ed->lines[ln + 1U][tail_len] = '\0';
    ed->line_lens[ln + 1U]       = tail_len;
    ed->lines[ln][col]           = '\0';
    ed->line_lens[ln]            = (uint16_t)col;
    ed->line_count++;
    ed->cursor_line = ln + 1U;
    ed->cursor_col  = 0U;
    ed->goal_col    = 0U;
    ed->dirty       = true;
    ed->revision++;
    br_keep_cursor_visible(ed);
    return true;
}

static bool br_raw_join_prev(nomos_bred_t* ed, uint32_t ln, uint32_t* join_col_out) {
    if (ln == 0U || ln >= ed->line_count) {
        return false;
    }
    uint16_t prev_len = ed->line_lens[ln - 1U];
    uint16_t cur_len  = ed->line_lens[ln];
    if ((uint32_t)prev_len + (uint32_t)cur_len >= NOMOS_BRED_LINE_CAP) {
        return false;
    }
    if (cur_len > 0U) {
        br_copy(ed->lines[ln - 1U] + prev_len, ed->lines[ln], cur_len);
    }
    ed->lines[ln - 1U][prev_len + cur_len] = '\0';
    ed->line_lens[ln - 1U]                 = (uint16_t)(prev_len + cur_len);
    for (uint32_t i = ln; i + 1U < ed->line_count; ++i) {
        br_copy(ed->lines[i], ed->lines[i + 1U], NOMOS_BRED_LINE_CAP);
        ed->line_lens[i] = ed->line_lens[i + 1U];
    }
    ed->line_count--;
    ed->lines[ed->line_count][0]  = '\0';
    ed->line_lens[ed->line_count] = 0U;
    ed->cursor_line               = ln - 1U;
    ed->cursor_col                = prev_len;
    ed->goal_col                  = prev_len;
    ed->dirty                     = true;
    ed->revision++;
    if (join_col_out != NULL) {
        *join_col_out = prev_len;
    }
    br_keep_cursor_visible(ed);
    return true;
}

bool nomos_bred_insert_char(nomos_bred_t* ed, char ch) {
    if (ed == NULL) {
        return false;
    }
    if (ch == '\t') {
        bool a = nomos_bred_insert_char(ed, ' ');
        bool b = nomos_bred_insert_char(ed, ' ');
        return a || b;
    }
    if (ch == '\n') {
        uint32_t prev_ln = ed->cursor_line;
        uint32_t col     = ed->cursor_col;
        /* Compute smart indentation from leading spaces + trailing `{` or `(` */
        uint32_t indent = 0U;
        while (indent < col && ed->lines[prev_ln][indent] == ' ') {
            indent++;
        }
        if (col > 0U && (ed->lines[prev_ln][col - 1U] == '{' || ed->lines[prev_ln][col - 1U] == '(')) {
            indent += 2U;
        }
        if (indent > 24U) {
            indent = 24U;
        }
        if (!br_raw_split_line(ed, prev_ln, col)) {
            return false;
        }
        br_record_undo(ed, NOMOS_BRED_OP_SPLIT_LINE, prev_ln, col, '\n');
        for (uint32_t s = 0U; s < indent; ++s) {
            if (br_raw_ins_char(ed, ed->cursor_line, ed->cursor_col, ' ')) {
                br_record_undo(ed, NOMOS_BRED_OP_INS_CHAR, ed->cursor_line, ed->cursor_col - 1U, ' ');
            }
        }
        return true;
    }
    if ((uint8_t)ch < 0x20U || (uint8_t)ch > 0x7EU) {
        return false;
    }
    uint32_t ln  = ed->cursor_line;
    uint32_t col = ed->cursor_col;
    if (!br_raw_ins_char(ed, ln, col, ch)) {
        return false;
    }
    br_record_undo(ed, NOMOS_BRED_OP_INS_CHAR, ln, col, ch);
    return true;
}

bool nomos_bred_backspace(nomos_bred_t* ed) {
    if (ed == NULL) {
        return false;
    }
    if (ed->cursor_col > 0U) {
        uint32_t ln  = ed->cursor_line;
        uint32_t col = ed->cursor_col - 1U;
        char     rem = '\0';
        if (!br_raw_del_char(ed, ln, col, &rem)) {
            return false;
        }
        br_record_undo(ed, NOMOS_BRED_OP_DEL_CHAR, ln, col, rem);
        return true;
    }
    if (ed->cursor_line > 0U) {
        uint32_t join_ln  = ed->cursor_line;
        uint32_t join_col = 0U;
        if (!br_raw_join_prev(ed, join_ln, &join_col)) {
            return false;
        }
        br_record_undo(ed, NOMOS_BRED_OP_JOIN_LINE, join_ln - 1U, join_col, '\n');
        return true;
    }
    return false;
}

bool nomos_bred_delete_forward(nomos_bred_t* ed) {
    if (ed == NULL) {
        return false;
    }
    if (ed->cursor_col < ed->line_lens[ed->cursor_line]) {
        uint32_t ln  = ed->cursor_line;
        uint32_t col = ed->cursor_col;
        char     rem = '\0';
        if (!br_raw_del_char(ed, ln, col, &rem)) {
            return false;
        }
        br_record_undo(ed, NOMOS_BRED_OP_DEL_CHAR, ln, col, rem);
        return true;
    }
    if (ed->cursor_line + 1U < ed->line_count) {
        uint32_t join_col = 0U;
        if (!br_raw_join_prev(ed, ed->cursor_line + 1U, &join_col)) {
            return false;
        }
        br_record_undo(ed, NOMOS_BRED_OP_JOIN_LINE, ed->cursor_line, join_col, '\n');
        return true;
    }
    return false;
}

bool nomos_bred_kill_line(nomos_bred_t* ed) {
    if (ed == NULL) {
        return false;
    }
    if (ed->cursor_col == ed->line_lens[ed->cursor_line]) {
        return nomos_bred_delete_forward(ed);
    }
    bool any = false;
    while (ed->cursor_col < ed->line_lens[ed->cursor_line]) {
        if (!nomos_bred_delete_forward(ed)) {
            break;
        }
        any = true;
    }
    return any;
}

void nomos_bred_set_cursor(nomos_bred_t* ed, uint32_t line, uint32_t col) {
    if (ed == NULL || ed->line_count == 0U) {
        return;
    }
    if (line >= ed->line_count) {
        line = ed->line_count - 1U;
    }
    if (col > ed->line_lens[line]) {
        col = ed->line_lens[line];
    }
    ed->cursor_line = line;
    ed->cursor_col  = col;
    ed->goal_col    = col;
    br_keep_cursor_visible(ed);
}

void nomos_bred_move_cursor(nomos_bred_t* ed, int32_t dline, int32_t dcol) {
    if (ed == NULL || ed->line_count == 0U) {
        return;
    }
    if (dcol < 0) {
        int32_t steps = -dcol;
        while (steps-- > 0) {
            if (ed->cursor_col > 0U) {
                ed->cursor_col--;
            } else if (ed->cursor_line > 0U) {
                ed->cursor_line--;
                ed->cursor_col = ed->line_lens[ed->cursor_line];
            }
        }
        ed->goal_col = ed->cursor_col;
    } else if (dcol > 0) {
        int32_t steps = dcol;
        while (steps-- > 0) {
            if (ed->cursor_col < ed->line_lens[ed->cursor_line]) {
                ed->cursor_col++;
            } else if (ed->cursor_line + 1U < ed->line_count) {
                ed->cursor_line++;
                ed->cursor_col = 0U;
            }
        }
        ed->goal_col = ed->cursor_col;
    }

    if (dline != 0) {
        int32_t nl = (int32_t)ed->cursor_line + dline;
        if (nl < 0) {
            nl = 0;
        }
        if ((uint32_t)nl >= ed->line_count) {
            nl = (int32_t)ed->line_count - 1;
        }
        ed->cursor_line = (uint32_t)nl;
        ed->cursor_col =
            ed->goal_col <= ed->line_lens[ed->cursor_line] ? ed->goal_col : ed->line_lens[ed->cursor_line];
    }
    br_keep_cursor_visible(ed);
}

void nomos_bred_move_bol(nomos_bred_t* ed) {
    if (ed != NULL) {
        ed->cursor_col = 0U;
        ed->goal_col   = 0U;
    }
}

void nomos_bred_move_eol(nomos_bred_t* ed) {
    if (ed != NULL) {
        ed->cursor_col = ed->line_lens[ed->cursor_line];
        ed->goal_col   = ed->cursor_col;
    }
}

bool nomos_bred_undo(nomos_bred_t* ed) {
    if (ed == NULL || ed->undo_cursor == 0U) {
        return false;
    }
    nomos_bred_undo_op_t op = ed->undo_ops[--ed->undo_cursor];
    switch ((nomos_bred_op_kind_t)op.kind) {
    case NOMOS_BRED_OP_INS_CHAR:
        return br_raw_del_char(ed, op.line, op.col, NULL);
    case NOMOS_BRED_OP_DEL_CHAR:
        return br_raw_ins_char(ed, op.line, op.col, op.ch);
    case NOMOS_BRED_OP_SPLIT_LINE:
        return br_raw_join_prev(ed, (uint32_t)op.line + 1U, NULL);
    case NOMOS_BRED_OP_JOIN_LINE:
        return br_raw_split_line(ed, op.line, op.col);
    default:
        return false;
    }
}

bool nomos_bred_redo(nomos_bred_t* ed) {
    if (ed == NULL || ed->undo_cursor >= ed->undo_len) {
        return false;
    }
    nomos_bred_undo_op_t op = ed->undo_ops[ed->undo_cursor++];
    switch ((nomos_bred_op_kind_t)op.kind) {
    case NOMOS_BRED_OP_INS_CHAR:
        return br_raw_ins_char(ed, op.line, op.col, op.ch);
    case NOMOS_BRED_OP_DEL_CHAR:
        return br_raw_del_char(ed, op.line, op.col, NULL);
    case NOMOS_BRED_OP_SPLIT_LINE:
        return br_raw_split_line(ed, op.line, op.col);
    case NOMOS_BRED_OP_JOIN_LINE:
        return br_raw_join_prev(ed, (uint32_t)op.line + 1U, NULL);
    default:
        return false;
    }
}

bool nomos_bred_handle_key(nomos_bred_t* ed, char key_code) {
    if (ed == NULL) {
        return false;
    }
    uint8_t kc = (uint8_t)key_code;
    if (kc == (uint8_t)'\b') {
        return nomos_bred_backspace(ed);
    }
    if (kc == (uint8_t)NOMOS_KEY_DEL_FWD || kc == 0x04U /* Ctrl+D */) {
        return nomos_bred_delete_forward(ed);
    }
    if (kc == (uint8_t)'\n' || kc == (uint8_t)'\t') {
        return nomos_bred_insert_char(ed, key_code);
    }
    if (kc == (uint8_t)NOMOS_KEY_UP || kc == 0x10U /* Ctrl+P */) {
        nomos_bred_move_cursor(ed, -1, 0);
        return true;
    }
    if (kc == (uint8_t)NOMOS_KEY_DOWN || kc == 0x0EU /* Ctrl+N */) {
        nomos_bred_move_cursor(ed, 1, 0);
        return true;
    }
    if (kc == (uint8_t)NOMOS_KEY_LEFT || kc == 0x02U /* Ctrl+B */) {
        nomos_bred_move_cursor(ed, 0, -1);
        return true;
    }
    if (kc == (uint8_t)NOMOS_KEY_RIGHT || kc == 0x06U /* Ctrl+F */) {
        nomos_bred_move_cursor(ed, 0, 1);
        return true;
    }
    if (kc == (uint8_t)NOMOS_KEY_HOME || kc == 0x01U /* Ctrl+A */) {
        nomos_bred_move_bol(ed);
        return true;
    }
    if (kc == (uint8_t)NOMOS_KEY_END || kc == 0x05U /* Ctrl+E */) {
        nomos_bred_move_eol(ed);
        return true;
    }
    if (kc == 0x0BU /* Ctrl+K */) {
        return nomos_bred_kill_line(ed);
    }
    if (kc == 0x1AU /* Ctrl+Z */) {
        return nomos_bred_undo(ed);
    }
    if (kc == 0x19U /* Ctrl+Y */) {
        return nomos_bred_redo(ed);
    }
    if (kc >= 0x20U && kc <= 0x7EU) {
        return nomos_bred_insert_char(ed, key_code);
    }
    return false;
}

nomos_status_t nomos_bred_build_dron(const nomos_bred_t* ed, void* arena_16k, uint32_t* bytes_out) {
    if (ed == NULL || arena_16k == NULL) {
        return NOMOS_ERR_NULL;
    }
    ndron_builder_t b;
    if (ndron_builder_init(&b, arena_16k, NDRON_ARENA_QUANTUM) != NDRON_OK) {
        return NOMOS_ERR_NO_MEMORY;
    }
    uint32_t root = 0U;
    uint32_t map  = 0U;
    uint32_t kv   = 0U;
    ndron_alloc_slots(&b, 1U, &root);
    ndron_set_tagged(&b, root, "TextBuffer", 10U, &map);
    ndron_set_map(&b, map, 6U, &kv);

    /* :name */
    ndron_set_sym_kind(&b, kv + 0U, NDRON_KEYWORD, "name", 4U);
    ndron_set_bytes_kind(&b, kv + 16U, NDRON_STRING, ed->name, (uint32_t)br_strlen(ed->name));

    /* :lang */
    const char* lang_s = (ed->lang == NOMOS_BRED_LANG_SCHEME) ? "scheme" : "c23";
    ndron_set_sym_kind(&b, kv + 32U, NDRON_KEYWORD, "lang", 4U);
    ndron_set_bytes_kind(&b, kv + 48U, NDRON_STRING, lang_s, (uint32_t)br_strlen(lang_s));

    /* :revision */
    ndron_set_sym_kind(&b, kv + 64U, NDRON_KEYWORD, "revision", 8U);
    ndron_set_int(&b, kv + 80U, (int64_t)ed->revision);

    /* :cursor (line col) */
    uint32_t cur_list = 0U;
    ndron_set_sym_kind(&b, kv + 96U, NDRON_KEYWORD, "cursor", 6U);
    ndron_set_list(&b, kv + 112U, 2U, &cur_list);
    ndron_set_int(&b, cur_list + 0U, (int64_t)ed->cursor_line);
    ndron_set_int(&b, cur_list + 16U, (int64_t)ed->cursor_col);

    /* :scroll */
    ndron_set_sym_kind(&b, kv + 128U, NDRON_KEYWORD, "scroll", 6U);
    ndron_set_int(&b, kv + 144U, (int64_t)ed->scroll_top);

    /* :lines ("..." ...) */
    uint32_t ln_list = 0U;
    ndron_set_sym_kind(&b, kv + 160U, NDRON_KEYWORD, "lines", 5U);
    ndron_set_list(&b, kv + 176U, ed->line_count, &ln_list);
    for (uint32_t i = 0U; i < ed->line_count; ++i) {
        ndron_set_bytes_kind(&b, ln_list + i * 16U, NDRON_STRING, ed->lines[i], ed->line_lens[i]);
    }

    if (ndron_builder_finish(&b, root, NULL, bytes_out) != NDRON_OK) {
        return NOMOS_ERR_INVALID_DRON;
    }
    return NOMOS_OK;
}

nomos_status_t nomos_bred_load_dron(nomos_bred_t* ed, const void* arena_16k, size_t arena_cap) {
    if (ed == NULL || arena_16k == NULL) {
        return NOMOS_ERR_NULL;
    }
    if (ndron_validate(arena_16k, arena_cap) != NDRON_OK) {
        return NOMOS_ERR_INVALID_DRON;
    }
    const ndron_val_t* root = ndron_root(arena_16k);
    if (root == NULL || root->kind != (uint8_t)NDRON_TAGGED) {
        return NOMOS_ERR_INVALID_DRON;
    }
    const ndron_val_t* bmap    = ndron_tagged_inner(root);
    const ndron_val_t* name_v  = ndron_map_get_kw(arena_16k, bmap, ":name");
    const ndron_val_t* lang_v  = ndron_map_get_kw(arena_16k, bmap, ":lang");
    const ndron_val_t* lines_v = ndron_map_get_kw(arena_16k, bmap, ":lines");
    const ndron_val_t* cur_v   = ndron_map_get_kw(arena_16k, bmap, ":cursor");
    if (lines_v == NULL || lines_v->kind != (uint8_t)NDRON_LIST) {
        return NOMOS_ERR_INVALID_DRON;
    }

    nomos_bred_lang_t lang = NOMOS_BRED_LANG_C23;
    if (lang_v != NULL && lang_v->kind == (uint8_t)NDRON_STRING) {
        uint32_t       llen = 0U;
        const uint8_t* lptr = ndron_bytes_ptr(lang_v, &llen);
        if (llen == 6U && lptr[0] == 's' && lptr[1] == 'c') {
            lang = NOMOS_BRED_LANG_SCHEME;
        }
    }
    char nm[32] = "restored.c";
    if (name_v != NULL && name_v->kind == (uint8_t)NDRON_STRING) {
        uint32_t       nlen = 0U;
        const uint8_t* nptr = ndron_bytes_ptr(name_v, &nlen);
        br_strlcpy(nm, sizeof(nm), (const char*)nptr, nlen);
    }
    nomos_bred_init(ed, nm, lang);

    uint32_t cnt = lines_v->sym_or_len;
    if (cnt == 0U) {
        cnt = 1U;
    }
    if (cnt > NOMOS_BRED_MAX_LINES) {
        cnt = NOMOS_BRED_MAX_LINES;
    }
    ed->line_count = cnt;
    for (uint32_t i = 0U; i < lines_v->sym_or_len && i < NOMOS_BRED_MAX_LINES; ++i) {
        const ndron_val_t* lv   = ndron_list_get(lines_v, i);
        uint32_t           slen = 0U;
        const uint8_t*     sptr = ndron_bytes_ptr(lv, &slen);
        br_strlcpy(ed->lines[i], NOMOS_BRED_LINE_CAP, (const char*)sptr, slen);
        ed->line_lens[i] = (uint16_t)br_strlen(ed->lines[i]);
    }
    if (cur_v != NULL && cur_v->kind == (uint8_t)NDRON_LIST && cur_v->sym_or_len >= 2U) {
        nomos_bred_set_cursor(
            ed, (uint32_t)ndron_list_get(cur_v, 0U)->as.i64, (uint32_t)ndron_list_get(cur_v, 1U)->as.i64);
    }
    return NOMOS_OK;
}

nomos_status_t nomos_bred_publish_slot(const nomos_bred_t* ed,
                                       nomos_kernel_t*     kernel,
                                       uint32_t            owner_pid,
                                       nomos_cap_t         slot_write_cap,
                                       uint64_t*           gen_out) {
    void*          stage_mem = NULL;
    nomos_status_t st        = nomos_sys_slot_staging_ptr(kernel, owner_pid, slot_write_cap, &stage_mem);
    if (st != NOMOS_OK) {
        return st;
    }
    st = nomos_bred_build_dron(ed, stage_mem, NULL);
    if (st != NOMOS_OK) {
        return st;
    }
    return nomos_sys_slot_publish(kernel, owner_pid, slot_write_cap, gen_out);
}
