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
    size_t n = len < (cap - 1U) ? len : (cap - 1U);
    for (size_t i = 0U; i < n; ++i) {
        dst[i] = src[i];
    }
    dst[n] = '\0';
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
            .accent     = 0xFF00FFCC,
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
}

void nomos_ui_begin(nomos_ui_client_t* ui, const char* window_title, int32_t x, int32_t y, int32_t w, int32_t h) {
    ui->window_title    = window_title != NULL ? window_title : "Window";
    ui->win_x           = x;
    ui->win_y           = y;
    ui->win_w           = w;
    ui->win_h           = h;
    ui->layout_cursor_y = y + 28; /* 24px header + 4px top margin */
    ui->widget_count    = 0U;
    ui->intent_count    = 0U;

    /* Drain incoming `^UiIntent` messages from user input or authorized AI agents */
    if (ui->intent_recv_ep != NOMOS_CAP_INVALID) {
        nomos_ipc_msg_t msg;
        while (ui->intent_count < 8U &&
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

bool nomos_ui_button(nomos_ui_client_t* ui, const char* id_kw, const char* label) {
    bool triggered = false;
    for (uint32_t i = 0U; i < ui->intent_count; ++i) {
        if (ui->intents[i].valid && ui_streq(ui->intents[i].target_kw, id_kw) &&
            ui_streq(ui->intents[i].op, "invoke")) {
            triggered = true;
        }
    }
    if (ui->widget_count < NOMOS_UI_MAX_WIDGETS) {
        nomos_ui_widget_spec_t* w = &ui->widgets[ui->widget_count++];
        ui_zero(w, sizeof(*w));
        w->role  = "button";
        w->id_kw = id_kw[0] == ':' ? (id_kw + 1U) : id_kw;
        w->label = label;
        w->val   = triggered ? 1 : 0;
        w->x     = ui->win_x + 8;
        w->y     = ui->layout_cursor_y;
        w->w     = ui->win_w - 16;
        w->h     = 24;
        ui->layout_cursor_y += 28;
    }
    return triggered;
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
        nomos_ui_widget_spec_t* w = &ui->widgets[ui->widget_count++];
        ui_zero(w, sizeof(*w));
        w->role    = "slider";
        w->id_kw   = id_kw[0] == ':' ? (id_kw + 1U) : id_kw;
        w->label   = label;
        w->val     = *val_inout;
        w->min_val = min_val;
        w->max_val = max_val;
        w->x       = ui->win_x + 8;
        w->y       = ui->layout_cursor_y;
        w->w       = ui->win_w - 16;
        w->h       = 24;
        ui->layout_cursor_y += 28;
    }
    return changed;
}

void nomos_ui_text_editor(nomos_ui_client_t* ui,
                          const char*        id_kw,
                          uint32_t           buffer_cap_slot_idx,
                          int64_t            cursor_line) {
    if (ui->widget_count < NOMOS_UI_MAX_WIDGETS) {
        nomos_ui_widget_spec_t* w = &ui->widgets[ui->widget_count++];
        ui_zero(w, sizeof(*w));
        w->role     = "text-editor";
        w->id_kw    = id_kw[0] == ':' ? (id_kw + 1U) : id_kw;
        w->label    = "TextBuffer";
        w->val      = cursor_line;
        w->x        = ui->win_x + 8;
        w->y        = ui->layout_cursor_y;
        w->w        = ui->win_w - 16;
        w->h        = 64;
        w->cap_slot = buffer_cap_slot_idx;
        w->has_cap  = true;
        ui->layout_cursor_y += 68;
    }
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
        nomos_ui_widget_spec_t* w = &ui->widgets[ui->widget_count++];
        ui_zero(w, sizeof(*w));
        w->role     = "canvas";
        w->id_kw    = id_kw[0] == ':' ? (id_kw + 1U) : id_kw;
        w->label    = spirv_words != NULL ? "spirv-canvas" : "2d-canvas";
        w->val      = (int64_t)spirv_word_count;
        w->x        = ui->win_x + 8;
        w->y        = ui->layout_cursor_y;
        w->w        = w_px;
        w->h        = h_px;
        w->aux_rgba = clear_rgba;
        ui->layout_cursor_y += h_px + 4;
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
        ndron_set_bytes_kind(&b, kv_val_off(w_kv, 2U), NDRON_STRING, ws->label, (uint32_t)ui_strlen(ws->label));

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

/* ---------------- Compositor & AI Agent Bus ---------------- */

void nomos_compositor_init(nomos_compositor_t* comp, nomos_kernel_t* k, uint32_t comp_pid) {
    if (comp == NULL) {
        return;
    }
    ui_zero(comp, sizeof(*comp));
    comp->kernel   = k;
    comp->comp_pid = comp_pid;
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

    /* Move arena from agent -> compositor -> target window's event mailbox */
    nomos_cap_t relay_a = NOMOS_CAP_INVALID;
    nomos_cap_t relay_b = NOMOS_CAP_INVALID;
    st                  = nomos_sys_chan_create(comp->kernel, agent_pid, 2U, &relay_a, &relay_b);
    if (st != NOMOS_OK) {
        return st;
    }
    nomos_cap_t comp_rx_ep = relay_b;
    if (agent_pid != comp->comp_pid) {
        st = nomos_sys_chan_grant_ep(comp->kernel, agent_pid, relay_b, comp->comp_pid, &comp_rx_ep);
        if (st != NOMOS_OK) {
            return st;
        }
    }
    st = nomos_sys_chan_send(comp->kernel, agent_pid, relay_a, intent_dron_arena_cap, NOMOS_XFER_MOVE, NULL, 0U);
    if (st != NOMOS_OK) {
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

static void
fill_rect(uint32_t* fb, uint32_t fb_w, uint32_t fb_h, int32_t x, int32_t y, int32_t w, int32_t h, uint32_t rgba) {
    if (w <= 0 || h <= 0) {
        return;
    }
    int32_t x0 = x < 0 ? 0 : x;
    int32_t y0 = y < 0 ? 0 : y;
    int32_t x1 = (x + w) > (int32_t)fb_w ? (int32_t)fb_w : (x + w);
    int32_t y1 = (y + h) > (int32_t)fb_h ? (int32_t)fb_h : (y + h);
    for (int32_t py = y0; py < y1; ++py) {
        uint32_t* row = fb + (uint32_t)py * fb_w;
        for (int32_t px = x0; px < x1; ++px) {
            row[px] = rgba;
        }
    }
}

nomos_status_t nomos_compositor_render_rgba(const nomos_compositor_t* comp,
                                            nomos_theme_id_t          theme_id,
                                            uint32_t*                 fb_rgba,
                                            uint32_t                  fb_w,
                                            uint32_t                  fb_h,
                                            uint32_t*                 widgets_drawn_out) {
    if (comp == NULL || fb_rgba == NULL || fb_w == 0U || fb_h == 0U) {
        return NOMOS_ERR_NULL;
    }
    nomos_ui_theme_t th = nomos_ui_get_theme(theme_id);
    fill_rect(fb_rgba, fb_w, fb_h, 0, 0, (int32_t)fb_w, (int32_t)fb_h, th.desktop_bg);

    uint32_t drawn = 0U;
    for (uint32_t s = 1U; s < NOMOS_UI_MAX_WINDOWS; ++s) {
        if (!comp->windows[s].active) {
            continue;
        }
        const void* arena = NULL;
        if (nomos_sys_slot_read_latest(comp->kernel, comp->comp_pid, comp->windows[s].slot_read_cap, &arena, NULL) !=
            NOMOS_OK) {
            continue;
        }
        const ndron_val_t* fmap   = ndron_tagged_inner(ndron_root(arena));
        const ndron_val_t* bounds = ndron_map_get_kw(arena, fmap, ":bounds");
        if (bounds == NULL || bounds->sym_or_len < 4U) {
            continue;
        }
        int32_t wx = (int32_t)ndron_list_get(bounds, 0U)->as.i64;
        int32_t wy = (int32_t)ndron_list_get(bounds, 1U)->as.i64;
        int32_t ww = (int32_t)ndron_list_get(bounds, 2U)->as.i64;
        int32_t wh = (int32_t)ndron_list_get(bounds, 3U)->as.i64;

        /* Window border, body, and header chrome */
        fill_rect(fb_rgba, fb_w, fb_h, wx - 1, wy - 1, ww + 2, wh + 2, th.win_border);
        fill_rect(fb_rgba, fb_w, fb_h, wx, wy, ww, wh, th.win_bg);
        fill_rect(fb_rgba, fb_w, fb_h, wx, wy, ww, 24, th.header_bg);

        const ndron_val_t* widgets = ndron_map_get_kw(arena, fmap, ":widgets");
        if (widgets == NULL || widgets->kind != (uint8_t)NDRON_LIST) {
            continue;
        }
        for (uint32_t i = 0U; i < widgets->sym_or_len; ++i) {
            const ndron_val_t* wmap   = ndron_tagged_inner(ndron_list_get(widgets, i));
            const ndron_val_t* wb     = ndron_map_get_kw(arena, wmap, ":bounds");
            const ndron_val_t* role_v = ndron_map_get_kw(arena, wmap, ":role");
            const ndron_val_t* val_v  = ndron_map_get_kw(arena, wmap, ":value");
            const ndron_val_t* rng_v  = ndron_map_get_kw(arena, wmap, ":range");
            if (wb == NULL || wb->sym_or_len < 4U || role_v == NULL) {
                continue;
            }
            int32_t     cx   = (int32_t)ndron_list_get(wb, 0U)->as.i64;
            int32_t     cy   = (int32_t)ndron_list_get(wb, 1U)->as.i64;
            int32_t     cw   = (int32_t)ndron_list_get(wb, 2U)->as.i64;
            int32_t     ch   = (int32_t)ndron_list_get(wb, 3U)->as.i64;
            const char* role = ndron_sym_lookup(arena, role_v->sym_or_len, NULL);

            if (ui_streq(role, "canvas") && rng_v != NULL && rng_v->sym_or_len >= 3U) {
                uint32_t canvas_bg = (uint32_t)ndron_list_get(rng_v, 2U)->as.i64;
                fill_rect(fb_rgba, fb_w, fb_h, cx, cy, cw, ch, canvas_bg != 0U ? canvas_bg : th.accent);
            } else if (ui_streq(role, "slider") && rng_v != NULL && rng_v->sym_or_len >= 2U) {
                fill_rect(fb_rgba, fb_w, fb_h, cx, cy, cw, ch, th.widget_bg);
                int64_t lo  = ndron_list_get(rng_v, 0U)->as.i64;
                int64_t hi  = ndron_list_get(rng_v, 1U)->as.i64;
                int64_t cur = val_v != NULL ? val_v->as.i64 : lo;
                if (hi > lo && cur > lo) {
                    int32_t fill_w = (int32_t)(((cur - lo) * cw) / (hi - lo));
                    fill_rect(fb_rgba, fb_w, fb_h, cx, cy, fill_w, ch, th.accent);
                }
            } else {
                uint32_t bg = (val_v != NULL && val_v->as.i64 != 0) ? th.accent : th.widget_bg;
                fill_rect(fb_rgba, fb_w, fb_h, cx, cy, cw, ch, bg);
            }
            drawn++;
        }
    }
    if (widgets_drawn_out != NULL) {
        *widgets_drawn_out = drawn;
    }
    return NOMOS_OK;
}
