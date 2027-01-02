#include "ui_internal.h"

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

    const void* tb = (buf_v != NULL && buf_v->kind == (uint8_t)NDRON_CAP)
                         ? nomos_ui_comp_resolve_buffer_cap(comp, buf_v->sym_or_len)
                         : NULL;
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
            if (nomos_ui_comp_win_on_active_ws(comp, sl) &&
                nomos_ui_comp_read_win_frame(comp, sl, NULL, NULL, NULL, &wx, &wy, &ww, &wh)) {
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
        uint32_t n = nomos_ui_comp_collect_ws_windows(comp, vis);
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
        if (!nomos_ui_comp_win_on_active_ws(comp, sl)) {
            continue;
        }
        const void* arena  = NULL;
        int32_t     base_x = 0;
        int32_t     base_y = 0;
        int32_t     wx     = 0;
        int32_t     wy     = 0;
        int32_t     ww     = 0;
        int32_t     wh     = 0;
        if (!nomos_ui_comp_read_win_frame(comp, sl, &arena, &base_x, &base_y, &wx, &wy, &ww, &wh)) {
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
            int32_t     px  = nomos_ui_comp_topbar_pill_x(s, p, &pw);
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
