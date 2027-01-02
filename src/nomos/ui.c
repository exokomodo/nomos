#include <nomos/ui.h>

static void ui_zero(void* dst, size_t n) {
    uint8_t* p = (uint8_t*)dst;
    for (size_t i = 0U; i < n; ++i) {
        p[i] = 0U;
    }
}

static size_t ui_strlen(const char* s) {
    size_t n = 0U;
    while (s != NULL && s[n] != '\0') {
        ++n;
    }
    return n;
}

static bool ui_streq(const char* a, const char* b) {
    if (a == NULL || b == NULL) {
        return false;
    }
    if (a[0] == ':') {
        ++a;
    }
    if (b[0] == ':') {
        ++b;
    }
    size_t i = 0U;
    while (a[i] != '\0' && b[i] != '\0') {
        if (a[i] != b[i]) {
            return false;
        }
        ++i;
    }
    return a[i] == b[i];
}

static void ui_strlcpy(char* dst, size_t cap, const char* src, size_t len) {
    if (cap == 0U) {
        return;
    }
    if (src == NULL) {
        dst[0] = '\0';
        return;
    }
    size_t n = len < (cap - 1U) ? len : (cap - 1U);
    for (size_t i = 0U; i < n; ++i) {
        dst[i] = src[i];
    }
    dst[n] = '\0';
}

static size_t ui_fmt_i64(char* dst, size_t cap, int64_t val) {
    if (cap < 2U) {
        return 0U;
    }
    size_t   out = 0U;
    uint64_t mag = 0ULL;
    if (val < 0) {
        dst[out++] = '-';
        mag        = (uint64_t)(-(val + 1)) + 1ULL;
    } else {
        mag = (uint64_t)val;
    }
    char   rev[24];
    size_t rn = 0U;
    if (mag == 0ULL) {
        rev[rn++] = '0';
    } else {
        while (mag > 0ULL && rn < sizeof(rev)) {
            rev[rn++] = (char)('0' + (mag % 10ULL));
            mag /= 10ULL;
        }
    }
    while (rn > 0U && out + 1U < cap) {
        dst[out++] = rev[--rn];
    }
    dst[out] = '\0';
    return out;
}

/* ---------------- Anti-Aliased Vector Typography & Cursor Primitives ---------------- */

void nomos_fb_draw_char(uint32_t* fb, uint32_t fb_w, uint32_t fb_h, int32_t x, int32_t y, char c, uint32_t fg_rgba) {
    nomos_vecfont_draw_char(fb, fb_w, fb_h, x, y, c, fg_rgba, 1);
}

static void nomos_fb_draw_char_clipped_s(uint32_t*                fb,
                                         uint32_t                 fb_w,
                                         uint32_t                 fb_h,
                                         const nomos_clip_rect_t* clip,
                                         int32_t                  x,
                                         int32_t                  y,
                                         char                     c,
                                         uint32_t                 fg_rgba,
                                         int32_t                  scale) {
    nomos_vecfont_draw_char_clipped(fb, fb_w, fb_h, clip, x, y, c, fg_rgba, scale);
}

static void nomos_fb_draw_text_clipped_s(uint32_t*                fb,
                                         uint32_t                 fb_w,
                                         uint32_t                 fb_h,
                                         const nomos_clip_rect_t* clip,
                                         int32_t                  x,
                                         int32_t                  y,
                                         int32_t                  max_w,
                                         const char*              text,
                                         uint32_t                 fg_rgba,
                                         int32_t                  scale) {
    nomos_vecfont_draw_text_clipped(fb, fb_w, fb_h, clip, x, y, max_w, text, fg_rgba, scale);
}

static void nomos_fb_draw_text_scaled(uint32_t*   fb,
                                      uint32_t    fb_w,
                                      uint32_t    fb_h,
                                      int32_t     x,
                                      int32_t     y,
                                      int32_t     max_w,
                                      const char* text,
                                      uint32_t    fg_rgba,
                                      int32_t     scale) {
    nomos_vecfont_draw_text(fb, fb_w, fb_h, x, y, max_w, text, fg_rgba, scale);
}

void nomos_fb_draw_text(uint32_t*   fb,
                        uint32_t    fb_w,
                        uint32_t    fb_h,
                        int32_t     x,
                        int32_t     y,
                        int32_t     max_w,
                        const char* text,
                        uint32_t    fg_rgba) {
    nomos_fb_draw_text_scaled(fb, fb_w, fb_h, x, y, max_w, text, fg_rgba, 1);
}

