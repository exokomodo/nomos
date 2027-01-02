#include <nomos/aot_x86_64.h>
#include <nomos/bred.h>
#include <nomos/lang_nir.h>
#include <nomos/ui.h>
#include <nomos/vecfont.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(cond)                                                                  \
    do {                                                                             \
        if (!(cond)) {                                                               \
            fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #cond); \
            exit(1);                                                                 \
        }                                                                            \
    } while (0)

static uint8_t g_m10_slabs[48U * NDRON_ARENA_QUANTUM] __attribute__((aligned(NDRON_ARENA_QUANTUM)));

/* Helpers to synthesize a valid big-endian SFNT TrueType (.ttf) font with a quadratic Bézier glyph */
typedef struct ttf_wbuf {
    uint8_t data[2048];
    size_t  len;
} ttf_wbuf_t;

static void w_u8(ttf_wbuf_t* b, uint8_t v) { b->data[b->len++] = v; }
static void w_u16(ttf_wbuf_t* b, uint16_t v) {
    w_u8(b, (uint8_t)(v >> 8U));
    w_u8(b, (uint8_t)v);
}
static void w_i16(ttf_wbuf_t* b, int16_t v) { w_u16(b, (uint16_t)v); }
static void w_u32(ttf_wbuf_t* b, uint32_t v) {
    w_u16(b, (uint16_t)(v >> 16U));
    w_u16(b, (uint16_t)v);
}
static void w_zeros(ttf_wbuf_t* b, size_t n) {
    memset(b->data + b->len, 0, n);
    b->len += n;
}
static void w_pad4(ttf_wbuf_t* b) {
    while ((b->len & 3U) != 0U) {
        w_u8(b, 0U);
    }
}

