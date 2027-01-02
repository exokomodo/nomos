#ifndef NOMOS_VECFONT_H
#define NOMOS_VECFONT_H

#include <nomos/ndron.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Milestone M10 — Freestanding C23 TrueType (`SFNT`) Outline Rasterizer & Analytical
 * Anti-Aliased Vector Typography Engine.
 *
 * Zero-dependency, zero-allocation, zero-float (`16.16` fixed-point) font subsystem:
 *  1. Parses standard `SFNT` TrueType (`.ttf`) tables (`head`, `hhea`, `maxp`, `hmtx`,
 *     `loca`, `glyf`, `cmap` formats 0/4/12), decodes quadratic Bézier contours (with
 *     implicit TrueType off-curve midpoints), flattens via fixed-point De Casteljau
 *     subdivision, and computes exact 8-bit coverage via trapezoidal signed-area winding.
 *  2. Provides a built-in analytical subpixel-beveled monospace vector glyph atlas for
 *     `1x` (`8x16`) and `2x` Retina (`16x32`) ASCII (`0x20..0x7E`) with fast integer
 *     RGBA8888 alpha blending, upgradeable live from any `DRON v2` `^Font` `.ttf` arena.
 */

#define NOMOS_TTF_MAX_VERTS 512U
#define NOMOS_TTF_MAX_RASTER_W 64
#define NOMOS_TTF_MAX_RASTER_H 64

typedef enum nomos_ttf_status {
    NOMOS_TTF_OK              = 0,
    NOMOS_TTF_ERR_INVALID_ARG = -1,
    NOMOS_TTF_ERR_TRUNCATED   = -2,
    NOMOS_TTF_ERR_BAD_MAGIC   = -3,
    NOMOS_TTF_ERR_MISSING_TBL = -4,
    NOMOS_TTF_ERR_UNSUPPORTED = -5,
    NOMOS_TTF_ERR_LIMIT       = -6,
} nomos_ttf_status_t;

typedef enum nomos_ttf_vkind {
    NOMOS_TTF_VMOVE = 1,
    NOMOS_TTF_VLINE = 2,
    NOMOS_TTF_VQUAD = 3,
} nomos_ttf_vkind_t;

typedef struct nomos_ttf_vertex {
    int16_t x;
    int16_t y;
    int16_t cx;
    int16_t cy;
    uint8_t kind;
} nomos_ttf_vertex_t;

typedef struct nomos_ttf_font {
    const uint8_t* data;
    size_t         size;
    uint32_t       head_off;
    uint32_t       head_len;
    uint32_t       hhea_off;
    uint32_t       hhea_len;
    uint32_t       maxp_off;
    uint32_t       maxp_len;
    uint32_t       hmtx_off;
    uint32_t       hmtx_len;
    uint32_t       loca_off;
    uint32_t       loca_len;
    uint32_t       glyf_off;
    uint32_t       glyf_len;
    uint32_t       cmap_sub_off;
    uint16_t       cmap_format;
    uint16_t       num_glyphs;
    uint16_t       units_per_em;
    uint16_t       num_hmetrics;
    int16_t        loca_format;
    int16_t        ascent;
    int16_t        descent;
    int16_t        line_gap;
} nomos_ttf_font_t;

/* Parses a raw `.ttf` SFNT byte buffer with full bounds validation */
nomos_ttf_status_t nomos_ttf_init(nomos_ttf_font_t* font, const uint8_t* data, size_t size);

/* Initializes a `nomos_ttf_font_t` zero-copy from a `DRON v2` `^Font {:ttf <bytes>}` arena */
nomos_ttf_status_t nomos_ttf_from_dron(const void* font_arena, size_t arena_cap, nomos_ttf_font_t* out_font);

/* Maps Unicode codepoint -> glyph index via `cmap` (formats 0, 4, 12) */
uint32_t nomos_ttf_find_glyph(const nomos_ttf_font_t* font, uint32_t codepoint);

/* Queries unscaled horizontal advance width and left-side bearing in font design units */
void nomos_ttf_glyph_hmetrics(const nomos_ttf_font_t* font, uint32_t glyph_id, int32_t* advance_out, int32_t* lsb_out);

/* Extracts simple TrueType contour vertices (`VMOVE`, `VLINE`, `VQUAD`) into caller buffer */
bool nomos_ttf_glyph_shape(const nomos_ttf_font_t* font,
                           uint32_t                glyph_id,
                           nomos_ttf_vertex_t*     out_verts,
                           size_t                  max_verts,
                           size_t*                 count_out);

/* Analytical fixed-point (`16.16`) trapezoidal signed-area anti-aliased glyph rasterizer */
bool nomos_ttf_rasterize_glyph(const nomos_ttf_font_t* font,
                               uint32_t                glyph_id,
                               int32_t                 pixel_height,
                               uint8_t*                out_alpha,
                               int32_t                 out_w,
                               int32_t                 out_h,
                               int32_t                 out_stride);

/* Fast integer RGBA8888 Porter-Duff source-over alpha blend (`alpha` in `0..255`) */
uint32_t nomos_alpha_blend_rgba(uint32_t bg_rgba, uint32_t fg_rgba, uint8_t alpha);

/* Built-in analytical anti-aliased vector glyph coverage & RGBA8888 text renderer */
void nomos_vecfont_ensure_init(void);

uint8_t nomos_vecfont_sample_alpha(char c, int32_t px, int32_t py, int32_t scale);

typedef struct nomos_clip_rect {
    int32_t x0;
    int32_t y0;
    int32_t x1;
    int32_t y1;
} nomos_clip_rect_t;

void nomos_vecfont_draw_char_clipped(uint32_t*                fb,
                                     uint32_t                 fb_w,
                                     uint32_t                 fb_h,
                                     const nomos_clip_rect_t* clip,
                                     int32_t                  x,
                                     int32_t                  y,
                                     char                     c,
                                     uint32_t                 fg_rgba,
                                     int32_t                  scale);

void nomos_vecfont_draw_text_clipped(uint32_t*                fb,
                                     uint32_t                 fb_w,
                                     uint32_t                 fb_h,
                                     const nomos_clip_rect_t* clip,
                                     int32_t                  x,
                                     int32_t                  y,
                                     int32_t                  max_w,
                                     const char*              text,
                                     uint32_t                 fg_rgba,
                                     int32_t                  scale);

void nomos_vecfont_draw_char(
    uint32_t* fb, uint32_t fb_w, uint32_t fb_h, int32_t x, int32_t y, char c, uint32_t fg_rgba, int32_t scale);

void nomos_vecfont_draw_text(uint32_t*   fb,
                             uint32_t    fb_w,
                             uint32_t    fb_h,
                             int32_t     x,
                             int32_t     y,
                             int32_t     max_w,
                             const char* text,
                             uint32_t    fg_rgba,
                             int32_t     scale);

#ifdef __cplusplus
}
#endif

#endif /* NOMOS_VECFONT_H */