/* 12x18 arrow cursor mask (1 = dark border, 2 = bright interior) */
static const uint8_t CURSOR_SPRITE[18][12] = {
    {1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
    {1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0},
    {1, 2, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0},
    {1, 2, 2, 1, 0, 0, 0, 0, 0, 0, 0, 0},
    {1, 2, 2, 2, 1, 0, 0, 0, 0, 0, 0, 0},
    {1, 2, 2, 2, 2, 1, 0, 0, 0, 0, 0, 0},
    {1, 2, 2, 2, 2, 2, 1, 0, 0, 0, 0, 0},
    {1, 2, 2, 2, 2, 2, 2, 1, 0, 0, 0, 0},
    {1, 2, 2, 2, 2, 2, 2, 2, 1, 0, 0, 0},
    {1, 2, 2, 2, 2, 2, 2, 2, 2, 1, 0, 0},
    {1, 2, 2, 2, 2, 2, 2, 2, 2, 2, 1, 0},
    {1, 2, 2, 2, 2, 2, 1, 1, 1, 1, 1, 1},
    {1, 2, 2, 1, 2, 2, 1, 0, 0, 0, 0, 0},
    {1, 2, 1, 0, 1, 2, 2, 1, 0, 0, 0, 0},
    {1, 1, 0, 0, 1, 2, 2, 1, 0, 0, 0, 0},
    {1, 0, 0, 0, 0, 1, 2, 2, 1, 0, 0, 0},
    {0, 0, 0, 0, 0, 1, 2, 2, 1, 0, 0, 0},
    {0, 0, 0, 0, 0, 0, 1, 1, 0, 0, 0, 0},
};

static void nomos_fb_draw_cursor_scaled(
    uint32_t* fb, uint32_t fb_w, uint32_t fb_h, int32_t cx, int32_t cy, bool pressed, int32_t scale) {
    if (fb == NULL || scale <= 0) {
        return;
    }
    uint32_t fill = pressed ? 0xFF4C8DFFU : 0xFFFFFFFFU;
    for (int32_t r = 0; r < 18; ++r) {
        for (int32_t c = 0; c < 12; ++c) {
            uint8_t px_kind = CURSOR_SPRITE[r][c];
            if (px_kind == 0U) {
                continue;
            }
            uint32_t color = (px_kind == 1U) ? 0xFF0A0D12U : fill;
            for (int32_t sy = 0; sy < scale; ++sy) {
                int32_t py = cy + r * scale + sy;
                if (py < 0 || py >= (int32_t)fb_h) {
                    continue;
                }
                for (int32_t sx = 0; sx < scale; ++sx) {
                    int32_t px = cx + c * scale + sx;
                    if (px >= 0 && px < (int32_t)fb_w) {
                        fb[(uint32_t)py * fb_w + (uint32_t)px] = color;
                    }
                }
            }
        }
    }
}

void nomos_fb_draw_cursor(uint32_t* fb, uint32_t fb_w, uint32_t fb_h, int32_t cx, int32_t cy, bool pressed) {
    nomos_fb_draw_cursor_scaled(fb, fb_w, fb_h, cx, cy, pressed, 1);
}

bool nomos_spirv_verify(const uint32_t* words, size_t word_count) {
    /* SPIR-V header is 5 words: Magic, Version, Generator, Bound, Schema(0) */
    if (words == NULL || word_count < 6U) {
        return false;
    }
    if (words[0] != NOMOS_SPIRV_MAGIC) {
        return false;
    }
    uint32_t ver = words[1];
    /* Accept SPIR-V 1.0 (0x00010000) through 1.6 (0x00010600) */
    if (ver < 0x00010000U || ver > 0x00010600U) {
        return false;
    }
    if (words[3] == 0U || words[3] > 65536U || words[4] != 0U) {
        return false;
    }
    bool   saw_memory_model = false;
    bool   saw_entry_point  = false;
    size_t pc               = 5U;
    while (pc < word_count) {
        uint32_t w0 = words[pc];
        uint16_t wc = (uint16_t)(w0 >> 16U);
        uint16_t op = (uint16_t)(w0 & 0xFFFFU);
        if (wc == 0U || pc + wc > word_count) {
            return false;
        }
        if (op == 14U /* OpMemoryModel */) {
            saw_memory_model = true;
        } else if (op == 15U /* OpEntryPoint */) {
            saw_entry_point = true;
        }
        pc += wc;
    }
    return pc == word_count && saw_memory_model && saw_entry_point;
}

nomos_ui_theme_t nomos_ui_get_theme(nomos_theme_id_t preset) {
    switch (preset) {
    case NOMOS_THEME_PAPER:
        return (nomos_ui_theme_t){
            .desktop_bg = 0xFFD6CFC2U,
            .win_bg     = 0xFFF4EFE6U,
            .win_border = 0xFF8C8273U,
            .header_bg  = 0xFFE0D6C3U,
            .widget_bg  = 0xFFE7DFD0U,
            .accent     = 0xFFC85A32U,
            .text_fg    = 0xFF221F1BU,
        };
    case NOMOS_THEME_HIGH_CONTRAST:
        return (nomos_ui_theme_t){
            .desktop_bg = 0xFF000000U,
            .win_bg     = 0xFF0A0A0AU,
            .win_border = 0xFFFFFFFFU,
            .header_bg  = 0xFF1F1F1FU,
            .widget_bg  = 0xFF141414U,
            .accent     = 0xFF00FFCCU,
            .text_fg    = 0xFFFFFFFFU,
        };
    case NOMOS_THEME_MIDNIGHT:
    default:
        return (nomos_ui_theme_t){
            .desktop_bg = 0xFF12161FU,
            .win_bg     = 0xFF1B212EU,
            .win_border = 0xFF364156U,
            .header_bg  = 0xFF252D3FU,
            .widget_bg  = 0xFF2A3449U,
            .accent     = 0xFF4C8DFFU,
            .text_fg    = 0xFFE8ECF4U,
        };
    }
}

void nomos_ui_client_init(nomos_ui_client_t* ui,
                          nomos_kernel_t*    k,
                          uint32_t           app_pid,
                          nomos_cap_t        slot_write_cap,
                          nomos_cap_t        intent_recv_ep) {
    if (ui == NULL) {
        return;
    }
    ui_zero(ui, sizeof(*ui));
    ui->kernel         = k;
    ui->app_pid        = app_pid;
    ui->slot_write_cap = slot_write_cap;
    ui->intent_recv_ep = intent_recv_ep;
    ui->scale          = 1;
}

void nomos_ui_set_scale(nomos_ui_client_t* ui, int32_t scale) {
    if (ui != NULL) {
        ui->scale = (scale >= 2) ? 2 : 1;
    }
}

void nomos_ui_begin(nomos_ui_client_t* ui, const char* window_title, int32_t x, int32_t y, int32_t w, int32_t h) {
    int32_t s           = ui->scale >= 2 ? 2 : 1;
    ui->window_title    = window_title != NULL ? window_title : "Window";
    ui->win_x           = x;
    ui->win_y           = y;
    ui->win_w           = w;
    ui->win_h           = h;
    ui->layout_cursor_y = y + 30 * s; /* 24*s header + 6*s top padding */
    ui->widget_count    = 0U;
    ui->intent_count    = 0U;

    /* Drain incoming `^UiIntent` messages from user input or authorized AI agents */
    if (ui->intent_recv_ep != NOMOS_CAP_INVALID) {
        nomos_ipc_msg_t msg;
        while (ui->intent_count < NOMOS_UI_MAX_INTENTS &&
               nomos_sys_chan_recv(ui->kernel, ui->app_pid, ui->intent_recv_ep, &msg) == NOMOS_OK) {
            if (ndron_validate(msg.arena_ro_ptr, NDRON_ARENA_QUANTUM) == NDRON_OK) {
                const ndron_val_t* root = ndron_root(msg.arena_ro_ptr);
                const ndron_val_t* imap =
                    (root != NULL && root->kind == (uint8_t)NDRON_TAGGED) ? ndron_tagged_inner(root) : root;
                const ndron_val_t* tv = ndron_map_get_kw(msg.arena_ro_ptr, imap, ":target");
                const ndron_val_t* ov = ndron_map_get_kw(msg.arena_ro_ptr, imap, ":op");
                const ndron_val_t* vv = ndron_map_get_kw(msg.arena_ro_ptr, imap, ":value");
                if (tv != NULL && ov != NULL &&
                    (tv->kind == (uint8_t)NDRON_KEYWORD || tv->kind == (uint8_t)NDRON_SYMBOL) &&
                    (ov->kind == (uint8_t)NDRON_KEYWORD || ov->kind == (uint8_t)NDRON_SYMBOL)) {
                    uint32_t                   tlen = 0U;
                    uint32_t                   olen = 0U;
                    const char*                tstr = ndron_sym_lookup(msg.arena_ro_ptr, tv->sym_or_len, &tlen);
                    const char*                ostr = ndron_sym_lookup(msg.arena_ro_ptr, ov->sym_or_len, &olen);
                    nomos_ui_pending_intent_t* pi   = &ui->intents[ui->intent_count++];
                    pi->valid                       = true;
                    ui_strlcpy(pi->target_kw, sizeof(pi->target_kw), tstr, tlen);
                    ui_strlcpy(pi->op, sizeof(pi->op), ostr, olen);
                    pi->value = (vv != NULL && vv->kind == (uint8_t)NDRON_INT64) ? vv->as.i64 : 0;
                }
            }
            (void)nomos_sys_cap_drop(ui->kernel, ui->app_pid, msg.arena_cap);
        }
    }
}

static void init_widget_strings(nomos_ui_widget_spec_t* w, const char* id_kw, const char* label) {
    const char* raw_id = (id_kw != NULL && id_kw[0] == ':') ? (id_kw + 1U) : (id_kw != NULL ? id_kw : "w");
    ui_strlcpy(w->id_buf, sizeof(w->id_buf), raw_id, ui_strlen(raw_id));
    w->id_kw = w->id_buf;
    ui_strlcpy(w->label_buf, sizeof(w->label_buf), label != NULL ? label : "", ui_strlen(label));
}

bool nomos_ui_button(nomos_ui_client_t* ui, const char* id_kw, const char* label) {
    bool triggered = false;
    for (uint32_t i = 0U; i < ui->intent_count; ++i) {
        if (ui->intents[i].valid && ui_streq(ui->intents[i].target_kw, id_kw) &&
            ui_streq(ui->intents[i].op, "invoke")) {
            triggered = true;
        }
    }
    if (ui->widget_count < NOMOS_UI_MAX_WIDGETS) {
        int32_t                 s = ui->scale >= 2 ? 2 : 1;
        nomos_ui_widget_spec_t* w = &ui->widgets[ui->widget_count++];
        ui_zero(w, sizeof(*w));
        w->role = "button";
        init_widget_strings(w, id_kw, label);
        w->val = triggered ? 1 : 0;
        w->x   = ui->win_x + 8 * s;
        w->y   = ui->layout_cursor_y;
        w->w   = ui->win_w - 16 * s;
        w->h   = 24 * s;
        ui->layout_cursor_y += 28 * s;
    }
    return triggered;
}

bool nomos_ui_button_row(nomos_ui_client_t* ui,
                         uint32_t           count,
                         const char* const* id_kws,
                         const char* const* labels,
                         int32_t*           clicked_idx_out) {
    if (clicked_idx_out != NULL) {
        *clicked_idx_out = -1;
    }
    if (ui == NULL || count == 0U || id_kws == NULL || labels == NULL) {
        return false;
    }
    int32_t s           = ui->scale >= 2 ? 2 : 1;
    bool    any_clicked = false;
    int32_t gap         = 6 * s;
    int32_t avail_w     = ui->win_w - 16 * s - gap * ((int32_t)count - 1);
    int32_t cell_w      = avail_w / (int32_t)count;
    int32_t row_y       = ui->layout_cursor_y;

    for (uint32_t c = 0U; c < count; ++c) {
        bool trig = false;
        for (uint32_t i = 0U; i < ui->intent_count; ++i) {
            if (ui->intents[i].valid && ui_streq(ui->intents[i].target_kw, id_kws[c]) &&
                ui_streq(ui->intents[i].op, "invoke")) {
                trig = true;
            }
        }
        if (trig && !any_clicked) {
            any_clicked = true;
            if (clicked_idx_out != NULL) {
                *clicked_idx_out = (int32_t)c;
            }
        }
        if (ui->widget_count < NOMOS_UI_MAX_WIDGETS) {
            nomos_ui_widget_spec_t* w = &ui->widgets[ui->widget_count++];
            ui_zero(w, sizeof(*w));
            w->role = "button";
            init_widget_strings(w, id_kws[c], labels[c]);
            w->val = trig ? 1 : 0;
            w->x   = ui->win_x + 8 * s + (int32_t)c * (cell_w + gap);
            w->y   = row_y;
            w->w   = cell_w;
            w->h   = 24 * s;
        }
    }
    ui->layout_cursor_y += 28 * s;
    return any_clicked;
}

bool nomos_ui_slider(nomos_ui_client_t* ui,
                     const char*        id_kw,
                     const char*        label,
                     int64_t*           val_inout,
                     int64_t            min_val,
                     int64_t            max_val) {
    bool changed = false;
    for (uint32_t i = 0U; i < ui->intent_count; ++i) {
        if (ui->intents[i].valid && ui_streq(ui->intents[i].target_kw, id_kw) &&
            ui_streq(ui->intents[i].op, "set-value")) {
            int64_t nv = ui->intents[i].value;
            if (nv < min_val) {
                nv = min_val;
            }
            if (nv > max_val) {
                nv = max_val;
            }
            if (*val_inout != nv) {
                *val_inout = nv;
                changed    = true;
            }
        }
    }
    if (ui->widget_count < NOMOS_UI_MAX_WIDGETS) {
        int32_t                 s = ui->scale >= 2 ? 2 : 1;
        nomos_ui_widget_spec_t* w = &ui->widgets[ui->widget_count++];
        ui_zero(w, sizeof(*w));
        w->role = "slider";
        init_widget_strings(w, id_kw, label);
        w->val     = *val_inout;
        w->min_val = min_val;
        w->max_val = max_val;
        w->x       = ui->win_x + 8 * s;
        w->y       = ui->layout_cursor_y;
        w->w       = ui->win_w - 16 * s;
        w->h       = 24 * s;
        ui->layout_cursor_y += 28 * s;
    }
    return changed;
}

void nomos_ui_label(nomos_ui_client_t* ui, const char* id_kw, const char* text, uint32_t fg_rgba) {
    if (ui != NULL && ui->widget_count < NOMOS_UI_MAX_WIDGETS) {
        int32_t                 s = ui->scale >= 2 ? 2 : 1;
        nomos_ui_widget_spec_t* w = &ui->widgets[ui->widget_count++];
        ui_zero(w, sizeof(*w));
        w->role = "label";
        init_widget_strings(w, id_kw, text);
        w->x        = ui->win_x + 8 * s;
        w->y        = ui->layout_cursor_y;
        w->w        = ui->win_w - 16 * s;
        w->h        = 17 * s;
        w->aux_rgba = fg_rgba;
        ui->layout_cursor_y += 22 * s;
    }
}

void nomos_ui_text_editor(nomos_ui_client_t* ui,
                          const char*        id_kw,
                          uint32_t           buffer_cap_slot_idx,
                          int64_t            cursor_line) {
    if (ui->widget_count < NOMOS_UI_MAX_WIDGETS) {
        int32_t                 s = ui->scale >= 2 ? 2 : 1;
        nomos_ui_widget_spec_t* w = &ui->widgets[ui->widget_count++];
        ui_zero(w, sizeof(*w));
        w->role = "text-editor";
        init_widget_strings(w, id_kw, "TextBuffer");
        w->val      = cursor_line;
        w->x        = ui->win_x + 8 * s;
        w->y        = ui->layout_cursor_y;
        w->w        = ui->win_w - 16 * s;
        w->h        = 64 * s;
        w->cap_slot = buffer_cap_slot_idx;
        w->has_cap  = true;
        ui->layout_cursor_y += 68 * s;
    }
}

bool nomos_ui_text_editor_ex(nomos_ui_client_t* ui,
                             const char*        id_kw,
                             uint32_t           buffer_cap_slot_idx,
                             int32_t            height_px,
                             uint32_t*          clicked_line_out,
                             uint32_t*          clicked_col_out) {
    bool clicked = false;
    for (uint32_t i = 0U; i < ui->intent_count; ++i) {
        if (ui->intents[i].valid && ui_streq(ui->intents[i].target_kw, id_kw) &&
            ui_streq(ui->intents[i].op, "set-cursor")) {
            uint64_t packed = (uint64_t)ui->intents[i].value;
            if (clicked_line_out != NULL) {
                *clicked_line_out = (uint32_t)(packed >> 16U);
            }
            if (clicked_col_out != NULL) {
                *clicked_col_out = (uint32_t)(packed & 0xFFFFULL);
            }
            clicked = true;
        }
    }
    if (ui->widget_count < NOMOS_UI_MAX_WIDGETS) {
        int32_t                 s = ui->scale >= 2 ? 2 : 1;
        int32_t                 h = height_px > 32 * s ? height_px : 120 * s;
        nomos_ui_widget_spec_t* w = &ui->widgets[ui->widget_count++];
        ui_zero(w, sizeof(*w));
        w->role = "text-editor";
        init_widget_strings(w, id_kw, "Bred ^TextBuffer");
        w->val      = 0;
        w->x        = ui->win_x + 8 * s;
        w->y        = ui->layout_cursor_y;
        w->w        = ui->win_w - 16 * s;
        w->h        = h;
        w->cap_slot = buffer_cap_slot_idx;
        w->has_cap  = true;
        ui->layout_cursor_y += h + 6 * s;
    }
    return clicked;
}

nomos_status_t nomos_ui_canvas_spirv(nomos_ui_client_t* ui,
                                     const char*        id_kw,
                                     int32_t            w_px,
                                     int32_t            h_px,
                                     const uint32_t*    spirv_words,
                                     size_t             spirv_word_count,
                                     uint32_t           clear_rgba) {
    if (spirv_words != NULL && !nomos_spirv_verify(spirv_words, spirv_word_count)) {
        return NOMOS_ERR_INVALID_DRON;
    }
    if (ui->widget_count < NOMOS_UI_MAX_WIDGETS) {
        int32_t                 s = ui->scale >= 2 ? 2 : 1;
        nomos_ui_widget_spec_t* w = &ui->widgets[ui->widget_count++];
        ui_zero(w, sizeof(*w));
        w->role = "canvas";
        init_widget_strings(w, id_kw, spirv_words != NULL ? "SPIR-V ^Canvas" : "2D ^Canvas");
        w->val      = (int64_t)spirv_word_count;
        w->x        = ui->win_x + 8 * s;
        w->y        = ui->layout_cursor_y;
        w->w        = w_px;
        w->h        = h_px;
        w->aux_rgba = clear_rgba;
        ui->layout_cursor_y += h_px + 8 * s;
    }
    return NOMOS_OK;
}

static void set_kv_kw(ndron_builder_t* b, uint32_t kv_base, uint32_t pair_idx, const char* kw) {
    uint32_t k_off = kv_base + pair_idx * 2U * (uint32_t)sizeof(ndron_val_t);
    ndron_set_sym_kind(b, k_off, NDRON_KEYWORD, kw, (uint32_t)ui_strlen(kw));
}

static uint32_t kv_val_off(uint32_t kv_base, uint32_t pair_idx) {
    return kv_base + (pair_idx * 2U + 1U) * (uint32_t)sizeof(ndron_val_t);
}

nomos_status_t nomos_ui_end(nomos_ui_client_t* ui, uint64_t* published_gen_out) {
    void*          stage_mem = NULL;
    nomos_status_t st        = nomos_sys_slot_staging_ptr(ui->kernel, ui->app_pid, ui->slot_write_cap, &stage_mem);
    if (st != NOMOS_OK) {
        return st;
    }

    ndron_builder_t b;
    if (ndron_builder_init(&b, stage_mem, NDRON_ARENA_QUANTUM) != NDRON_OK) {
        return NOMOS_ERR_NO_MEMORY;
    }
    uint32_t root_off = 0U;
    uint32_t map_off  = 0U;
    uint32_t kv_off   = 0U;
    ndron_alloc_slots(&b, 1U, &root_off);
    ndron_set_tagged(&b, root_off, "UiFrame", 7U, &map_off);
    ndron_set_map(&b, map_off, 3U, &kv_off);

    /* :title "..." */
    set_kv_kw(&b, kv_off, 0U, "title");
    ndron_set_bytes_kind(
        &b, kv_val_off(kv_off, 0U), NDRON_STRING, ui->window_title, (uint32_t)ui_strlen(ui->window_title));

    /* :bounds (x y w h) */
    set_kv_kw(&b, kv_off, 1U, "bounds");
    uint32_t b_elems = 0U;
    ndron_set_list(&b, kv_val_off(kv_off, 1U), 4U, &b_elems);
    ndron_set_int(&b, b_elems + 0U * 16U, ui->win_x);
    ndron_set_int(&b, b_elems + 1U * 16U, ui->win_y);
    ndron_set_int(&b, b_elems + 2U * 16U, ui->win_w);
    ndron_set_int(&b, b_elems + 3U * 16U, ui->win_h);

    /* :widgets (^Widget {...} ...) */
    set_kv_kw(&b, kv_off, 2U, "widgets");
    uint32_t w_elems = 0U;
    ndron_set_list(&b, kv_val_off(kv_off, 2U), ui->widget_count, &w_elems);

    for (uint32_t i = 0U; i < ui->widget_count; ++i) {
        const nomos_ui_widget_spec_t* ws     = &ui->widgets[i];
        uint32_t                      w_slot = w_elems + i * 16U;
        uint32_t                      w_map  = 0U;
        uint32_t                      w_kv   = 0U;
        uint32_t                      pairs  = ws->has_cap ? 7U : 6U;
        ndron_set_tagged(&b, w_slot, "Widget", 6U, &w_map);
        ndron_set_map(&b, w_map, pairs, &w_kv);

        set_kv_kw(&b, w_kv, 0U, "id");
        ndron_set_sym_kind(&b, kv_val_off(w_kv, 0U), NDRON_KEYWORD, ws->id_kw, (uint32_t)ui_strlen(ws->id_kw));

        set_kv_kw(&b, w_kv, 1U, "role");
        ndron_set_sym_kind(&b, kv_val_off(w_kv, 1U), NDRON_KEYWORD, ws->role, (uint32_t)ui_strlen(ws->role));

        set_kv_kw(&b, w_kv, 2U, "label");
        ndron_set_bytes_kind(
            &b, kv_val_off(w_kv, 2U), NDRON_STRING, ws->label_buf, (uint32_t)ui_strlen(ws->label_buf));

        set_kv_kw(&b, w_kv, 3U, "value");
        ndron_set_int(&b, kv_val_off(w_kv, 3U), ws->val);

        set_kv_kw(&b, w_kv, 4U, "range");
        uint32_t r_elems = 0U;
        ndron_set_list(&b, kv_val_off(w_kv, 4U), 3U, &r_elems);
        ndron_set_int(&b, r_elems + 0U, ws->min_val);
        ndron_set_int(&b, r_elems + 16U, ws->max_val);
        ndron_set_int(&b, r_elems + 32U, (int64_t)ws->aux_rgba);

        set_kv_kw(&b, w_kv, 5U, "bounds");
        uint32_t wb_elems = 0U;
        ndron_set_list(&b, kv_val_off(w_kv, 5U), 4U, &wb_elems);
        ndron_set_int(&b, wb_elems + 0U, ws->x);
        ndron_set_int(&b, wb_elems + 16U, ws->y);
        ndron_set_int(&b, wb_elems + 32U, ws->w);
        ndron_set_int(&b, wb_elems + 48U, ws->h);

        if (ws->has_cap) {
            set_kv_kw(&b, w_kv, 6U, "buffer");
            ndron_set_cap(&b, kv_val_off(w_kv, 6U), ws->cap_slot);
        }
    }

    if (ndron_builder_finish(&b, root_off, NULL, NULL) != NDRON_OK) {
        return NOMOS_ERR_INVALID_DRON;
    }
    return nomos_sys_slot_publish(ui->kernel, ui->app_pid, ui->slot_write_cap, published_gen_out);
}

/* ---------------- Compositor, Pointer Hit-Testing, & AI Agent Bus ---------------- */

enum {
    COMP_DRAG_NONE    = 0,
    COMP_DRAG_MOVE    = 1,
    COMP_DRAG_RESIZE  = 2,
    COMP_DRAG_SPLIT_V = 3,
    COMP_DRAG_SPLIT_H = 4,
};

void nomos_compositor_init(nomos_compositor_t* comp, nomos_kernel_t* k, uint32_t comp_pid) {
    if (comp == NULL) {
        return;
    }
    ui_zero(comp, sizeof(*comp));
    comp->kernel           = k;
    comp->comp_pid         = comp_pid;
    comp->desktop_scale    = 1;
    comp->split_x_permille = 580;
    comp->split_y_permille = 450;
}

void nomos_compositor_set_scale(nomos_compositor_t* comp, int32_t scale) {
    if (comp != NULL) {
        comp->desktop_scale = (scale >= 2) ? 2 : 1;
    }
}

void nomos_compositor_enable_wm(nomos_compositor_t* comp,
                                int32_t             screen_w,
                                int32_t             screen_h,
                                nomos_wm_mode_t     initial_mode) {
    if (comp == NULL) {
        return;
    }
    comp->wm_enabled       = true;
    comp->wm_mode          = initial_mode;
    comp->screen_w         = screen_w > 320 ? screen_w : 800;
    comp->screen_h         = screen_h > 200 ? screen_h : 600;
    comp->active_workspace = 0U;
    comp->split_x_permille = 580;
    comp->split_y_permille = 450;
}

static bool comp_win_on_active_ws(const nomos_compositor_t* comp, uint32_t slot) {
    if (slot == 0U || slot >= NOMOS_UI_MAX_WINDOWS || !comp->windows[slot].active) {
        return false;
    }
    if (!comp->wm_enabled) {
        return true;
    }
    uint8_t mask = comp->windows[slot].ws_mask != 0U ? comp->windows[slot].ws_mask : 0x0FU;
    return (mask & (uint8_t)(1U << (comp->active_workspace & 3U))) != 0U;
}

static uint32_t comp_collect_ws_windows(const nomos_compositor_t* comp, uint32_t out_slots[NOMOS_UI_MAX_WINDOWS]) {
    uint32_t cnt = 0U;
    for (uint32_t i = 1U; i < NOMOS_UI_MAX_WINDOWS; ++i) {
        if (comp_win_on_active_ws(comp, i)) {
            out_slots[cnt++] = i;
        }
    }
    return cnt;
}

bool nomos_compositor_set_window_workspaces(nomos_compositor_t* comp, uint32_t win_slot, uint8_t ws_mask) {
    if (comp == NULL || win_slot == 0U || win_slot >= NOMOS_UI_MAX_WINDOWS || !comp->windows[win_slot].active) {
        return false;
    }
    comp->windows[win_slot].ws_mask = ws_mask != 0U ? ws_mask : 0x01U;
    return true;
}

bool nomos_compositor_switch_workspace(nomos_compositor_t* comp, uint32_t ws_idx) {
    if (comp == NULL || ws_idx >= NOMOS_WM_MAX_WORKSPACES) {
        return false;
    }
    comp->active_workspace = ws_idx;
    comp->drag_kind        = COMP_DRAG_NONE;
    comp->dragging_slot    = 0U;

    /* Ensure focused window is visible on the new workspace; otherwise focus topmost visible */
    if (!comp_win_on_active_ws(comp, comp->focused_slot)) {
        for (uint32_t z = comp->z_count; z >= 1U; --z) {
            uint32_t sl = comp->z_order[z - 1U];
            if (comp_win_on_active_ws(comp, sl)) {
                comp->focused_slot = sl;
                break;
            }
        }
    }
    return true;
}

void nomos_compositor_toggle_wm_mode(nomos_compositor_t* comp) {
    if (comp == NULL) {
        return;
    }
    comp->wm_mode       = (comp->wm_mode == NOMOS_WM_TILED) ? NOMOS_WM_FLOAT : NOMOS_WM_TILED;
    comp->drag_kind     = COMP_DRAG_NONE;
    comp->dragging_slot = 0U;
}

void nomos_compositor_cycle_focus(nomos_compositor_t* comp) {
    if (comp == NULL) {
        return;
    }
    uint32_t vis[NOMOS_UI_MAX_WINDOWS];
    uint32_t n = comp_collect_ws_windows(comp, vis);
    if (n == 0U) {
        return;
    }
    uint32_t next_slot = vis[0];
    for (uint32_t i = 0U; i < n; ++i) {
        if (vis[i] == comp->focused_slot) {
            next_slot = vis[(i + 1U) % n];
            break;
        }
    }
    (void)nomos_compositor_bring_to_front(comp, next_slot);
}

static void comp_compute_tiled_rect(const nomos_compositor_t* comp,
                                    uint32_t                  target_slot,
                                    int32_t*                  x_out,
                                    int32_t*                  y_out,
                                    int32_t*                  w_out,
                                    int32_t*                  h_out) {
    int32_t s      = comp->desktop_scale >= 2 ? 2 : 1;
    int32_t pad    = 8 * s;
    int32_t gap    = 10 * s;
    int32_t top_y  = 27 * s + pad;
    int32_t area_x = pad;
    int32_t area_y = top_y;
    int32_t area_w = comp->screen_w - 2 * pad;
    int32_t area_h = comp->screen_h - top_y - pad;

    uint32_t vis[NOMOS_UI_MAX_WINDOWS];
    uint32_t n   = comp_collect_ws_windows(comp, vis);
    uint32_t idx = 0U;
    for (uint32_t i = 0U; i < n; ++i) {
        if (vis[i] == target_slot) {
            idx = i;
            break;
        }
    }

    if (n <= 1U) {
        *x_out = area_x;
        *y_out = area_y;
        *w_out = area_w;
        *h_out = area_h;
        return;
    }

    int32_t left_w  = ((area_w - gap) * comp->split_x_permille) / 1000;
    int32_t right_w = area_w - gap - left_w;
    int32_t right_x = area_x + left_w + gap;

    if (n == 2U) {
        if (idx == 0U) {
            *x_out = area_x;
            *y_out = area_y;
            *w_out = left_w;
            *h_out = area_h;
        } else {
            *x_out = right_x;
            *y_out = area_y;
            *w_out = right_w;
            *h_out = area_h;
        }
        return;
    }

    /* 3+ windows: Left column splits Top (`vis[0]`, e.g. `nsh`) & Bottom (`vis[n-1]`, e.g. `Bred`);
     * Right column hosts `vis[1]` (`Studio`) and any extra windows stacked vertically! */
    int32_t top_h = ((area_h - gap) * comp->split_y_permille) / 1000;
    int32_t bot_h = area_h - gap - top_h;
    if (idx == 0U) {
        *x_out = area_x;
        *y_out = area_y;
        *w_out = left_w;
        *h_out = top_h;
    } else if (idx == 2U) {
        *x_out = area_x;
        *y_out = area_y + top_h + gap;
        *w_out = left_w;
        *h_out = bot_h;
    } else {
        uint32_t right_cnt = n - 2U;
        uint32_t r_idx     = (idx == 1U) ? 0U : (idx - 2U);
        int32_t  cell_h    = (area_h - gap * ((int32_t)right_cnt - 1)) / (int32_t)right_cnt;
        *x_out             = right_x;
        *y_out             = area_y + (int32_t)r_idx * (cell_h + gap);
        *w_out             = right_w;
        *h_out             = cell_h;
    }
}

bool nomos_compositor_bring_to_front(nomos_compositor_t* comp, uint32_t win_slot) {
    if (comp == NULL || win_slot == 0U || win_slot >= NOMOS_UI_MAX_WINDOWS || !comp->windows[win_slot].active) {
        return false;
    }
    uint32_t found = comp->z_count;
    for (uint32_t i = 0U; i < comp->z_count; ++i) {
        if (comp->z_order[i] == win_slot) {
            found = i;
            break;
        }
    }
    if (found < comp->z_count) {
        for (uint32_t i = found; i + 1U < comp->z_count; ++i) {
            comp->z_order[i] = comp->z_order[i + 1U];
        }
        comp->z_order[comp->z_count - 1U] = win_slot;
    } else if (comp->z_count < NOMOS_UI_MAX_WINDOWS) {
        comp->z_order[comp->z_count++] = win_slot;
    }
    comp->focused_slot = win_slot;
    return true;
}

uint32_t nomos_compositor_top_window(const nomos_compositor_t* comp) {
    if (comp == NULL || comp->z_count == 0U) {
        return 0U;
    }
    return comp->z_order[comp->z_count - 1U];
}

static bool comp_read_win_frame(const nomos_compositor_t* comp,
                                uint32_t                  slot,
                                const void**              arena_out,
                                int32_t*                  base_x_out,
                                int32_t*                  base_y_out,
                                int32_t*                  eff_x_out,
                                int32_t*                  eff_y_out,
                                int32_t*                  w_out,
                                int32_t*                  h_out) {
    const void* arena = NULL;
    if (nomos_sys_slot_read_latest(comp->kernel, comp->comp_pid, comp->windows[slot].slot_read_cap, &arena, NULL) !=
        NOMOS_OK) {
        return false;
    }
    const ndron_val_t* fmap   = ndron_tagged_inner(ndron_root(arena));
    const ndron_val_t* bounds = ndron_map_get_kw(arena, fmap, ":bounds");
    if (bounds == NULL || bounds->sym_or_len < 4U) {
        return false;
    }
    int32_t bx = (int32_t)ndron_list_get(bounds, 0U)->as.i64;
    int32_t by = (int32_t)ndron_list_get(bounds, 1U)->as.i64;
    int32_t bw = (int32_t)ndron_list_get(bounds, 2U)->as.i64;
    int32_t bh = (int32_t)ndron_list_get(bounds, 3U)->as.i64;
    int32_t ex = comp->windows[slot].has_pos ? comp->windows[slot].pos_x : bx;
    int32_t ey = comp->windows[slot].has_pos ? comp->windows[slot].pos_y : by;
    int32_t ew = comp->windows[slot].has_size ? comp->windows[slot].size_w : bw;
    int32_t eh = comp->windows[slot].has_size ? comp->windows[slot].size_h : bh;
    if (comp->wm_enabled && comp->wm_mode == NOMOS_WM_TILED) {
        comp_compute_tiled_rect(comp, slot, &ex, &ey, &ew, &eh);
    }
    if (arena_out != NULL) {
        *arena_out = arena;
    }
    if (base_x_out != NULL) {
        *base_x_out = bx;
    }
    if (base_y_out != NULL) {
        *base_y_out = by;
    }
    if (eff_x_out != NULL) {
        *eff_x_out = ex;
    }
    if (eff_y_out != NULL) {
        *eff_y_out = ey;
    }
    if (w_out != NULL) {
        *w_out = ew;
    }
    if (h_out != NULL) {
        *h_out = eh;
    }
    return true;
}

bool nomos_compositor_get_window_rect(const nomos_compositor_t* comp,
                                      uint32_t                  win_slot,
                                      int32_t*                  x_out,
                                      int32_t*                  y_out,
                                      int32_t*                  w_out,
                                      int32_t*                  h_out,
                                      bool*                     visible_out) {
    if (visible_out != NULL) {
        *visible_out = false;
    }
    if (comp == NULL || win_slot == 0U || win_slot >= NOMOS_UI_MAX_WINDOWS || !comp->windows[win_slot].active) {
        return false;
    }
    bool vis = comp_win_on_active_ws(comp, win_slot);
    if (visible_out != NULL) {
        *visible_out = vis;
    }
    if (comp->wm_enabled && comp->wm_mode == NOMOS_WM_TILED) {
        int32_t tx = 0, ty = 0, tw = 0, th = 0;
        comp_compute_tiled_rect(comp, win_slot, &tx, &ty, &tw, &th);
        if (x_out != NULL) {
            *x_out = tx;
        }
        if (y_out != NULL) {
            *y_out = ty;
        }
        if (w_out != NULL) {
            *w_out = tw;
        }
        if (h_out != NULL) {
            *h_out = th;
        }
        return true;
    }
    int32_t ex = 0, ey = 0, ew = 0, eh = 0;
    if (!comp_read_win_frame(comp, win_slot, NULL, NULL, NULL, &ex, &ey, &ew, &eh)) {
        ex = comp->windows[win_slot].pos_x;
        ey = comp->windows[win_slot].pos_y;
        ew = comp->windows[win_slot].size_w;
        eh = comp->windows[win_slot].size_h;
    }
    if (x_out != NULL) {
        *x_out = ex;
    }
    if (y_out != NULL) {
        *y_out = ey;
    }
    if (w_out != NULL) {
        *w_out = ew;
    }
    if (h_out != NULL) {
        *h_out = eh;
    }
    return true;
}

bool nomos_compositor_set_window_size(nomos_compositor_t* comp, uint32_t win_slot, int32_t w, int32_t h) {
    if (comp == NULL || win_slot == 0U || win_slot >= NOMOS_UI_MAX_WINDOWS || !comp->windows[win_slot].active) {
        return false;
    }
    int32_t s                        = comp->desktop_scale >= 2 ? 2 : 1;
    comp->windows[win_slot].has_size = true;
    comp->windows[win_slot].size_w   = w > 220 * s ? w : 220 * s;
    comp->windows[win_slot].size_h   = h > 140 * s ? h : 140 * s;
    return true;
}

bool nomos_compositor_window_pos(const nomos_compositor_t* comp, uint32_t win_slot, int32_t* x_out, int32_t* y_out) {
    if (comp == NULL || win_slot == 0U || win_slot >= NOMOS_UI_MAX_WINDOWS || !comp->windows[win_slot].active) {
        return false;
    }
    if (comp->windows[win_slot].has_pos) {
        if (x_out != NULL) {
            *x_out = comp->windows[win_slot].pos_x;
        }
        if (y_out != NULL) {
            *y_out = comp->windows[win_slot].pos_y;
        }
        return true;
    }
    return comp_read_win_frame(comp, win_slot, NULL, NULL, NULL, x_out, y_out, NULL, NULL);
}

bool nomos_compositor_set_window_pos(nomos_compositor_t* comp, uint32_t win_slot, int32_t x, int32_t y) {
    if (comp == NULL || win_slot == 0U || win_slot >= NOMOS_UI_MAX_WINDOWS || !comp->windows[win_slot].active) {
        return false;
    }
    comp->windows[win_slot].has_pos = true;
    comp->windows[win_slot].pos_x   = x;
    comp->windows[win_slot].pos_y   = y;
    return true;
}

nomos_status_t nomos_compositor_register_window(nomos_compositor_t* comp,
                                                uint32_t            owner_pid,
                                                nomos_cap_t         slot_read_cap,
                                                nomos_cap_t         intent_send_ep,
                                                nomos_ui_cap_t*     inspect_cap_out,
                                                nomos_ui_cap_t*     act_cap_out) {
    if (comp == NULL) {
        return NOMOS_ERR_NULL;
    }
    for (uint32_t i = 1U; i < NOMOS_UI_MAX_WINDOWS; ++i) {
        if (!comp->windows[i].active) {
            uint32_t gen                    = ++comp->windows[i].gen;
            comp->windows[i].active         = true;
            comp->windows[i].owner_pid      = owner_pid;
            comp->windows[i].slot_read_cap  = slot_read_cap;
            comp->windows[i].intent_send_ep = intent_send_ep;
            comp->windows[i].ws_mask        = 0x01U;
            comp->windows[i].has_pos        = false;
            comp->windows[i].pos_x          = 0;
            comp->windows[i].pos_y          = 0;
            comp->windows[i].has_size       = false;
            comp->windows[i].size_w         = 0;
            comp->windows[i].size_h         = 0;
            (void)nomos_compositor_bring_to_front(comp, i);
            if (inspect_cap_out != NULL) {
                *inspect_cap_out = nomos_cap_make(i, gen, NOMOS_RIGHT_READ | NOMOS_RIGHT_DERIVE);
            }
            if (act_cap_out != NULL) {
                *act_cap_out = nomos_cap_make(i, gen, NOMOS_RIGHT_READ | NOMOS_RIGHT_SEND | NOMOS_RIGHT_DERIVE);
            }
            return NOMOS_OK;
        }
    }
    return NOMOS_ERR_NO_MEMORY;
}

nomos_status_t nomos_compositor_derive_inspect_only(const nomos_compositor_t* comp,
                                                    nomos_ui_cap_t            full_cap,
                                                    nomos_ui_cap_t*           inspect_only_out) {
    uint32_t slot   = nomos_cap_slot(full_cap);
    uint32_t gen    = nomos_cap_gen(full_cap);
    uint16_t rights = nomos_cap_rights(full_cap);
    if (comp == NULL || inspect_only_out == NULL || slot == 0U || slot >= NOMOS_UI_MAX_WINDOWS ||
        !comp->windows[slot].active || comp->windows[slot].gen != gen) {
        return NOMOS_ERR_CAP_INVALID;
    }
    if ((rights & (NOMOS_RIGHT_READ | NOMOS_RIGHT_DERIVE)) != (NOMOS_RIGHT_READ | NOMOS_RIGHT_DERIVE)) {
        return NOMOS_ERR_CAP_RIGHTS;
    }
    *inspect_only_out = nomos_cap_make(slot, gen, NOMOS_RIGHT_READ);
    return NOMOS_OK;
}

nomos_status_t nomos_compositor_inspect(const nomos_compositor_t* comp,
                                        nomos_ui_cap_t            inspect_cap,
                                        const void**              uiframe_dron_ro_out,
                                        uint64_t*                 frame_gen_out) {
    uint32_t slot   = nomos_cap_slot(inspect_cap);
    uint32_t gen    = nomos_cap_gen(inspect_cap);
    uint16_t rights = nomos_cap_rights(inspect_cap);
    if (comp == NULL || uiframe_dron_ro_out == NULL || slot == 0U || slot >= NOMOS_UI_MAX_WINDOWS ||
        !comp->windows[slot].active || comp->windows[slot].gen != gen) {
        return NOMOS_ERR_CAP_INVALID;
    }
    if ((rights & NOMOS_RIGHT_READ) == 0U) {
        return NOMOS_ERR_CAP_RIGHTS;
    }
    return nomos_sys_slot_read_latest(
        comp->kernel, comp->comp_pid, comp->windows[slot].slot_read_cap, uiframe_dron_ro_out, frame_gen_out);
}

nomos_status_t nomos_compositor_act(nomos_compositor_t* comp,
                                    uint32_t            agent_pid,
                                    nomos_ui_cap_t      act_cap,
                                    nomos_cap_t         intent_dron_arena_cap) {
    uint32_t slot   = nomos_cap_slot(act_cap);
    uint32_t gen    = nomos_cap_gen(act_cap);
    uint16_t rights = nomos_cap_rights(act_cap);
    if (comp == NULL || slot == 0U || slot >= NOMOS_UI_MAX_WINDOWS || !comp->windows[slot].active ||
        comp->windows[slot].gen != gen) {
        return NOMOS_ERR_CAP_INVALID;
    }
    if ((rights & NOMOS_RIGHT_SEND) == 0U) {
        return NOMOS_ERR_CAP_RIGHTS;
    }

    /* Validate `^UiIntent` schema before routing to target window */
    void*          ro_ptr = NULL;
    nomos_status_t st     = nomos_sys_arena_map(comp->kernel, agent_pid, intent_dron_arena_cap, false, &ro_ptr);
    if (st != NOMOS_OK) {
        return st;
    }
    if (ndron_validate(ro_ptr, NDRON_ARENA_QUANTUM) != NDRON_OK) {
        return NOMOS_ERR_INVALID_DRON;
    }

    if (agent_pid == comp->comp_pid) {
        return nomos_sys_chan_send(comp->kernel,
                                   comp->comp_pid,
                                   comp->windows[slot].intent_send_ep,
                                   intent_dron_arena_cap,
                                   NOMOS_XFER_MOVE,
                                   NULL,
                                   0U);
    }

    /* Move arena from agent -> compositor -> target window's event mailbox */
    nomos_cap_t relay_a = NOMOS_CAP_INVALID;
    nomos_cap_t relay_b = NOMOS_CAP_INVALID;
    st                  = nomos_sys_chan_create(comp->kernel, agent_pid, 2U, &relay_a, &relay_b);
    if (st != NOMOS_OK) {
        return st;
    }
    nomos_cap_t comp_rx_ep = NOMOS_CAP_INVALID;
    st                     = nomos_sys_chan_grant_ep(comp->kernel, agent_pid, relay_b, comp->comp_pid, &comp_rx_ep);
    if (st != NOMOS_OK) {
        (void)nomos_sys_cap_drop(comp->kernel, agent_pid, relay_a);
        (void)nomos_sys_cap_drop(comp->kernel, agent_pid, relay_b);
        return st;
    }
    st = nomos_sys_chan_send(comp->kernel, agent_pid, relay_a, intent_dron_arena_cap, NOMOS_XFER_MOVE, NULL, 0U);
    if (st != NOMOS_OK) {
        (void)nomos_sys_cap_drop(comp->kernel, agent_pid, relay_a);
        (void)nomos_sys_cap_drop(comp->kernel, comp->comp_pid, comp_rx_ep);
        return st;
    }
    nomos_ipc_msg_t relayed;
    st = nomos_sys_chan_recv(comp->kernel, comp->comp_pid, comp_rx_ep, &relayed);
    (void)nomos_sys_cap_drop(comp->kernel, agent_pid, relay_a);
    (void)nomos_sys_cap_drop(comp->kernel, comp->comp_pid, comp_rx_ep);
    if (st != NOMOS_OK) {
        return st;
    }

    return nomos_sys_chan_send(comp->kernel,
                               comp->comp_pid,
                               comp->windows[slot].intent_send_ep,
                               relayed.arena_cap,
                               NOMOS_XFER_MOVE,
                               NULL,
                               0U);
}

static nomos_status_t comp_emit_intent(
    nomos_compositor_t* comp, uint32_t win_slot, const char* id_kw, uint32_t id_len, const char* op, int64_t val) {
    nomos_cap_t    icap = NOMOS_CAP_INVALID;
    void*          imem = NULL;
    nomos_status_t st   = nomos_sys_arena_create(comp->kernel, comp->comp_pid, &icap, &imem);
    if (st != NOMOS_OK) {
        return st;
    }
    ndron_builder_t b;
    ndron_builder_init(&b, imem, NDRON_ARENA_QUANTUM);
    uint32_t root = 0U;
    uint32_t map  = 0U;
    uint32_t kv   = 0U;
    ndron_alloc_slots(&b, 1U, &root);
    ndron_set_tagged(&b, root, "UiIntent", 8U, &map);
    ndron_set_map(&b, map, 3U, &kv);
    set_kv_kw(&b, kv, 0U, "target");
    ndron_set_sym_kind(&b, kv_val_off(kv, 0U), NDRON_KEYWORD, id_kw, id_len);
    set_kv_kw(&b, kv, 1U, "op");
    ndron_set_sym_kind(&b, kv_val_off(kv, 1U), NDRON_KEYWORD, op, (uint32_t)ui_strlen(op));
    set_kv_kw(&b, kv, 2U, "value");
    ndron_set_int(&b, kv_val_off(kv, 2U), val);
    if (ndron_builder_finish(&b, root, NULL, NULL) != NDRON_OK) {
        (void)nomos_sys_cap_drop(comp->kernel, comp->comp_pid, icap);
        return NOMOS_ERR_INVALID_DRON;
    }
    st = nomos_sys_chan_send(
        comp->kernel, comp->comp_pid, comp->windows[win_slot].intent_send_ep, icap, NOMOS_XFER_MOVE, NULL, 0U);
    if (st != NOMOS_OK) {
        (void)nomos_sys_cap_drop(comp->kernel, comp->comp_pid, icap);
    }
    return st;
}

static const void* comp_resolve_buffer_cap(const nomos_compositor_t* comp, uint32_t cslot) {
    if (comp == NULL || comp->kernel == NULL || cslot == 0U || cslot >= NOMOS_CSPACE_SLOTS) {
        return NULL;
    }
    const nomos_cspace_entry_t* ce  = &comp->kernel->procs[comp->comp_pid].cspace[cslot];
    nomos_cap_t                 cap = nomos_cap_make(cslot, ce->generation, ce->rights);
    if (ce->obj_kind == (uint8_t)NOMOS_KOBJ_PUBLISH_SLOT) {
        const void* ptr = NULL;
        if (nomos_sys_slot_read_latest(comp->kernel, comp->comp_pid, cap, &ptr, NULL) == NOMOS_OK) {
            return ptr;
        }
    } else if (ce->obj_kind == (uint8_t)NOMOS_KOBJ_ARENA) {
        void* ptr = NULL;
        if (nomos_sys_arena_map(comp->kernel, comp->comp_pid, cap, false, &ptr) == NOMOS_OK) {
            return ptr;
        }
    }
    return NULL;
}

/* Top-bar workspace & layout pill hit-box geometry (shared between pointer_event & render_desktop) */
static int32_t comp_topbar_pill_x(int32_t s, uint32_t pill_idx, int32_t* w_out) {
    /* Pills 0..3: Workspaces 1..4 (72*s wide); Pill 4: Tiled/Float (94*s); Pill 5: Focus Next (62*s) */
    int32_t base_x = 136 * s;
    int32_t gap    = 6 * s;
    int32_t ws_w   = 74 * s;
    if (pill_idx < 4U) {
        if (w_out != NULL) {
            *w_out = ws_w;
        }
        return base_x + (int32_t)pill_idx * (ws_w + gap);
    }
    int32_t after_ws = base_x + 4 * (ws_w + gap) + 6 * s;
    if (pill_idx == 4U) {
        if (w_out != NULL) {
            *w_out = 96 * s;
        }
        return after_ws;
    }
    if (w_out != NULL) {
        *w_out = 68 * s;
    }
    return after_ws + 96 * s + gap;
}

nomos_status_t nomos_compositor_pointer_event(
    nomos_compositor_t* comp, int32_t mx, int32_t my, bool left_down, bool left_just_pressed, bool* handled_out) {
    if (handled_out != NULL) {
        *handled_out = false;
    }
    if (comp == NULL) {
        return NOMOS_ERR_NULL;
    }
    int32_t s = comp->desktop_scale >= 2 ? 2 : 1;

    if (!left_down) {
        comp->drag_kind     = COMP_DRAG_NONE;
        comp->dragging_slot = 0U;
        if (!left_just_pressed) {
            return NOMOS_OK;
        }
    }

    /* Continue active drag (Window Move, Corner Resize, or Tiling Splitter Resize!) at 60 Hz */
    if (comp->drag_kind != COMP_DRAG_NONE && left_down && !left_just_pressed) {
        if (comp->drag_kind == COMP_DRAG_MOVE) {
            uint32_t ds = comp->dragging_slot;
            if (ds < NOMOS_UI_MAX_WINDOWS && comp->windows[ds].active) {
                int32_t min_y = comp->wm_enabled ? (27 * s) : 0;
                int32_t ny    = my - comp->drag_grab_dy;
                if (ny < min_y) {
                    ny = min_y;
                }
                comp->windows[ds].has_pos = true;
                comp->windows[ds].pos_x   = mx - comp->drag_grab_dx;
                comp->windows[ds].pos_y   = ny;
                if (handled_out != NULL) {
                    *handled_out = true;
                }
                return NOMOS_OK;
            }
        } else if (comp->drag_kind == COMP_DRAG_RESIZE) {
            uint32_t ds = comp->dragging_slot;
            if (ds < NOMOS_UI_MAX_WINDOWS && comp->windows[ds].active) {
                int32_t nw = comp->drag_orig_w + (mx - comp->drag_grab_dx);
                int32_t nh = comp->drag_orig_h + (my - comp->drag_grab_dy);
                (void)nomos_compositor_set_window_size(comp, ds, nw, nh);
                if (handled_out != NULL) {
                    *handled_out = true;
                }
                return NOMOS_OK;
            }
        } else if (comp->drag_kind == COMP_DRAG_SPLIT_V && comp->screen_w > 200) {
            int32_t pad    = 8 * s;
            int32_t area_w = comp->screen_w - 2 * pad;
            int32_t pm     = ((mx - pad) * 1000) / (area_w > 1 ? area_w : 1);
            if (pm < 260) {
                pm = 260;
            }
            if (pm > 740) {
                pm = 740;
            }
            comp->split_x_permille = pm;
            if (handled_out != NULL) {
                *handled_out = true;
            }
            return NOMOS_OK;
        } else if (comp->drag_kind == COMP_DRAG_SPLIT_H && comp->screen_h > 200) {
            int32_t pad    = 8 * s;
            int32_t top_y  = 27 * s + pad;
            int32_t area_h = comp->screen_h - top_y - pad;
            int32_t pm     = ((my - top_y) * 1000) / (area_h > 1 ? area_h : 1);
            if (pm < 240) {
                pm = 240;
            }
            if (pm > 760) {
                pm = 760;
            }
            comp->split_y_permille = pm;
            if (handled_out != NULL) {
                *handled_out = true;
            }
            return NOMOS_OK;
        }
        comp->drag_kind     = COMP_DRAG_NONE;
        comp->dragging_slot = 0U;
    }

    /* 1. Top OS Bar Workspace & WM Mode Pills (`y < 27 * s`) */
    if (comp->wm_enabled && left_just_pressed && my >= 0 && my < 27 * s) {
        for (uint32_t p = 0U; p < 6U; ++p) {
            int32_t pw = 0;
            int32_t px = comp_topbar_pill_x(s, p, &pw);
            if (mx >= px && mx < px + pw && my >= 3 * s && my < 23 * s) {
                if (p < 4U) {
                    (void)nomos_compositor_switch_workspace(comp, p);
                } else if (p == 4U) {
                    nomos_compositor_toggle_wm_mode(comp);
                } else {
                    nomos_compositor_cycle_focus(comp);
                }
                if (handled_out != NULL) {
                    *handled_out = true;
                }
                return NOMOS_OK;
            }
        }
        return NOMOS_OK;
    }

    /* 2. Tiling Splitter Divider Drag Hit-Test in `NOMOS_WM_TILED` */
    if (comp->wm_enabled && comp->wm_mode == NOMOS_WM_TILED && left_just_pressed) {
        uint32_t vis[NOMOS_UI_MAX_WINDOWS];
        uint32_t n = comp_collect_ws_windows(comp, vis);
        if (n >= 2U) {
            int32_t pad     = 8 * s;
            int32_t gap     = 10 * s;
            int32_t top_y   = 27 * s + pad;
            int32_t area_w  = comp->screen_w - 2 * pad;
            int32_t area_h  = comp->screen_h - top_y - pad;
            int32_t left_w  = ((area_w - gap) * comp->split_x_permille) / 1000;
            int32_t split_x = pad + left_w;
            if (mx >= split_x - 3 * s && mx <= split_x + gap + 3 * s && my >= top_y && my < top_y + area_h) {
                comp->drag_kind = COMP_DRAG_SPLIT_V;
                if (handled_out != NULL) {
                    *handled_out = true;
                }
                return NOMOS_OK;
            }
            if (n >= 3U) {
                int32_t top_h   = ((area_h - gap) * comp->split_y_permille) / 1000;
                int32_t split_y = top_y + top_h;
                if (mx >= pad && mx < split_x && my >= split_y - 3 * s && my <= split_y + gap + 3 * s) {
                    comp->drag_kind = COMP_DRAG_SPLIT_H;
                    if (handled_out != NULL) {
                        *handled_out = true;
                    }
                    return NOMOS_OK;
                }
            }
        }
    }

    /* 3. Hit-test visible windows strictly top-to-bottom in `z_order` */
    for (uint32_t z = comp->z_count; z >= 1U; --z) {
        uint32_t idx = comp->z_order[z - 1U];
        if (!comp_win_on_active_ws(comp, idx)) {
            continue;
        }
        const void* arena  = NULL;
        int32_t     base_x = 0;
        int32_t     base_y = 0;
        int32_t     wx     = 0;
        int32_t     wy     = 0;
        int32_t     ww     = 0;
        int32_t     wh     = 0;
        if (!comp_read_win_frame(comp, idx, &arena, &base_x, &base_y, &wx, &wy, &ww, &wh)) {
            continue;
        }
        if (mx < wx || mx >= wx + ww || my < wy || my >= wy + wh) {
            continue;
        }

        int32_t off_x = wx - base_x;
        int32_t off_y = wy - base_y;
        if (left_just_pressed) {
            (void)nomos_compositor_bring_to_front(comp, idx);
        }

        bool can_float_drag = (!comp->wm_enabled || comp->wm_mode == NOMOS_WM_FLOAT);

        /* Bottom-right 18*s x 18*s corner grip initiates live Window Resize in Float mode! */
        if (can_float_drag && left_just_pressed && mx >= wx + ww - 18 * s && my >= wy + wh - 18 * s) {
            comp->windows[idx].has_pos  = true;
            comp->windows[idx].pos_x    = wx;
            comp->windows[idx].pos_y    = wy;
            comp->windows[idx].has_size = true;
            comp->windows[idx].size_w   = ww;
            comp->windows[idx].size_h   = wh;
            comp->drag_kind             = COMP_DRAG_RESIZE;
            comp->dragging_slot         = idx;
            comp->drag_grab_dx          = mx;
            comp->drag_grab_dy          = my;
            comp->drag_orig_w           = ww;
            comp->drag_orig_h           = wh;
            if (handled_out != NULL) {
                *handled_out = true;
            }
            return NOMOS_OK;
        }

        /* Titlebar press initiates live window dragging in Float mode (or focus in Tiled mode)! */
        if (left_just_pressed && my >= wy && my < wy + 24 * s) {
            if (can_float_drag) {
                comp->drag_kind     = COMP_DRAG_MOVE;
                comp->dragging_slot = idx;
                comp->drag_grab_dx  = mx - wx;
                comp->drag_grab_dy  = my - wy;
            }
            if (handled_out != NULL) {
                *handled_out = true;
            }
            return NOMOS_OK;
        }

        /* Ignore widget hits outside the window's clipped client area! */
        if (mx < wx + s || mx >= wx + ww - s || my < wy + 24 * s || my >= wy + wh - s) {
            break;
        }

        const ndron_val_t* fmap    = ndron_tagged_inner(ndron_root(arena));
        const ndron_val_t* widgets = ndron_map_get_kw(arena, fmap, ":widgets");
        if (widgets == NULL || widgets->kind != (uint8_t)NDRON_LIST) {
            if (left_just_pressed && handled_out != NULL) {
                *handled_out = true;
            }
            break;
        }
        for (uint32_t i = 0U; i < widgets->sym_or_len; ++i) {
            const ndron_val_t* wmap   = ndron_tagged_inner(ndron_list_get(widgets, i));
            const ndron_val_t* wb     = ndron_map_get_kw(arena, wmap, ":bounds");
            const ndron_val_t* id_v   = ndron_map_get_kw(arena, wmap, ":id");
            const ndron_val_t* role_v = ndron_map_get_kw(arena, wmap, ":role");
            const ndron_val_t* val_v  = ndron_map_get_kw(arena, wmap, ":value");
            const ndron_val_t* rng_v  = ndron_map_get_kw(arena, wmap, ":range");
            const ndron_val_t* buf_v  = ndron_map_get_kw(arena, wmap, ":buffer");
            if (wb == NULL || wb->sym_or_len < 4U || id_v == NULL || role_v == NULL) {
                continue;
            }
            int32_t cx = (int32_t)ndron_list_get(wb, 0U)->as.i64 + off_x;
            int32_t cy = (int32_t)ndron_list_get(wb, 1U)->as.i64 + off_y;
            int32_t cw = (int32_t)ndron_list_get(wb, 2U)->as.i64;
            int32_t ch = (int32_t)ndron_list_get(wb, 3U)->as.i64;
            if (mx < cx || mx >= cx + cw || my < cy || my >= cy + ch) {
                continue;
            }
            uint32_t    id_len = 0U;
            const char* id_str = ndron_sym_lookup(arena, id_v->sym_or_len, &id_len);
            const char* role   = ndron_sym_lookup(arena, role_v->sym_or_len, NULL);

            if (ui_streq(role, "button") && left_just_pressed) {
                nomos_status_t st = comp_emit_intent(comp, idx, id_str, id_len, "invoke", 1);
                if (st == NOMOS_OK && handled_out != NULL) {
                    *handled_out = true;
                }
                return st;
            }
            if (ui_streq(role, "slider") && left_down && rng_v != NULL && rng_v->sym_or_len >= 2U) {
                int64_t lo    = ndron_list_get(rng_v, 0U)->as.i64;
                int64_t hi    = ndron_list_get(rng_v, 1U)->as.i64;
                int64_t denom = cw > 1 ? (int64_t)(cw - 1) : 1;
                int64_t nv    = lo + ((int64_t)(mx - cx) * (hi - lo)) / denom;
                if (nv < lo) {
                    nv = lo;
                }
                if (nv > hi) {
                    nv = hi;
                }
                int64_t cur = val_v != NULL ? val_v->as.i64 : lo;
                if (nv != cur || left_just_pressed) {
                    nomos_status_t st = comp_emit_intent(comp, idx, id_str, id_len, "set-value", nv);
                    if (st == NOMOS_OK && handled_out != NULL) {
                        *handled_out = true;
                    }
                    return st;
                }
            }
            if (ui_streq(role, "text-editor") && left_just_pressed) {
                uint32_t scroll_top = 0U;
                if (buf_v != NULL && buf_v->kind == (uint8_t)NDRON_CAP) {
                    const void* tb = comp_resolve_buffer_cap(comp, buf_v->sym_or_len);
                    if (tb != NULL && ndron_validate(tb, NDRON_ARENA_QUANTUM) == NDRON_OK) {
                        const ndron_val_t* sv = ndron_map_get_kw(tb, ndron_tagged_inner(ndron_root(tb)), ":scroll");
                        if (sv != NULL && sv->kind == (uint8_t)NDRON_INT64 && sv->as.i64 > 0) {
                            scroll_top = (uint32_t)sv->as.i64;
                        }
                    }
                }
                int32_t        row_h    = 19 * s;
                int32_t        gutter_w = 42 * s;
                int32_t        rel_y    = my - (cy + 6 * s);
                int32_t        rel_x    = mx - (cx + gutter_w + 8 * s);
                uint32_t       ln       = scroll_top + (uint32_t)(rel_y > 0 ? (rel_y / row_h) : 0);
                uint32_t       col      = (uint32_t)(rel_x > 0 ? (rel_x / (NOMOS_FONT_W * s)) : 0);
                int64_t        packed   = ((int64_t)ln << 16U) | (int64_t)(col & 0xFFFFU);
                nomos_status_t st       = comp_emit_intent(comp, idx, id_str, id_len, "set-cursor", packed);
                if (st == NOMOS_OK && handled_out != NULL) {
                    *handled_out = true;
                }
                return st;
            }
        }
        if (left_just_pressed && handled_out != NULL) {
            *handled_out = true;
        }
        break;
    }
    return NOMOS_OK;
}

static void fill_rect_clipped(uint32_t*                fb,
                              uint32_t                 fb_w,
                              uint32_t                 fb_h,
                              const nomos_clip_rect_t* clip,
                              int32_t                  x,
                              int32_t                  y,
                              int32_t                  w,
                              int32_t                  h,
                              uint32_t                 rgba) {
    if (w <= 0 || h <= 0) {
        return;
    }
    int32_t lim_x0 = 0;
    int32_t lim_y0 = 0;
    int32_t lim_x1 = (int32_t)fb_w;
    int32_t lim_y1 = (int32_t)fb_h;
    if (clip != NULL) {
        if (clip->x0 > lim_x0) {
            lim_x0 = clip->x0;
        }
        if (clip->y0 > lim_y0) {
            lim_y0 = clip->y0;
        }
        if (clip->x1 < lim_x1) {
            lim_x1 = clip->x1;
        }
        if (clip->y1 < lim_y1) {
            lim_y1 = clip->y1;
        }
    }
    int32_t x0 = x < lim_x0 ? lim_x0 : x;
    int32_t y0 = y < lim_y0 ? lim_y0 : y;
    int32_t x1 = (x + w) > lim_x1 ? lim_x1 : (x + w);
    int32_t y1 = (y + h) > lim_y1 ? lim_y1 : (y + h);
    if (x0 >= x1 || y0 >= y1) {
        return;
    }
    uint64_t pair = ((uint64_t)rgba << 32U) | (uint64_t)rgba;
    for (int32_t py = y0; py < y1; ++py) {
        uint32_t* row = fb + (uint32_t)py * fb_w;
        int32_t   px  = x0;
        if ((((uintptr_t)(row + px)) & 7UL) != 0UL && px < x1) {
            row[px++] = rgba;
        }
        uint64_t* row64 = (uint64_t*)(void*)(row + px);
        int32_t   pairs = (x1 - px) >> 1;
        for (int32_t i = 0; i < pairs; ++i) {
            row64[i] = pair;
        }
        px += pairs * 2;
        if (px < x1) {
            row[px] = rgba;
        }
    }
}

static void
fill_rect(uint32_t* fb, uint32_t fb_w, uint32_t fb_h, int32_t x, int32_t y, int32_t w, int32_t h, uint32_t rgba) {
    fill_rect_clipped(fb, fb_w, fb_h, NULL, x, y, w, h, rgba);
}

static void stroke_rect_clipped(uint32_t*                fb,
                                uint32_t                 fb_w,
                                uint32_t                 fb_h,
                                const nomos_clip_rect_t* clip,
                                int32_t                  x,
                                int32_t                  y,
                                int32_t                  w,
                                int32_t                  h,
                                int32_t                  t,
                                uint32_t                 rgba) {
    if (w <= t || h <= t || t <= 0) {
        return;
    }
    fill_rect_clipped(fb, fb_w, fb_h, clip, x, y, w, t, rgba);
    fill_rect_clipped(fb, fb_w, fb_h, clip, x, y + h - t, w, t, rgba);
    fill_rect_clipped(fb, fb_w, fb_h, clip, x, y, t, h, rgba);
    fill_rect_clipped(fb, fb_w, fb_h, clip, x + w - t, y, t, h, rgba);
}

static bool ui_is_ident_ch(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-' ||
           c == '!';
}

static bool ui_tok_is_kw(const char* s, size_t len) {
    static const char KWS[19][14] = {
        "long",   "int",      "int64_t", "uint32_t",      "void", "cap_t", "for",  "while", "if",    "else",
        "return", "__driver", "define",  "define-driver", "let",  "let*",  "loop", "set!",  "begin",
    };
    for (uint32_t k = 0U; k < 19U; ++k) {
        size_t kl = ui_strlen(KWS[k]);
        if (kl == len) {
            bool eq = true;
            for (size_t i = 0U; i < len; ++i) {
                if (s[i] != KWS[k][i]) {
                    eq = false;
                    break;
                }
            }
            if (eq) {
                return true;
            }
        }
    }
    return false;
}

static void render_code_line_highlighted(uint32_t*                fb,
                                         uint32_t                 fb_w,
                                         uint32_t                 fb_h,
                                         const nomos_clip_rect_t* clip,
                                         int32_t                  x,
                                         int32_t                  y,
                                         int32_t                  max_w,
                                         const char*              line,
                                         size_t                   len,
                                         const nomos_ui_theme_t*  th,
                                         bool                     light_theme,
                                         int32_t                  s) {
    int32_t  cw      = NOMOS_FONT_W * s;
    int32_t  end_x   = x + max_w;
    uint32_t c_kw    = light_theme ? 0xFF9E2B68U : 0xFFC792EAU;
    uint32_t c_num   = light_theme ? 0xFFB84A14U : 0xFFF78C6CU;
    uint32_t c_str   = light_theme ? 0xFF1F6E3CU : 0xFFC3E88DU;
    uint32_t c_cmt   = light_theme ? 0xFF7D7568U : 0xFF697098U;
    uint32_t c_delim = light_theme ? 0xFF0E639CU : 0xFF89DDFFU;
    size_t   i       = 0U;

    while (i < len) {
        int32_t px = x + (int32_t)i * cw;
        if (px + cw > end_x) {
            break;
        }
        char ch = line[i];
        if ((ch == '/' && i + 1U < len && line[i + 1U] == '/') || (ch == ';' && (i == 0U || line[i - 1U] == ' '))) {
            while (i < len) {
                px = x + (int32_t)i * cw;
                if (px + cw > end_x) {
                    break;
                }
                nomos_fb_draw_char_clipped_s(fb, fb_w, fb_h, clip, px, y, line[i++], c_cmt, s);
            }
            break;
        }
        if (ch == '"') {
            nomos_fb_draw_char_clipped_s(fb, fb_w, fb_h, clip, px, y, line[i++], c_str, s);
            while (i < len) {
                px = x + (int32_t)i * cw;
                if (px + cw <= end_x) {
                    nomos_fb_draw_char_clipped_s(fb, fb_w, fb_h, clip, px, y, line[i], c_str, s);
                }
                if (line[i++] == '"') {
                    break;
                }
            }
            continue;
        }
        if (ch >= '0' && ch <= '9') {
            while (i < len && ui_is_ident_ch(line[i])) {
                px = x + (int32_t)i * cw;
                if (px + cw <= end_x) {
                    nomos_fb_draw_char_clipped_s(fb, fb_w, fb_h, clip, px, y, line[i], c_num, s);
                }
                i++;
            }
            continue;
        }
        if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || ch == '_' || ch == ':') {
            size_t start = i;
            while (i < len && (ui_is_ident_ch(line[i]) || line[i] == ':')) {
                i++;
            }
            uint32_t fg = (ch == ':') ? th->accent : (ui_tok_is_kw(line + start, i - start) ? c_kw : th->text_fg);
            for (size_t k = start; k < i; ++k) {
                px = x + (int32_t)k * cw;
                if (px + cw <= end_x) {
                    nomos_fb_draw_char_clipped_s(fb, fb_w, fb_h, clip, px, y, line[k], fg, s);
                }
            }
            continue;
        }
        uint32_t fg =
            (ch == '(' || ch == ')' || ch == '{' || ch == '}' || ch == '[' || ch == ']') ? c_delim : th->text_fg;
        nomos_fb_draw_char_clipped_s(fb, fb_w, fb_h, clip, px, y, ch, fg, s);
        i++;
    }
}