static size_t build_test_sfnt_ttf(uint8_t* out, size_t cap) {
    /* 7 required SFNT tables: cmap, glyf, head, hhea, hmtx, loca, maxp */
    ttf_wbuf_t head = {0}, hhea = {0}, maxp = {0}, hmtx = {0}, loca = {0}, glyf = {0}, cmap = {0};

    /* head (54B): unitsPerEm=1000 at +18, indexToLocFormat=0 (short) at +50 */
    w_zeros(&head, 54U);
    head.data[18] = (uint8_t)(1000U >> 8U);
    head.data[19] = (uint8_t)(1000U & 0xFFU);

    /* hhea (36B): ascent=800 (+4), descent=-200 (+6), numOfLongHorMetrics=2 (+34) */
    w_zeros(&hhea, 36U);
    hhea.data[4]  = (uint8_t)(800 >> 8);
    hhea.data[5]  = (uint8_t)(800 & 0xFF);
    hhea.data[6]  = (uint8_t)(((uint16_t)(int16_t)-200) >> 8U);
    hhea.data[7]  = (uint8_t)(((uint16_t)(int16_t)-200) & 0xFFU);
    hhea.data[34] = 0U;
    hhea.data[35] = 2U;

    /* maxp (6B): numGlyphs=2 */
    w_u32(&maxp, 0x00005000U);
    w_u16(&maxp, 2U);

    /* hmtx: glyph 0 (adv=600, lsb=0), glyph 1 'A' (adv=700, lsb=50) */
    w_u16(&hmtx, 600U);
    w_i16(&hmtx, 0);
    w_u16(&hmtx, 700U);
    w_i16(&hmtx, 50);

    /* glyf: glyph 0 empty; glyph 1 has 1 contour with diagonal + quadratic Bézier arch! */
    /* Points: (80, 0) on, (350, 820) off-curve control, (620, 0) on */
    w_i16(&glyf, 1); /* nContours = 1 */
    w_i16(&glyf, 80);
    w_i16(&glyf, 0);
    w_i16(&glyf, 620);
    w_i16(&glyf, 800);
    w_u16(&glyf, 2U); /* endPtsOfContours[0] = 2 (3 points) */
    w_u16(&glyf, 0U); /* instructionLength = 0 */
    w_u8(&glyf, 0x01U);
    w_u8(&glyf, 0x00U); /* off-curve quadratic control point! */
    w_u8(&glyf, 0x01U);
    /* X deltas: 80, +270 (350), +270 (620) */
    w_i16(&glyf, 80);
    w_i16(&glyf, 270);
    w_i16(&glyf, 270);
    /* Y deltas: 0, +820 (820), -820 (0) */
    w_i16(&glyf, 0);
    w_i16(&glyf, 820);
    w_i16(&glyf, -820);
    if ((glyf.len & 1U) != 0U) {
        w_u8(&glyf, 0U);
    }

    /* loca (short format: offsets / 2): glyph 0 -> [0, 0), glyph 1 -> [0, glyf.len) */
    w_u16(&loca, 0U);
    w_u16(&loca, 0U);
    w_u16(&loca, (uint16_t)(glyf.len / 2U));

    /* cmap format 4 mapping 'A' (65) -> glyph 1 */
    w_u16(&cmap, 0U);
    w_u16(&cmap, 1U);
    w_u16(&cmap, 3U);
    w_u16(&cmap, 1U);
    w_u32(&cmap, 12U);
    /* Subtable format 4 with 2 segments: [65..65] delta=-64 -> gid 1, [0xFFFF..0xFFFF] */
    w_u16(&cmap, 4U);
    w_u16(&cmap, 32U);
    w_u16(&cmap, 0U);
    w_u16(&cmap, 4U); /* segCountX2 = 4 */
    w_u16(&cmap, 4U);
    w_u16(&cmap, 1U);
    w_u16(&cmap, 0U);
    w_u16(&cmap, 65U);
    w_u16(&cmap, 0xFFFFU);
    w_u16(&cmap, 0U); /* reservedPad */
    w_u16(&cmap, 65U);
    w_u16(&cmap, 0xFFFFU);
    w_i16(&cmap, -64);
    w_i16(&cmap, 1);
    w_u16(&cmap, 0U);
    w_u16(&cmap, 0U);

    const uint32_t tags[7] = {
        0x636D6170U, 0x676C7966U, 0x68656164U, 0x68686561U, 0x686D7478U, 0x6C6F6361U, 0x6D617870U};
    const ttf_wbuf_t* tbls[7] = {&cmap, &glyf, &head, &hhea, &hmtx, &loca, &maxp};

    ttf_wbuf_t sfnt = {0};
    w_u32(&sfnt, 0x00010000U);
    w_u16(&sfnt, 7U);
    w_u16(&sfnt, 64U);
    w_u16(&sfnt, 2U);
    w_u16(&sfnt, 48U);
    size_t dir_off = sfnt.len;
    w_zeros(&sfnt, 7U * 16U);

    for (size_t i = 0U; i < 7U; ++i) {
        w_pad4(&sfnt);
        uint32_t off = (uint32_t)sfnt.len;
        uint32_t len = (uint32_t)tbls[i]->len;
        memcpy(sfnt.data + sfnt.len, tbls[i]->data, len);
        sfnt.len += len;
        uint8_t* rec = sfnt.data + dir_off + i * 16U;
        rec[0]       = (uint8_t)(tags[i] >> 24U);
        rec[1]       = (uint8_t)(tags[i] >> 16U);
        rec[2]       = (uint8_t)(tags[i] >> 8U);
        rec[3]       = (uint8_t)tags[i];
        rec[8]       = (uint8_t)(off >> 24U);
        rec[9]       = (uint8_t)(off >> 16U);
        rec[10]      = (uint8_t)(off >> 8U);
        rec[11]      = (uint8_t)off;
        rec[12]      = (uint8_t)(len >> 24U);
        rec[13]      = (uint8_t)(len >> 16U);
        rec[14]      = (uint8_t)(len >> 8U);
        rec[15]      = (uint8_t)len;
    }
    w_pad4(&sfnt);
    CHECK(sfnt.len <= cap);
    memcpy(out, sfnt.data, sfnt.len);
    return sfnt.len;
}

