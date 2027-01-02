#include "ui_internal.h"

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