static void render_text_editor_widget(const nomos_compositor_t* comp,
                                      uint32_t                  win_slot,
                                      const ndron_val_t*        buf_v,
                                      const nomos_clip_rect_t*  win_clip,
                                      int32_t                   cx,
                                      int32_t                   cy,
                                      int32_t                   cw,
                                      int32_t                   ch,
                                      nomos_theme_id_t          theme_id,
                                      const nomos_ui_theme_t*   th,
                                      uint32_t                  anim_tick,
                                      int32_t                   s,
                                      uint32_t*                 fb_rgba,
                                      uint32_t                  fb_w,
                                      uint32_t                  fb_h) {
    nomos_clip_rect_t ed_clip = {
        .x0 = (win_clip != NULL && win_clip->x0 > cx) ? win_clip->x0 : cx,
        .y0 = (win_clip != NULL && win_clip->y0 > cy) ? win_clip->y0 : cy,
        .x1 = (win_clip != NULL && win_clip->x1 < cx + cw) ? win_clip->x1 : (cx + cw),
        .y1 = (win_clip != NULL && win_clip->y1 < cy + ch) ? win_clip->y1 : (cy + ch),
    };
    if (ed_clip.x0 >= ed_clip.x1 || ed_clip.y0 >= ed_clip.y1) {
        return;
    }

    bool     light     = (theme_id == NOMOS_THEME_PAPER);
    uint32_t ed_bg     = light ? 0xFFFAF6EEU : 0xFF131823U;
    uint32_t gut_bg    = light ? 0xFFEAE3D5U : 0xFF19202FU;
    uint32_t cur_ln_bg = light ? 0xFFEFE8D8U : 0xFF1F293DU;
    uint32_t gut_fg    = light ? 0xFF7A7265U : 0xFF647392U;

    fill_rect_clipped(fb_rgba, fb_w, fb_h, &ed_clip, cx, cy, cw, ch, ed_bg);
    int32_t gutter_w = 42 * s;
    if (cw > gutter_w + 16 * s) {
        fill_rect_clipped(fb_rgba, fb_w, fb_h, &ed_clip, cx, cy, gutter_w, ch, gut_bg);
        fill_rect_clipped(fb_rgba, fb_w, fb_h, &ed_clip, cx + gutter_w, cy, s, ch, th->win_border);
    }

    const void* tb =
        (buf_v != NULL && buf_v->kind == (uint8_t)NDRON_CAP) ? comp_resolve_buffer_cap(comp, buf_v->sym_or_len) : NULL;
    if (tb != NULL && ndron_validate(tb, NDRON_ARENA_QUANTUM) == NDRON_OK) {
        const ndron_val_t* bmap    = ndron_tagged_inner(ndron_root(tb));
        const ndron_val_t* lines_v = ndron_map_get_kw(tb, bmap, ":lines");
        const ndron_val_t* cur_v   = ndron_map_get_kw(tb, bmap, ":cursor");
        const ndron_val_t* sc_v    = ndron_map_get_kw(tb, bmap, ":scroll");

        uint32_t cur_ln = 0U;
        uint32_t cur_cl = 0U;
        if (cur_v != NULL && cur_v->kind == (uint8_t)NDRON_LIST && cur_v->sym_or_len >= 2U) {
            cur_ln = (uint32_t)ndron_list_get(cur_v, 0U)->as.i64;
            cur_cl = (uint32_t)ndron_list_get(cur_v, 1U)->as.i64;
        }
        uint32_t scroll =
            (sc_v != NULL && sc_v->kind == (uint8_t)NDRON_INT64 && sc_v->as.i64 > 0) ? (uint32_t)sc_v->as.i64 : 0U;

        int32_t row_h    = 19 * s;
        int32_t max_rows = (ch - 10 * s) / row_h;
        int32_t code_x   = cx + gutter_w + 8 * s;
        int32_t code_w   = cw - gutter_w - 14 * s;
        bool    focused  = (comp->focused_slot == win_slot);

        if (lines_v != NULL && lines_v->kind == (uint8_t)NDRON_LIST && max_rows > 0 && code_w > 0) {
            for (int32_t r = 0; r < max_rows; ++r) {
                uint32_t li = scroll + (uint32_t)r;
                if (li >= lines_v->sym_or_len) {
                    break;
                }
                int32_t ry = cy + 6 * s + r * row_h;
                if (li == cur_ln) {
                    fill_rect_clipped(fb_rgba,
                                      fb_w,
                                      fb_h,
                                      &ed_clip,
                                      cx + gutter_w + s,
                                      ry - s,
                                      cw - gutter_w - 2 * s,
                                      row_h,
                                      cur_ln_bg);
                }

                char    nbuf[12];
                size_t  nl = ui_fmt_i64(nbuf, sizeof(nbuf), (int64_t)li + 1);
                int32_t nx = cx + gutter_w - ((int32_t)nl + 1) * NOMOS_FONT_W * s;
                if (nx < cx + 4 * s) {
                    nx = cx + 4 * s;
                }
                nomos_fb_draw_text_clipped_s(fb_rgba,
                                             fb_w,
                                             fb_h,
                                             &ed_clip,
                                             nx,
                                             ry,
                                             gutter_w - 4 * s,
                                             nbuf,
                                             li == cur_ln ? th->accent : gut_fg,
                                             s);

                const ndron_val_t* lv   = ndron_list_get(lines_v, li);
                uint32_t           slen = 0U;
                const uint8_t*     sptr = ndron_bytes_ptr(lv, &slen);
                if (sptr != NULL && slen > 0U) {
                    render_code_line_highlighted(
                        fb_rgba, fb_w, fb_h, &ed_clip, code_x, ry, code_w, (const char*)sptr, slen, th, light, s);
                }

                if (li == cur_ln && (!focused || ((anim_tick / 18U) & 1U) == 0U)) {
                    int32_t caret_x = code_x + (int32_t)cur_cl * NOMOS_FONT_W * s;
                    if (caret_x + 2 * s <= code_x + code_w) {
                        fill_rect_clipped(fb_rgba,
                                          fb_w,
                                          fb_h,
                                          &ed_clip,
                                          caret_x,
                                          ry,
                                          focused ? (2 * s) : s,
                                          NOMOS_FONT_H * s,
                                          th->accent);
                    }
                }
            }
        }
    }
    stroke_rect_clipped(fb_rgba, fb_w, fb_h, win_clip, cx, cy, cw, ch, s, th->win_border);
}