static void test_sfnt_truetype_and_subpixel_vecfont(void) {
    uint8_t ttf_raw[2048];
    size_t  ttf_len = build_test_sfnt_ttf(ttf_raw, sizeof(ttf_raw));

    /* Wrap `.ttf` inside a zero-parse DRON v2 `^Font {:name "NomosArch" :ttf <bytes>}` arena */
    uint8_t         font_arena[NDRON_ARENA_QUANTUM] __attribute__((aligned(16)));
    ndron_builder_t b;
    CHECK(ndron_builder_init(&b, font_arena, sizeof(font_arena)) == NDRON_OK);
    uint32_t root = 0U, fmap = 0U, kv = 0U;
    ndron_alloc_slots(&b, 1U, &root);
    ndron_set_tagged(&b, root, "Font", 4U, &fmap);
    ndron_set_map(&b, fmap, 2U, &kv);
    ndron_set_sym_kind(&b, kv + 0U, NDRON_KEYWORD, "name", 4U);
    ndron_set_bytes_kind(&b, kv + 16U, NDRON_STRING, "NomosArch", 9U);
    ndron_set_sym_kind(&b, kv + 32U, NDRON_KEYWORD, "ttf", 3U);
    ndron_set_bytes_kind(&b, kv + 48U, NDRON_BYTES, ttf_raw, (uint32_t)ttf_len);
    CHECK(ndron_builder_finish(&b, root, NULL, NULL) == NDRON_OK);

    nomos_ttf_font_t font;
    CHECK(nomos_ttf_from_dron(font_arena, sizeof(font_arena), &font) == NOMOS_TTF_OK);
    uint32_t gid = nomos_ttf_find_glyph(&font, 'A');
    CHECK(gid == 1U);
    int32_t adv = 0, lsb = 0;
    nomos_ttf_glyph_hmetrics(&font, gid, &adv, &lsb);
    CHECK(adv == 700 && lsb == 50);

    uint8_t alpha[24 * 24];
    CHECK(nomos_ttf_rasterize_glyph(&font, gid, 20, alpha, 24, 24, 24));
    uint32_t full_cov = 0U;
    uint32_t aa_edge  = 0U;
    for (size_t i = 0U; i < sizeof(alpha); ++i) {
        if (alpha[i] == 255U) {
            full_cov++;
        } else if (alpha[i] > 0U) {
            aa_edge++;
        }
    }
    /* Quadratic Bézier arch must produce BOTH solid interior pixels (255) AND smooth AA edge pixels! */
    CHECK(full_cov > 15U && aa_edge > 10U);

    /* Built-in Retina subpixel vector atlas produces multi-level AA coverage on curved glyphs ('O') */
    uint32_t retina_aa = 0U;
    for (int32_t y = 0; y < 32; ++y) {
        for (int32_t x = 0; x < 16; ++x) {
            uint8_t a = nomos_vecfont_sample_alpha('O', x, y, 2);
            if (a > 0U && a < 255U) {
                retina_aa++;
            }
        }
    }
    CHECK(retina_aa >= 8U);
}