static nomos_status_t render_windows_internal(const nomos_compositor_t* comp,
                                              nomos_theme_id_t          theme_id,
                                              int32_t                   hover_x,
                                              int32_t                   hover_y,
                                              uint32_t                  anim_tick,
                                              bool                      desktop_chrome,
                                              int32_t                   scale,
                                              uint32_t*                 fb_rgba,
                                              uint32_t                  fb_w,
                                              uint32_t                  fb_h,
                                              uint32_t*                 widgets_drawn_out) {
    if (comp == NULL || fb_rgba == NULL || fb_w == 0U || fb_h == 0U) {
        return NOMOS_ERR_NULL;
    }
    int32_t          s  = scale >= 2 ? 2 : 1;
    nomos_ui_theme_t th = nomos_ui_get_theme(theme_id);
    fill_rect(fb_rgba, fb_w, fb_h, 0, 0, (int32_t)fb_w, (int32_t)fb_h, th.desktop_bg);

    /* Find topmost visible window under `(hover_x, hover_y)` */
    uint32_t hovered_win = 0U;
    if (desktop_chrome && hover_x >= 0 && hover_y >= 0) {
        for (uint32_t z = comp->z_count; z >= 1U; --z) {
            uint32_t sl = comp->z_order[z - 1U];
            int32_t  wx = 0, wy = 0, ww = 0, wh = 0;
            if (comp_win_on_active_ws(comp, sl) &&
                comp_read_win_frame(comp, sl, NULL, NULL, NULL, &wx, &wy, &ww, &wh)) {
                if (hover_x >= wx && hover_x < wx + ww && hover_y >= wy && hover_y < wy + wh) {
                    hovered_win = sl;
                    break;
                }
            }
        }
    }

    /* Render subtle draggable split-divider handles when in Tiled mode with 2+ visible windows */
    if (desktop_chrome && comp->wm_enabled && comp->wm_mode == NOMOS_WM_TILED) {
        uint32_t vis[NOMOS_UI_MAX_WINDOWS];
        uint32_t n = comp_collect_ws_windows(comp, vis);
        if (n >= 2U) {
            int32_t pad     = 8 * s;
            int32_t gap     = 10 * s;
            int32_t top_y   = 27 * s + pad;
            int32_t area_w  = comp->screen_w - 2 * pad;
            int32_t area_h  = comp->screen_h - top_y - pad;
            int32_t left_w  = ((area_w - gap) * comp->split_x_permille) / 1000;
            int32_t split_x = pad + left_w;
            bool    hov_v   = (hover_x >= split_x - 3 * s && hover_x <= split_x + gap + 3 * s && hover_y >= top_y);
            fill_rect(fb_rgba,
                      fb_w,
                      fb_h,
                      split_x + gap / 2 - s,
                      top_y + area_h / 2 - 24 * s,
                      2 * s,
                      48 * s,
                      (hov_v || comp->drag_kind == COMP_DRAG_SPLIT_V) ? th.accent : th.win_border);
            if (n >= 3U) {
                int32_t top_h   = ((area_h - gap) * comp->split_y_permille) / 1000;
                int32_t split_y = top_y + top_h;
                bool    hov_hx  = (hover_x >= pad && hover_x < split_x);
                bool    hov_hy  = (hover_y >= split_y - 3 * s && hover_y <= split_y + gap + 3 * s);
                bool    hov_h   = hov_hx && hov_hy;
                fill_rect(fb_rgba,
                          fb_w,
                          fb_h,
                          pad + left_w / 2 - 24 * s,
                          split_y + gap / 2 - s,
                          48 * s,
                          2 * s,
                          (hov_h || comp->drag_kind == COMP_DRAG_SPLIT_H) ? th.accent : th.win_border);
            }
        }
    }

    uint32_t drawn = 0U;
    for (uint32_t z = 0U; z < comp->z_count; ++z) {
        uint32_t sl = comp->z_order[z];
        if (!comp_win_on_active_ws(comp, sl)) {
            continue;
        }
        const void* arena  = NULL;
        int32_t     base_x = 0;
        int32_t     base_y = 0;
        int32_t     wx     = 0;
        int32_t     wy     = 0;
        int32_t     ww     = 0;
        int32_t     wh     = 0;
        if (!comp_read_win_frame(comp, sl, &arena, &base_x, &base_y, &wx, &wy, &ww, &wh)) {
            continue;
        }
        int32_t            off_x   = wx - base_x;
        int32_t            off_y   = wy - base_y;
        const ndron_val_t* fmap    = ndron_tagged_inner(ndron_root(arena));
        const ndron_val_t* title_v = ndron_map_get_kw(arena, fmap, ":title");

        if (desktop_chrome && (!comp->wm_enabled || comp->wm_mode == NOMOS_WM_FLOAT)) {
            fill_rect(fb_rgba, fb_w, fb_h, wx + 6 * s, wy + 6 * s, ww, wh, 0xFF080B10U);
        }

        bool     is_focus = desktop_chrome && (comp->focused_slot == sl);
        uint32_t border_c = is_focus ? th.accent : th.win_border;
        fill_rect(fb_rgba, fb_w, fb_h, wx - s, wy - s, ww + 2 * s, wh + 2 * s, border_c);
        fill_rect(fb_rgba, fb_w, fb_h, wx, wy, ww, wh, th.win_bg);
        fill_rect(fb_rgba, fb_w, fb_h, wx, wy, ww, 24 * s, th.header_bg);
        if (is_focus) {
            fill_rect(fb_rgba, fb_w, fb_h, wx, wy + 23 * s, ww, s, th.accent);
        }

        nomos_clip_rect_t hdr_clip = {.x0 = wx + 2 * s, .y0 = wy, .x1 = wx + ww - 2 * s, .y1 = wy + 24 * s};
        if (title_v != NULL && title_v->kind == (uint8_t)NDRON_STRING && ww > 24 * s) {
            uint32_t       tlen = 0U;
            const uint8_t* tptr = ndron_bytes_ptr(title_v, &tlen);
            char           tbuf[80];
            ui_strlcpy(tbuf, sizeof(tbuf), (const char*)tptr, tlen);
            nomos_fb_draw_text_clipped_s(
                fb_rgba, fb_w, fb_h, &hdr_clip, wx + 10 * s, wy + 4 * s, ww - 36 * s, tbuf, th.text_fg, s);
        }
        if (desktop_chrome && ww > 80 * s) {
            uint32_t grip_c = is_focus ? th.accent : th.win_border;
            for (int32_t d = 0; d < 3; ++d) {
                fill_rect(fb_rgba, fb_w, fb_h, wx + ww - (26 - d * 7) * s, wy + 10 * s, 3 * s, 3 * s, grip_c);
            }
        }

        /* Strict client-interior clipping rect: widgets CANNOT bleed past window border! */
        nomos_clip_rect_t client_clip = {
            .x0 = wx + s,
            .y0 = wy + 24 * s,
            .x1 = wx + ww - s,
            .y1 = wy + wh - s,
        };

        const ndron_val_t* widgets = ndron_map_get_kw(arena, fmap, ":widgets");
        if (widgets != NULL && widgets->kind == (uint8_t)NDRON_LIST && client_clip.x0 < client_clip.x1 &&
            client_clip.y0 < client_clip.y1) {
            for (uint32_t i = 0U; i < widgets->sym_or_len; ++i) {
                const ndron_val_t* wmap    = ndron_tagged_inner(ndron_list_get(widgets, i));
                const ndron_val_t* wb      = ndron_map_get_kw(arena, wmap, ":bounds");
                const ndron_val_t* role_v  = ndron_map_get_kw(arena, wmap, ":role");
                const ndron_val_t* label_v = ndron_map_get_kw(arena, wmap, ":label");
                const ndron_val_t* val_v   = ndron_map_get_kw(arena, wmap, ":value");
                const ndron_val_t* rng_v   = ndron_map_get_kw(arena, wmap, ":range");
                const ndron_val_t* buf_v   = ndron_map_get_kw(arena, wmap, ":buffer");
                if (wb == NULL || wb->sym_or_len < 4U || role_v == NULL) {
                    continue;
                }
                int32_t     cx   = (int32_t)ndron_list_get(wb, 0U)->as.i64 + off_x;
                int32_t     cy   = (int32_t)ndron_list_get(wb, 1U)->as.i64 + off_y;
                int32_t     cw   = (int32_t)ndron_list_get(wb, 2U)->as.i64;
                int32_t     ch   = (int32_t)ndron_list_get(wb, 3U)->as.i64;
                const char* role = ndron_sym_lookup(arena, role_v->sym_or_len, NULL);

                char lbuf[160];
                lbuf[0] = '\0';
                if (label_v != NULL && label_v->kind == (uint8_t)NDRON_STRING) {
                    uint32_t       llen = 0U;
                    const uint8_t* lptr = ndron_bytes_ptr(label_v, &llen);
                    ui_strlcpy(lbuf, sizeof(lbuf), (const char*)lptr, llen);
                }
                bool hovered = desktop_chrome && (hovered_win == sl) &&
                               (hover_x >= cx && hover_x < cx + cw && hover_y >= cy && hover_y < cy + ch);

                if (ui_streq(role, "text-editor")) {
                    render_text_editor_widget(comp,
                                              sl,
                                              buf_v,
                                              &client_clip,
                                              cx,
                                              cy,
                                              cw,
                                              ch,
                                              theme_id,
                                              &th,
                                              anim_tick,
                                              s,
                                              fb_rgba,
                                              fb_w,
                                              fb_h);
                } else if (ui_streq(role, "label")) {
                    uint32_t fg = (rng_v != NULL && rng_v->sym_or_len >= 3U && ndron_list_get(rng_v, 2U)->as.i64 != 0)
                                      ? (uint32_t)ndron_list_get(rng_v, 2U)->as.i64
                                      : th.text_fg;
                    nomos_fb_draw_text_clipped_s(
                        fb_rgba, fb_w, fb_h, &client_clip, cx + 2 * s, cy, cw - 4 * s, lbuf, fg, s);
                } else if (ui_streq(role, "canvas") && rng_v != NULL && rng_v->sym_or_len >= 3U) {
                    uint32_t canvas_bg = (uint32_t)ndron_list_get(rng_v, 2U)->as.i64;
                    fill_rect_clipped(
                        fb_rgba, fb_w, fb_h, &client_clip, cx, cy, cw, ch, canvas_bg != 0U ? canvas_bg : th.accent);
                    stroke_rect_clipped(fb_rgba, fb_w, fb_h, &client_clip, cx, cy, cw, ch, s, th.win_border);
                    if (desktop_chrome && cw >= 64 * s && ch >= 32 * s) {
                        int32_t bars  = 24;
                        int32_t bar_w = (cw - 20 * s) / bars;
                        for (int32_t b = 0; b < bars; ++b) {
                            uint32_t wave = ((uint32_t)b * 29U + anim_tick * 4U) & 63U;
                            int32_t  amp  = (wave < 32U) ? (int32_t)wave : (int32_t)(63U - wave);
                            int32_t  bh   = 6 * s + (amp * (ch - 28 * s)) / 32;
                            int32_t  bx   = cx + 10 * s + b * bar_w;
                            int32_t  by   = cy + ch - 6 * s - bh;
                            fill_rect_clipped(fb_rgba, fb_w, fb_h, &client_clip, bx, by, bar_w - 3 * s, bh, th.accent);
                        }
                        nomos_fb_draw_text_clipped_s(fb_rgba,
                                                     fb_w,
                                                     fb_h,
                                                     &client_clip,
                                                     cx + 6 * s,
                                                     cy + 4 * s,
                                                     cw - 12 * s,
                                                     lbuf,
                                                     0xFFFFFFFFU,
                                                     s);
                    }
                } else if (ui_streq(role, "slider") && rng_v != NULL && rng_v->sym_or_len >= 2U) {
                    fill_rect_clipped(fb_rgba, fb_w, fb_h, &client_clip, cx, cy, cw, ch, th.widget_bg);
                    int64_t lo  = ndron_list_get(rng_v, 0U)->as.i64;
                    int64_t hi  = ndron_list_get(rng_v, 1U)->as.i64;
                    int64_t cur = val_v != NULL ? val_v->as.i64 : lo;
                    if (hi > lo && cur > lo) {
                        int32_t fill_w = (int32_t)(((cur - lo) * cw) / (hi - lo));
                        fill_rect_clipped(fb_rgba, fb_w, fb_h, &client_clip, cx, cy, fill_w, ch, th.accent);
                    }
                    stroke_rect_clipped(
                        fb_rgba, fb_w, fb_h, &client_clip, cx, cy, cw, ch, s, hovered ? th.text_fg : th.win_border);
                    if (ch >= 18 * s && cw >= 32 * s) {
                        char   sline[184];
                        size_t ll = ui_strlen(lbuf);
                        ui_strlcpy(sline, sizeof(sline), lbuf, ll);
                        if (ll + 3U < sizeof(sline)) {
                            sline[ll++] = ':';
                            sline[ll++] = ' ';
                            (void)ui_fmt_i64(sline + ll, sizeof(sline) - ll, cur);
                        }
                        nomos_fb_draw_text_clipped_s(fb_rgba,
                                                     fb_w,
                                                     fb_h,
                                                     &client_clip,
                                                     cx + 6 * s,
                                                     cy + 4 * s,
                                                     cw - 12 * s,
                                                     sline,
                                                     th.text_fg,
                                                     s);
                    }
                } else {
                    bool     active = (val_v != NULL && val_v->as.i64 != 0);
                    uint32_t bg     = active ? th.accent : (hovered ? th.header_bg : th.widget_bg);
                    fill_rect_clipped(fb_rgba, fb_w, fb_h, &client_clip, cx, cy, cw, ch, bg);
                    stroke_rect_clipped(
                        fb_rgba, fb_w, fb_h, &client_clip, cx, cy, cw, ch, s, hovered ? th.accent : th.win_border);
                    if (ch >= 18 * s && cw >= 16 * s) {
                        int32_t text_w = (int32_t)ui_strlen(lbuf) * NOMOS_FONT_W * s;
                        int32_t tx     = (text_w + 12 * s < cw) ? (cx + (cw - text_w) / 2) : (cx + 6 * s);
                        nomos_fb_draw_text_clipped_s(
                            fb_rgba, fb_w, fb_h, &client_clip, tx, cy + 4 * s, cw - 8 * s, lbuf, th.text_fg, s);
                    }
                }
                drawn++;
            }
        }

        /* Draw diagonal bottom-right corner resize grip in Float mode */
        if (desktop_chrome && (!comp->wm_enabled || comp->wm_mode == NOMOS_WM_FLOAT) && ww > 64 * s && wh > 64 * s) {
            uint32_t rc = is_focus ? th.accent : th.win_border;
            for (int32_t k = 0; k < 3; ++k) {
                int32_t len = (3 - k) * 4 * s;
                fill_rect(fb_rgba, fb_w, fb_h, wx + ww - 4 * s - len, wy + wh - (4 + k * 4) * s, len, s, rc);
            }
        }
    }
    if (widgets_drawn_out != NULL) {
        *widgets_drawn_out = drawn;
    }
    return NOMOS_OK;
}