static void test_draggable_z_ordered_windows_and_bred_ide(void) {
    nomos_kernel_t k;
    uint32_t       init_pid = 0U;
    CHECK(nomos_kernel_init(&k, g_m10_slabs, 48U, &init_pid) == NOMOS_OK);

    uint32_t comp_pid = 0U, win1_pid = 0U, bred_pid = 0U;
    CHECK(nomos_sys_spawn(&k, init_pid, "compositor", NOMOS_CAP_INVALID, NOMOS_XFER_MOVE, &comp_pid, NULL, NULL) ==
          NOMOS_OK);
    CHECK(nomos_sys_spawn(&k, init_pid, "shell-win", NOMOS_CAP_INVALID, NOMOS_XFER_MOVE, &win1_pid, NULL, NULL) ==
          NOMOS_OK);
    CHECK(nomos_sys_spawn(&k, init_pid, "bred-ide", NOMOS_CAP_INVALID, NOMOS_XFER_MOVE, &bred_pid, NULL, NULL) ==
          NOMOS_OK);

    nomos_compositor_t comp;
    nomos_compositor_init(&comp, &k, comp_pid);

    /* Register Window 1 (at x=20, y=20, w=180, h=140) */
    nomos_cap_t w1_sw = 0, w1_sr = 0, w1_cr = 0, w1_es = 0, w1_eb = 0, w1_er = 0;
    CHECK(nomos_sys_slot_create(&k, win1_pid, &w1_sw, &w1_sr) == NOMOS_OK);
    CHECK(nomos_sys_slot_share_reader(&k, win1_pid, w1_sr, comp_pid, &w1_cr) == NOMOS_OK);
    CHECK(nomos_sys_chan_create(&k, comp_pid, 8U, &w1_es, &w1_eb) == NOMOS_OK);
    CHECK(nomos_sys_chan_grant_ep(&k, comp_pid, w1_eb, win1_pid, &w1_er) == NOMOS_OK);
    CHECK(nomos_compositor_register_window(&comp, win1_pid, w1_cr, w1_es, NULL, NULL) == NOMOS_OK);
    nomos_ui_client_t ui1;
    nomos_ui_client_init(&ui1, &k, win1_pid, w1_sw, w1_er);

    /* Register Window 2 (`Bred`, overlapping Window 1 at x=60, y=40, w=220, h=170) + `^TextBuffer` slot! */
    nomos_cap_t w2_sw = 0, w2_sr = 0, w2_cr = 0, w2_es = 0, w2_eb = 0, w2_er = 0;
    CHECK(nomos_sys_slot_create(&k, bred_pid, &w2_sw, &w2_sr) == NOMOS_OK);
    CHECK(nomos_sys_slot_share_reader(&k, bred_pid, w2_sr, comp_pid, &w2_cr) == NOMOS_OK);
    CHECK(nomos_sys_chan_create(&k, comp_pid, 8U, &w2_es, &w2_eb) == NOMOS_OK);
    CHECK(nomos_sys_chan_grant_ep(&k, comp_pid, w2_eb, bred_pid, &w2_er) == NOMOS_OK);
    CHECK(nomos_compositor_register_window(&comp, bred_pid, w2_cr, w2_es, NULL, NULL) == NOMOS_OK);
    nomos_ui_client_t ui2;
    nomos_ui_client_init(&ui2, &k, bred_pid, w2_sw, w2_er);

    nomos_cap_t tb_sw = 0, tb_sr = 0, tb_cr = 0;
    CHECK(nomos_sys_slot_create(&k, bred_pid, &tb_sw, &tb_sr) == NOMOS_OK);
    CHECK(nomos_sys_slot_share_reader(&k, bred_pid, tb_sr, comp_pid, &tb_cr) == NOMOS_OK);

    /* 1. Exercise Bred live editing, smart indentation, and 64-step delta Undo/Redo */
    nomos_bred_t bred;
    nomos_bred_init(&bred, "live.c", NOMOS_BRED_LANG_C23);
    nomos_bred_set_text(&bred, "long sq(long x) {");
    nomos_bred_move_eol(&bred);
    CHECK(nomos_bred_handle_key(&bred, '\n'));
    /* Smart indent after `{` automatically inserted 2 leading spaces on line 1! */
    CHECK(bred.cursor_line == 1U && bred.cursor_col == 2U);
    const char* body = "return x * x;\n}";
    for (size_t i = 0U; body[i] != '\0'; ++i) {
        CHECK(nomos_bred_handle_key(&bred, body[i]));
    }
    /* Type a stray character, undo it with Ctrl+Z (0x1A), verify redo/undo integrity */
    CHECK(nomos_bred_handle_key(&bred, '?'));
    CHECK(nomos_bred_handle_key(&bred, 0x1A /* Ctrl+Z */));

    char         src_out[512];
    size_t       src_len = nomos_bred_to_string(&bred, src_out, sizeof(src_out));
    nir_module_t mod;
    CHECK(nomos_c2nir_compile(src_out, src_len, &mod, NULL, 0U, NULL) == NOMOS_LANG_OK);
    nomos_code_arena_t wx;
    CHECK(nomos_aot_mint_wx_host(&mod, &wx) == NOMOS_AOT_OK);
    typedef int64_t (*fn1_t)(int64_t);
    fn1_t fn = NULL;
    memcpy(&fn, &wx.rx_base, sizeof(fn));
    CHECK(fn(13) == 169);
    nomos_aot_free_code_arena(&wx);

    CHECK(nomos_bred_publish_slot(&bred, &k, bred_pid, tb_sw, NULL) == NOMOS_OK);

    /* Publish initial frames for Window 1 and overlapping Window 2 (top of Z-order = slot 2) */
    nomos_ui_begin(&ui1, "Shell", 20, 20, 180, 140);
    (void)nomos_ui_button(&ui1, ":w1-btn", "Shell Action");
    CHECK(nomos_ui_end(&ui1, NULL) == NOMOS_OK);

    nomos_ui_begin(&ui2, "Bred Live IDE", 60, 40, 220, 170);
    (void)nomos_ui_text_editor_ex(&ui2, ":editor", nomos_cap_slot(tb_cr), 110, NULL, NULL);
    CHECK(nomos_ui_end(&ui2, NULL) == NOMOS_OK);

    CHECK(nomos_compositor_top_window(&comp) == 2U);

    /* 2. Click inside Window 1's exposed left strip (x=30, y=58) -> brings Window 1 to top AND clicks button! */
    bool handled = false;
    CHECK(nomos_compositor_pointer_event(&comp, 30, 58, true, true, &handled) == NOMOS_OK && handled);
    CHECK(nomos_compositor_pointer_event(&comp, 30, 58, false, false, NULL) == NOMOS_OK);
    CHECK(nomos_compositor_top_window(&comp) == 1U);

    nomos_ui_begin(&ui1, "Shell", 20, 20, 180, 140);
    CHECK(nomos_ui_button(&ui1, ":w1-btn", "Shell Action"));
    CHECK(nomos_ui_end(&ui1, NULL) == NOMOS_OK);

    /* 3. Press & drag Window 2's exposed right titlebar (x=230, y=48) to move Window 2 by (+40, +30)! */
    CHECK(nomos_compositor_pointer_event(&comp, 230, 48, true, true, &handled) == NOMOS_OK && handled);
    CHECK(nomos_compositor_top_window(&comp) == 2U);
    CHECK(nomos_compositor_pointer_event(&comp, 270, 78, true, false, &handled) == NOMOS_OK && handled);
    CHECK(nomos_compositor_pointer_event(&comp, 270, 78, false, false, NULL) == NOMOS_OK);

    int32_t new_wx = 0, new_wy = 0;
    CHECK(nomos_compositor_window_pos(&comp, 2U, &new_wx, &new_wy));
    CHECK(new_wx == 100 && new_wy == 70);

    /* 4. Click inside Window 2's moved text-editor widget -> delivers `:set-cursor` at new coordinates! */
    CHECK(nomos_compositor_pointer_event(&comp, 175, 130, true, true, &handled) == NOMOS_OK && handled);
    uint32_t clk_ln = 99U, clk_col = 99U;
    nomos_ui_begin(&ui2, "Bred Live IDE", 60, 40, 220, 170);
    CHECK(nomos_ui_text_editor_ex(&ui2, ":editor", nomos_cap_slot(tb_cr), 110, &clk_ln, &clk_col));
    CHECK(clk_ln == 1U && clk_col >= 1U);
    CHECK(nomos_ui_end(&ui2, NULL) == NOMOS_OK);

    /* 5. Render full overlapping desktop with syntax-highlighted Bred `^TextBuffer` */
    uint32_t fb[360 * 260];
    uint32_t drawn = 0U;
    CHECK(nomos_compositor_render_desktop(
              &comp, NOMOS_THEME_MIDNIGHT, "NOMOS M10", "Bred Active", 150, 120, false, 0U, fb, 360U, 260U, &drawn) ==
          NOMOS_OK);
    CHECK(drawn == 2U);
}