nomos_status_t nomos_compositor_render_rgba(const nomos_compositor_t* comp,
                                            nomos_theme_id_t          theme_id,
                                            uint32_t*                 fb_rgba,
                                            uint32_t                  fb_w,
                                            uint32_t                  fb_h,
                                            uint32_t*                 widgets_drawn_out) {
    return render_windows_internal(comp, theme_id, -1, -1, 0U, false, 1, fb_rgba, fb_w, fb_h, widgets_drawn_out);
}

nomos_status_t nomos_compositor_render_desktop(const nomos_compositor_t* comp,
                                               nomos_theme_id_t          theme_id,
                                               const char*               status_left,
                                               const char*               status_right,
                                               int32_t                   cursor_x,
                                               int32_t                   cursor_y,
                                               bool                      cursor_down,
                                               uint32_t                  anim_tick,
                                               uint32_t*                 fb_rgba,
                                               uint32_t                  fb_w,
                                               uint32_t                  fb_h,
                                               uint32_t*                 widgets_drawn_out) {
    int32_t        s  = (fb_w >= 1600U) ? 2 : 1;
    nomos_status_t st = render_windows_internal(
        comp, theme_id, cursor_x, cursor_y, anim_tick, true, s, fb_rgba, fb_w, fb_h, widgets_drawn_out);
    if (st != NOMOS_OK) {
        return st;
    }
    nomos_ui_theme_t th = nomos_ui_get_theme(theme_id);

    /* Top OS System Bar (26 * s px) with clickable Workspaces 1..4 & Tiled/Float Mode Pills */
    fill_rect(fb_rgba, fb_w, fb_h, 0, 0, (int32_t)fb_w, 26 * s, th.header_bg);
    fill_rect(fb_rgba, fb_w, fb_h, 0, 26 * s, (int32_t)fb_w, s, th.accent);

    if (comp->wm_enabled && fb_w >= 640U) {
        static const char WS_LABELS[4][10] = {"1:Split", "2:Shell", "3:Bred", "4:Studio"};
        if (status_left != NULL) {
            nomos_fb_draw_text_scaled(fb_rgba, fb_w, fb_h, 12 * s, 5 * s, 118 * s, status_left, th.text_fg, s);
        }
        for (uint32_t p = 0U; p < 6U; ++p) {
            int32_t     pw  = 0;
            int32_t     px  = comp_topbar_pill_x(s, p, &pw);
            int32_t     py  = 3 * s;
            int32_t     ph  = 20 * s;
            bool        sel = (p < 4U) && (comp->active_workspace == p);
            bool        hov = (cursor_x >= px && cursor_x < px + pw && cursor_y >= py && cursor_y < py + ph);
            const char* lbl = NULL;
            if (p < 4U) {
                lbl = WS_LABELS[p];
            } else if (p == 4U) {
                lbl = (comp->wm_mode == NOMOS_WM_TILED) ? "WM: Tiled" : "WM: Float";
            } else {
                lbl = "Focus >";
            }
            uint32_t bg = sel ? th.accent : (hov ? th.win_bg : th.widget_bg);
            fill_rect(fb_rgba, fb_w, fb_h, px, py, pw, ph, bg);
            stroke_rect_clipped(
                fb_rgba, fb_w, fb_h, NULL, px, py, pw, ph, s, (sel || hov) ? th.text_fg : th.win_border);
            int32_t tw = (int32_t)ui_strlen(lbl) * NOMOS_FONT_W * s;
            int32_t tx = px + (pw - tw) / 2;
            nomos_fb_draw_text_scaled(
                fb_rgba, fb_w, fb_h, tx, py + 2 * s, pw - 4 * s, lbl, sel ? 0xFFFFFFFFU : th.text_fg, s);
        }
    } else if (status_left != NULL) {
        nomos_fb_draw_text_scaled(
            fb_rgba, fb_w, fb_h, 12 * s, 5 * s, (int32_t)fb_w / 2 + 120 * s, status_left, th.text_fg, s);
    }
    if (status_right != NULL) {
        int32_t rw = (int32_t)ui_strlen(status_right) * NOMOS_FONT_W * s;
        int32_t rx = (int32_t)fb_w - rw - 12 * s;
        if (rx > 0) {
            nomos_fb_draw_text_scaled(fb_rgba, fb_w, fb_h, rx, 5 * s, rw + 8 * s, status_right, th.accent, s);
        }
    }

    nomos_fb_draw_cursor_scaled(fb_rgba, fb_w, fb_h, cursor_x, cursor_y, cursor_down, s);
    return NOMOS_OK;
}