static void test_window_clipping_tiling_wm_and_workspaces(void) {
    nomos_kernel_t k;
    uint32_t       init_pid = 0U;
    CHECK(nomos_kernel_init(&k, g_m10_slabs, 48U, &init_pid) == NOMOS_OK);

    uint32_t comp_pid = 0U, w1_pid = 0U, w2_pid = 0U;
    CHECK(nomos_sys_spawn(&k, init_pid, "comp", NOMOS_CAP_INVALID, NOMOS_XFER_MOVE, &comp_pid, NULL, NULL) ==
          NOMOS_OK);
    CHECK(nomos_sys_spawn(&k, init_pid, "nsh-w", NOMOS_CAP_INVALID, NOMOS_XFER_MOVE, &w1_pid, NULL, NULL) == NOMOS_OK);
    CHECK(nomos_sys_spawn(&k, init_pid, "bred-w", NOMOS_CAP_INVALID, NOMOS_XFER_MOVE, &w2_pid, NULL, NULL) ==
          NOMOS_OK);

    nomos_compositor_t comp;
    nomos_compositor_init(&comp, &k, comp_pid);

    nomos_cap_t s1w = 0, s1r = 0, s1c = 0, e1s = 0, e1b = 0, e1r = 0;
    CHECK(nomos_sys_slot_create(&k, w1_pid, &s1w, &s1r) == NOMOS_OK);
    CHECK(nomos_sys_slot_share_reader(&k, w1_pid, s1r, comp_pid, &s1c) == NOMOS_OK);
    CHECK(nomos_sys_chan_create(&k, comp_pid, 8U, &e1s, &e1b) == NOMOS_OK);
    CHECK(nomos_sys_chan_grant_ep(&k, comp_pid, e1b, w1_pid, &e1r) == NOMOS_OK);
    CHECK(nomos_compositor_register_window(&comp, w1_pid, s1c, e1s, NULL, NULL) == NOMOS_OK);
    nomos_ui_client_t ui1;
    nomos_ui_client_init(&ui1, &k, w1_pid, s1w, e1r);

    /* 1. Strict client-interior pixel clipping: 10 wide labels inside a 110x70 window MUST NOT bleed outside! */
    const int32_t wx = 40, wy = 40, ww = 110, wh = 70;
    nomos_ui_begin(&ui1, "Clipped Shell", wx, wy, ww, wh);
    for (int i = 0; i < 10; ++i) {
        nomos_ui_label(&ui1, ":overflow", "XXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXX", 0xFFFF3366U);
    }
    CHECK(nomos_ui_end(&ui1, NULL) == NOMOS_OK);

    uint32_t         clip_fb[320 * 240];
    nomos_ui_theme_t th = nomos_ui_get_theme(NOMOS_THEME_MIDNIGHT);
    CHECK(nomos_compositor_render_rgba(&comp, NOMOS_THEME_MIDNIGHT, clip_fb, 320U, 240U, NULL) == NOMOS_OK);
    for (int32_t py = 0; py < 240; ++py) {
        for (int32_t px = 0; px < 320; ++px) {
            bool inside_win_or_border = (px >= wx - 1 && px < wx + ww + 1 && py >= wy - 1 && py < wy + wh + 1);
            if (!inside_win_or_border) {
                CHECK(clip_fb[(uint32_t)py * 320U + (uint32_t)px] == th.desktop_bg);
            }
        }
    }

    /* 2. Register Window 2, enable 4-Workspace Tiling WM (800x600), and verify Tiled layout + Splitter Resize! */
    nomos_cap_t s2w = 0, s2r = 0, s2c = 0, e2s = 0, e2b = 0, e2r = 0;
    CHECK(nomos_sys_slot_create(&k, w2_pid, &s2w, &s2r) == NOMOS_OK);
    CHECK(nomos_sys_slot_share_reader(&k, w2_pid, s2r, comp_pid, &s2c) == NOMOS_OK);
    CHECK(nomos_sys_chan_create(&k, comp_pid, 8U, &e2s, &e2b) == NOMOS_OK);
    CHECK(nomos_sys_chan_grant_ep(&k, comp_pid, e2b, w2_pid, &e2r) == NOMOS_OK);
    CHECK(nomos_compositor_register_window(&comp, w2_pid, s2c, e2s, NULL, NULL) == NOMOS_OK);
    nomos_ui_client_t ui2;
    nomos_ui_client_init(&ui2, &k, w2_pid, s2w, e2r);
    nomos_ui_begin(&ui2, "Bred", 300, 50, 260, 200);
    nomos_ui_label(&ui2, ":b", "code", 0U);
    CHECK(nomos_ui_end(&ui2, NULL) == NOMOS_OK);

    nomos_compositor_enable_wm(&comp, 800, 600, NOMOS_WM_TILED);
    CHECK(nomos_compositor_set_window_workspaces(&comp, 1U, (uint8_t)((1U << 0) | (1U << 1))));
    CHECK(nomos_compositor_set_window_workspaces(&comp, 2U, (uint8_t)((1U << 0) | (1U << 2))));

    int32_t r1x = 0, r1y = 0, r1w = 0, r1h = 0;
    int32_t r2x = 0, r2y = 0, r2w = 0, r2h = 0;
    bool    v1 = false, v2 = false;
    CHECK(nomos_compositor_get_window_rect(&comp, 1U, &r1x, &r1y, &r1w, &r1h, &v1) && v1);
    CHECK(nomos_compositor_get_window_rect(&comp, 2U, &r2x, &r2y, &r2w, &r2h, &v2) && v2);
    CHECK(r1x < r2x && r1w > 400 && r2w > 280);

    /* Drag vertical splitter rightwards to x=560 -> widens Window 1 and narrows Window 2! */
    int32_t split_mid_x = r1x + r1w + 4;
    bool    handled     = false;
    CHECK(nomos_compositor_pointer_event(&comp, split_mid_x, 250, true, true, &handled) == NOMOS_OK && handled);
    CHECK(nomos_compositor_pointer_event(&comp, 560, 250, true, false, &handled) == NOMOS_OK && handled);
    CHECK(nomos_compositor_pointer_event(&comp, 560, 250, false, false, NULL) == NOMOS_OK);
    int32_t r1w_after = 0, r2w_after = 0;
    CHECK(nomos_compositor_get_window_rect(&comp, 1U, NULL, NULL, &r1w_after, NULL, NULL));
    CHECK(nomos_compositor_get_window_rect(&comp, 2U, NULL, NULL, &r2w_after, NULL, NULL));
    CHECK(r1w_after > r1w && r2w_after < r2w);

    /* 3. Click Top-Bar Workspace 2 Pill (`2:Shell`, pill 1 at x=225, y=10) -> monocle fullscreen Window 1! */
    CHECK(nomos_compositor_pointer_event(&comp, 225, 10, true, true, &handled) == NOMOS_OK && handled);
    CHECK(nomos_compositor_pointer_event(&comp, 225, 10, false, false, NULL) == NOMOS_OK);
    CHECK(comp.active_workspace == 1U);
    CHECK(nomos_compositor_get_window_rect(&comp, 1U, NULL, NULL, &r1w, NULL, &v1) && v1 && r1w == 800 - 16);
    CHECK(nomos_compositor_get_window_rect(&comp, 2U, NULL, NULL, NULL, NULL, &v2) && !v2);

    /* 4. Switch to Float Mode and drag Window 1's bottom-right corner resize grip by (+50, +40)! */
    (void)nomos_compositor_switch_workspace(&comp, 0U);
    nomos_compositor_toggle_wm_mode(&comp);
    CHECK(comp.wm_mode == NOMOS_WM_FLOAT);
    (void)nomos_compositor_set_window_pos(&comp, 1U, 30, 50);
    (void)nomos_compositor_set_window_size(&comp, 1U, 260, 180);

    CHECK(nomos_compositor_pointer_event(&comp, 30 + 260 - 6, 50 + 180 - 6, true, true, &handled) == NOMOS_OK &&
          handled);
    CHECK(nomos_compositor_pointer_event(&comp, 30 + 260 - 6 + 50, 50 + 180 - 6 + 40, true, false, &handled) ==
              NOMOS_OK &&
          handled);
    CHECK(nomos_compositor_pointer_event(&comp, 0, 0, false, false, NULL) == NOMOS_OK);
    int32_t fw = 0, fh = 0;
    CHECK(nomos_compositor_get_window_rect(&comp, 1U, NULL, NULL, &fw, &fh, NULL));
    CHECK(fw == 310 && fh == 220);
}

int main(void) {
    test_sfnt_truetype_and_subpixel_vecfont();
    test_draggable_z_ordered_windows_and_bred_ide();
    test_window_clipping_tiling_wm_and_workspaces();
    printf("All M10/M12 vector font, clipping, tiling WM, workspace switcher, and Bred IDE tests passed.\n");
    return 0;
}
