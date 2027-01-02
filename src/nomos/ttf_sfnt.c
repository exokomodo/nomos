#include "vecfont_internal.h"

/* ---------------- Part 1: Freestanding SFNT TrueType (.ttf) Parser & Winding Rasterizer ---------------- */

nomos_ttf_status_t nomos_ttf_init(nomos_ttf_font_t* font, const uint8_t* data, size_t size) {
    if (font == NULL || data == NULL) {
        return NOMOS_TTF_ERR_INVALID_ARG;
    }
    vf_zero(font, sizeof(*font));
    if (size < 12U) {
        return NOMOS_TTF_ERR_TRUNCATED;
    }

    uint32_t sfnt_ver = vf_u32(data);
    if (sfnt_ver != 0x00010000U && sfnt_ver != VF_TAG('t', 'r', 'u', 'e')) {
        return NOMOS_TTF_ERR_BAD_MAGIC;
    }

    uint16_t num_tables = vf_u16(data + 4U);
    if (!vf_range_ok(size, 12U, (size_t)num_tables * 16U)) {
        return NOMOS_TTF_ERR_TRUNCATED;
    }

    font->data        = data;
    font->size        = size;
    uint32_t cmap_off = 0U;
    uint32_t cmap_len = 0U;

    for (uint16_t i = 0U; i < num_tables; ++i) {
        const uint8_t* rec = data + 12U + (size_t)i * 16U;
        uint32_t       tag = vf_u32(rec + 0U);
        uint32_t       off = vf_u32(rec + 8U);
        uint32_t       len = vf_u32(rec + 12U);
        if (!vf_range_ok(size, off, len)) {
            return NOMOS_TTF_ERR_TRUNCATED;
        }
        if (tag == VF_TAG('h', 'e', 'a', 'd')) {
            font->head_off = off;
            font->head_len = len;
        } else if (tag == VF_TAG('h', 'h', 'e', 'a')) {
            font->hhea_off = off;
            font->hhea_len = len;
        } else if (tag == VF_TAG('m', 'a', 'x', 'p')) {
            font->maxp_off = off;
            font->maxp_len = len;
        } else if (tag == VF_TAG('h', 'm', 't', 'x')) {
            font->hmtx_off = off;
            font->hmtx_len = len;
        } else if (tag == VF_TAG('l', 'o', 'c', 'a')) {
            font->loca_off = off;
            font->loca_len = len;
        } else if (tag == VF_TAG('g', 'l', 'y', 'f')) {
            font->glyf_off = off;
            font->glyf_len = len;
        } else if (tag == VF_TAG('c', 'm', 'a', 'p')) {
            cmap_off = off;
            cmap_len = len;
        }
    }

    if (font->head_len < 54U || font->hhea_len < 36U || font->maxp_len < 6U || font->hmtx_len == 0U ||
        font->loca_len == 0U || font->glyf_len == 0U || cmap_len < 4U) {
        return NOMOS_TTF_ERR_MISSING_TBL;
    }

    font->units_per_em = vf_u16(data + font->head_off + 18U);
    font->loca_format  = vf_i16(data + font->head_off + 50U);
    if (font->units_per_em == 0U || (font->loca_format != 0 && font->loca_format != 1)) {
        return NOMOS_TTF_ERR_UNSUPPORTED;
    }

    font->ascent       = vf_i16(data + font->hhea_off + 4U);
    font->descent      = vf_i16(data + font->hhea_off + 6U);
    font->line_gap     = vf_i16(data + font->hhea_off + 8U);
    font->num_hmetrics = vf_u16(data + font->hhea_off + 34U);
    font->num_glyphs   = vf_u16(data + font->maxp_off + 4U);
    if (font->num_glyphs == 0U || font->num_hmetrics == 0U) {
        return NOMOS_TTF_ERR_UNSUPPORTED;
    }

    /* Select best Unicode `cmap` subtable (format 12 > format 4 > format 0) */
    uint16_t cmap_count = vf_u16(data + cmap_off + 2U);
    if (!vf_range_ok(cmap_len, 4U, (size_t)cmap_count * 8U)) {
        return NOMOS_TTF_ERR_TRUNCATED;
    }
    int best_rank = -1;
    for (uint16_t i = 0U; i < cmap_count; ++i) {
        const uint8_t* er      = data + cmap_off + 4U + (size_t)i * 8U;
        uint16_t       plat    = vf_u16(er + 0U);
        uint16_t       enc     = vf_u16(er + 2U);
        uint32_t       rel_off = vf_u32(er + 4U);
        if (!vf_range_ok(cmap_len, rel_off, 4U)) {
            continue;
        }
        uint16_t fmt  = vf_u16(data + cmap_off + rel_off);
        int      rank = -1;
        if ((plat == 0U || plat == 3U) && fmt == 12U) {
            rank = 30 + (plat == 3U && enc == 10U ? 5 : 0);
        } else if ((plat == 0U || plat == 3U) && fmt == 4U) {
            rank = 20 + (plat == 3U && enc == 1U ? 5 : 0);
        } else if (fmt == 0U) {
            rank = 10;
        }
        if (rank > best_rank) {
            best_rank          = rank;
            font->cmap_sub_off = cmap_off + rel_off;
            font->cmap_format  = fmt;
        }
    }
    if (best_rank < 0) {
        return NOMOS_TTF_ERR_UNSUPPORTED;
    }
    return NOMOS_TTF_OK;
}

nomos_ttf_status_t nomos_ttf_from_dron(const void* font_arena, size_t arena_cap, nomos_ttf_font_t* out_font) {
    if (font_arena == NULL || out_font == NULL) {
        return NOMOS_TTF_ERR_INVALID_ARG;
    }
    if (ndron_validate(font_arena, arena_cap) != NDRON_OK) {
        return NOMOS_TTF_ERR_BAD_MAGIC;
    }
    const ndron_val_t* root = ndron_root(font_arena);
    if (root == NULL || root->kind != (uint8_t)NDRON_TAGGED) {
        return NOMOS_TTF_ERR_BAD_MAGIC;
    }
    const ndron_val_t* fmap  = ndron_tagged_inner(root);
    const ndron_val_t* ttf_v = ndron_map_get_kw(font_arena, fmap, ":ttf");
    if (ttf_v == NULL || ttf_v->kind != (uint8_t)NDRON_BYTES) {
        return NOMOS_TTF_ERR_MISSING_TBL;
    }
    uint32_t       blen = 0U;
    const uint8_t* bptr = ndron_bytes_ptr(ttf_v, &blen);
    return nomos_ttf_init(out_font, bptr, blen);
}

uint32_t nomos_ttf_find_glyph(const nomos_ttf_font_t* font, uint32_t cp) {
    if (font == NULL || font->data == NULL || font->cmap_sub_off == 0U) {
        return 0U;
    }
    const uint8_t* sub = font->data + font->cmap_sub_off;
    size_t         rem = font->size - font->cmap_sub_off;

    if (font->cmap_format == 0U) {
        if (cp >= 256U || rem < 262U) {
            return 0U;
        }
        return sub[6U + cp];
    }

    if (font->cmap_format == 4U) {
        if (cp > 0xFFFFU || rem < 14U) {
            return 0U;
        }
        uint16_t seg_count_x2 = vf_u16(sub + 6U);
        uint16_t seg_count    = (uint16_t)(seg_count_x2 / 2U);
        size_t   end_off      = 14U;
        size_t   start_off    = end_off + (size_t)seg_count_x2 + 2U;
        size_t   delta_off    = start_off + (size_t)seg_count_x2;
        size_t   range_off    = delta_off + (size_t)seg_count_x2;
        if (!vf_range_ok(rem, range_off, seg_count_x2)) {
            return 0U;
        }
        for (uint16_t i = 0U; i < seg_count; ++i) {
            uint16_t end_c   = vf_u16(sub + end_off + (size_t)i * 2U);
            uint16_t start_c = vf_u16(sub + start_off + (size_t)i * 2U);
            if (cp > end_c) {
                continue;
            }
            if (cp < start_c) {
                return 0U;
            }
            uint16_t id_range = vf_u16(sub + range_off + (size_t)i * 2U);
            int16_t  id_delta = vf_i16(sub + delta_off + (size_t)i * 2U);
            if (id_range == 0U) {
                return (uint32_t)((uint16_t)((uint16_t)cp + (uint16_t)id_delta)) % font->num_glyphs;
            }
            size_t idx_off = range_off + (size_t)i * 2U + id_range + (size_t)(cp - start_c) * 2U;
            if (!vf_range_ok(rem, idx_off, 2U)) {
                return 0U;
            }
            uint16_t gid = vf_u16(sub + idx_off);
            if (gid == 0U) {
                return 0U;
            }
            return (uint32_t)((uint16_t)(gid + (uint16_t)id_delta)) % font->num_glyphs;
        }
        return 0U;
    }

    if (font->cmap_format == 12U) {
        if (rem < 16U) {
            return 0U;
        }
        uint32_t ngroups = vf_u32(sub + 12U);
        if (!vf_range_ok(rem, 16U, (size_t)ngroups * 12U)) {
            return 0U;
        }
        for (uint32_t i = 0U; i < ngroups; ++i) {
            const uint8_t* g     = sub + 16U + (size_t)i * 12U;
            uint32_t       start = vf_u32(g + 0U);
            uint32_t       end   = vf_u32(g + 4U);
            uint32_t       gid0  = vf_u32(g + 8U);
            if (cp >= start && cp <= end) {
                return (gid0 + (cp - start)) % font->num_glyphs;
            }
        }
    }
    return 0U;
}

void nomos_ttf_glyph_hmetrics(const nomos_ttf_font_t* font,
                              uint32_t                glyph_id,
                              int32_t*                advance_out,
                              int32_t*                lsb_out) {
    if (advance_out != NULL) {
        *advance_out = 0;
    }
    if (lsb_out != NULL) {
        *lsb_out = 0;
    }
    if (font == NULL || font->data == NULL || glyph_id >= font->num_glyphs) {
        return;
    }
    const uint8_t* hm = font->data + font->hmtx_off;
    if (glyph_id < font->num_hmetrics) {
        size_t off = (size_t)glyph_id * 4U;
        if (vf_range_ok(font->hmtx_len, off, 4U)) {
            if (advance_out != NULL) {
                *advance_out = (int32_t)vf_u16(hm + off);
            }
            if (lsb_out != NULL) {
                *lsb_out = (int32_t)vf_i16(hm + off + 2U);
            }
        }
    } else {
        size_t adv_off = (size_t)(font->num_hmetrics - 1U) * 4U;
        size_t lsb_off = (size_t)font->num_hmetrics * 4U + (size_t)(glyph_id - font->num_hmetrics) * 2U;
        if (advance_out != NULL && vf_range_ok(font->hmtx_len, adv_off, 2U)) {
            *advance_out = (int32_t)vf_u16(hm + adv_off);
        }
        if (lsb_out != NULL && vf_range_ok(font->hmtx_len, lsb_off, 2U)) {
            *lsb_out = (int32_t)vf_i16(hm + lsb_off);
        }
    }
}

static bool ttf_glyph_slice(const nomos_ttf_font_t* font, uint32_t gid, uint32_t* off_out, uint32_t* len_out) {
    if (gid >= font->num_glyphs) {
        return false;
    }
    uint32_t g0 = 0U;
    uint32_t g1 = 0U;
    if (font->loca_format == 0) {
        size_t o = (size_t)gid * 2U;
        if (!vf_range_ok(font->loca_len, o, 4U)) {
            return false;
        }
        g0 = (uint32_t)vf_u16(font->data + font->loca_off + o) * 2U;
        g1 = (uint32_t)vf_u16(font->data + font->loca_off + o + 2U) * 2U;
    } else {
        size_t o = (size_t)gid * 4U;
        if (!vf_range_ok(font->loca_len, o, 8U)) {
            return false;
        }
        g0 = vf_u32(font->data + font->loca_off + o);
        g1 = vf_u32(font->data + font->loca_off + o + 4U);
    }
    if (g1 < g0 || !vf_range_ok(font->glyf_len, g0, g1 - g0)) {
        return false;
    }
    *off_out = font->glyf_off + g0;
    *len_out = g1 - g0;
    return true;
}

static bool push_vert(
    nomos_ttf_vertex_t* out, size_t cap, size_t* cnt, uint8_t kind, int16_t x, int16_t y, int16_t cx, int16_t cy) {
    if (*cnt >= cap) {
        return false;
    }
    out[*cnt] = (nomos_ttf_vertex_t){.x = x, .y = y, .cx = cx, .cy = cy, .kind = kind};
    (*cnt)++;
    return true;
}

bool nomos_ttf_glyph_shape(const nomos_ttf_font_t* font,
                           uint32_t                glyph_id,
                           nomos_ttf_vertex_t*     out_verts,
                           size_t                  max_verts,
                           size_t*                 count_out) {
    if (count_out != NULL) {
        *count_out = 0U;
    }
    if (font == NULL || out_verts == NULL || count_out == NULL) {
        return false;
    }
    uint32_t goff = 0U;
    uint32_t glen = 0U;
    if (!ttf_glyph_slice(font, glyph_id, &goff, &glen)) {
        return false;
    }
    if (glen == 0U) {
        return true; /* Empty whitespace glyph */
    }
    if (glen < 10U) {
        return false;
    }

    const uint8_t* g         = font->data + goff;
    int16_t        ncontours = vf_i16(g + 0U);
    if (ncontours <= 0 || ncontours > 32) {
        return ncontours == 0;
    }
    size_t ends_off = 10U;
    if (!vf_range_ok(glen, ends_off, (size_t)ncontours * 2U + 2U)) {
        return false;
    }
    uint16_t last_pt = vf_u16(g + ends_off + (size_t)(ncontours - 1) * 2U);
    uint16_t npts    = (uint16_t)(last_pt + 1U);
    if (npts == 0U || npts > 256U) {
        return false;
    }
    uint16_t insn_len = vf_u16(g + ends_off + (size_t)ncontours * 2U);
    size_t   pos      = ends_off + (size_t)ncontours * 2U + 2U + insn_len;
    if (pos > glen) {
        return false;
    }

    uint8_t flags[256];
    int16_t xs[256];
    int16_t ys[256];

    for (uint16_t i = 0U; i < npts;) {
        if (pos >= glen) {
            return false;
        }
        uint8_t f  = g[pos++];
        flags[i++] = f;
        if ((f & 0x08U) != 0U) { /* Repeat flag */
            if (pos >= glen) {
                return false;
            }
            uint8_t rep = g[pos++];
            while (rep-- > 0U && i < npts) {
                flags[i++] = f;
            }
        }
    }

    int32_t cur_x = 0;
    for (uint16_t i = 0U; i < npts; ++i) {
        uint8_t f = flags[i];
        if ((f & 0x02U) != 0U) {
            if (pos >= glen) {
                return false;
            }
            int32_t dx = g[pos++];
            cur_x += ((f & 0x10U) != 0U) ? dx : -dx;
        } else if ((f & 0x10U) == 0U) {
            if (!vf_range_ok(glen, pos, 2U)) {
                return false;
            }
            cur_x += vf_i16(g + pos);
            pos += 2U;
        }
        xs[i] = (int16_t)cur_x;
    }

    int32_t cur_y = 0;
    for (uint16_t i = 0U; i < npts; ++i) {
        uint8_t f = flags[i];
        if ((f & 0x04U) != 0U) {
            if (pos >= glen) {
                return false;
            }
            int32_t dy = g[pos++];
            cur_y += ((f & 0x20U) != 0U) ? dy : -dy;
        } else if ((f & 0x20U) == 0U) {
            if (!vf_range_ok(glen, pos, 2U)) {
                return false;
            }
            cur_y += vf_i16(g + pos);
            pos += 2U;
        }
        ys[i] = (int16_t)cur_y;
    }

    /* Decode TrueType contours (including consecutive off-curve implicit midpoints!) */
    size_t   vcnt    = 0U;
    uint16_t c_start = 0U;
    for (int16_t c = 0; c < ncontours; ++c) {
        uint16_t c_end = vf_u16(g + ends_off + (size_t)c * 2U);
        if (c_end < c_start || c_end >= npts) {
            return false;
        }
        uint16_t clen = (uint16_t)(c_end - c_start + 1U);

        int16_t  sx        = 0;
        int16_t  sy        = 0;
        uint16_t first_idx = 0U;
        if ((flags[c_start] & 1U) != 0U) {
            sx        = xs[c_start];
            sy        = ys[c_start];
            first_idx = 1U;
        } else if ((flags[c_end] & 1U) != 0U) {
            sx        = xs[c_end];
            sy        = ys[c_end];
            first_idx = 0U;
        } else {
            sx        = (int16_t)(((int32_t)xs[c_start] + (int32_t)xs[c_end]) / 2);
            sy        = (int16_t)(((int32_t)ys[c_start] + (int32_t)ys[c_end]) / 2);
            first_idx = 0U;
        }

        if (!push_vert(out_verts, max_verts, &vcnt, NOMOS_TTF_VMOVE, sx, sy, 0, 0)) {
            return false;
        }

        bool    have_ctrl = false;
        int16_t ctrl_x    = 0;
        int16_t ctrl_y    = 0;
        for (uint16_t step = first_idx; step < clen; ++step) {
            uint16_t idx = (uint16_t)(c_start + step);
            int16_t  px  = xs[idx];
            int16_t  py  = ys[idx];
            bool     on  = ((flags[idx] & 1U) != 0U);
            if (on) {
                if (have_ctrl) {
                    if (!push_vert(out_verts, max_verts, &vcnt, NOMOS_TTF_VQUAD, px, py, ctrl_x, ctrl_y)) {
                        return false;
                    }
                    have_ctrl = false;
                } else if (!push_vert(out_verts, max_verts, &vcnt, NOMOS_TTF_VLINE, px, py, 0, 0)) {
                    return false;
                }
            } else {
                if (have_ctrl) {
                    int16_t mx = (int16_t)(((int32_t)ctrl_x + (int32_t)px) / 2);
                    int16_t my = (int16_t)(((int32_t)ctrl_y + (int32_t)py) / 2);
                    if (!push_vert(out_verts, max_verts, &vcnt, NOMOS_TTF_VQUAD, mx, my, ctrl_x, ctrl_y)) {
                        return false;
                    }
                }
                ctrl_x    = px;
                ctrl_y    = py;
                have_ctrl = true;
            }
        }
        if (have_ctrl) {
            if (!push_vert(out_verts, max_verts, &vcnt, NOMOS_TTF_VQUAD, sx, sy, ctrl_x, ctrl_y)) {
                return false;
            }
        } else if (!push_vert(out_verts, max_verts, &vcnt, NOMOS_TTF_VLINE, sx, sy, 0, 0)) {
            return false;
        }
        c_start = (uint16_t)(c_end + 1U);
    }

    *count_out = vcnt;
    return true;
}

typedef struct vf_raster_buf {
    int32_t deltas[NOMOS_TTF_MAX_RASTER_H][NOMOS_TTF_MAX_RASTER_W + 1];
    int32_t width;
    int32_t height;
} vf_raster_buf_t;

/* Fixed-point `16.16` trapezoidal analytical signed-area accumulator */
static void vf_accum_edge_fp(vf_raster_buf_t* r, int32_t x0, int32_t y0, int32_t x1, int32_t y1) {
    int32_t total_dy = y1 - y0;
    if (vf_abs32(total_dy) < 16) {
        return;
    }
    int32_t dir = (total_dy > 0) ? 1 : -1;
    int32_t sy0 = (total_dy > 0) ? y0 : y1;
    int32_t sy1 = (total_dy > 0) ? y1 : y0;
    int32_t sx0 = (total_dy > 0) ? x0 : x1;
    int32_t sx1 = (total_dy > 0) ? x1 : x0;

    int32_t h_fp = r->height << FP_SHIFT;
    int32_t w_fp = r->width << FP_SHIFT;
    if (sy1 <= 0 || sy0 >= h_fp) {
        return;
    }

    int32_t y_start = vf_max32(0, sy0 >> FP_SHIFT);
    int32_t y_end   = vf_min32(r->height, (sy1 + FP_ONE - 1) >> FP_SHIFT);
    int64_t span_dy = (int64_t)(sy1 - sy0);

    for (int32_t y = y_start; y < y_end; ++y) {
        int32_t ya = vf_max32(sy0, y << FP_SHIFT);
        int32_t yb = vf_min32(sy1, (y + 1) << FP_SHIFT);
        int32_t dy = yb - ya;
        if (dy <= 0) {
            continue;
        }
        int32_t  xa  = sx0 + (int32_t)(((int64_t)(sx1 - sx0) * (int64_t)(ya - sy0)) / span_dy);
        int32_t  xb  = sx0 + (int32_t)(((int64_t)(sx1 - sx0) * (int64_t)(yb - sy0)) / span_dy);
        int32_t  xlo = vf_min32(xa, xb);
        int32_t  xhi = vf_max32(xa, xb);
        int32_t* row = r->deltas[y];

        if (xhi <= 0) {
            row[0] += dir * dy;
            continue;
        }
        if (xlo >= w_fp) {
            continue;
        }
        if (xhi - xlo < 16) {
            int32_t ix = xlo >> FP_SHIFT;
            if (ix >= 0 && ix < r->width) {
                int32_t frac = xlo & (FP_ONE - 1);
                int32_t area = (int32_t)(((int64_t)(dir * dy) * (int64_t)(FP_ONE - frac)) >> FP_SHIFT);
                row[ix] += area;
                row[ix + 1] += dir * dy - area;
            }
            continue;
        }

        int64_t span_dx = (int64_t)(xhi - xlo);
        int32_t xc      = xlo;
        if (xc < 0) {
            int32_t sub_dy = (int32_t)(((int64_t)(0 - xc) * (int64_t)dy) / span_dx);
            row[0] += dir * sub_dy;
            xc = 0;
        }
        int32_t x_end = vf_min32(xhi, w_fp);
        while (xc < x_end) {
            int32_t ix = xc >> FP_SHIFT;
            if (ix < 0 || ix >= r->width) {
                break;
            }
            int32_t xn     = vf_min32(x_end, (ix + 1) << FP_SHIFT);
            int32_t sub_dy = (int32_t)(((int64_t)(xn - xc) * (int64_t)dy) / span_dx);
            int32_t mid    = ((xc + xn) >> 1) - (ix << FP_SHIFT);
            int32_t area   = (int32_t)(((int64_t)(dir * sub_dy) * (int64_t)(FP_ONE - mid)) >> FP_SHIFT);
            row[ix] += area;
            row[ix + 1] += dir * sub_dy - area;
            xc = xn;
        }
    }
}

static void vf_flatten_quad_fp(
    vf_raster_buf_t* r, int32_t x0, int32_t y0, int32_t cx, int32_t cy, int32_t x1, int32_t y1, uint32_t depth) {
    int32_t mx  = (x0 + x1) >> 1;
    int32_t my  = (y0 + y1) >> 1;
    int32_t err = vf_abs32(mx - cx) + vf_abs32(my - cy);
    if (depth >= VF_MAX_CURVE_DEPTH || err <= (FP_ONE >> 2)) {
        vf_accum_edge_fp(r, x0, y0, x1, y1);
        return;
    }
    int32_t q0x = (x0 + cx) >> 1;
    int32_t q0y = (y0 + cy) >> 1;
    int32_t q1x = (cx + x1) >> 1;
    int32_t q1y = (cy + y1) >> 1;
    int32_t rx  = (q0x + q1x) >> 1;
    int32_t ry  = (q0y + q1y) >> 1;
    vf_flatten_quad_fp(r, x0, y0, q0x, q0y, rx, ry, depth + 1U);
    vf_flatten_quad_fp(r, rx, ry, q1x, q1y, x1, y1, depth + 1U);
}

bool nomos_ttf_rasterize_glyph(const nomos_ttf_font_t* font,
                               uint32_t                glyph_id,
                               int32_t                 pixel_height,
                               uint8_t*                out_alpha,
                               int32_t                 out_w,
                               int32_t                 out_h,
                               int32_t                 out_stride) {
    if (font == NULL || out_alpha == NULL || pixel_height <= 0 || out_w <= 0 || out_h <= 0 ||
        out_w > NOMOS_TTF_MAX_RASTER_W || out_h > NOMOS_TTF_MAX_RASTER_H || out_stride < out_w) {
        return false;
    }
    for (int32_t y = 0; y < out_h; ++y) {
        vf_zero(out_alpha + (size_t)y * (size_t)out_stride, (size_t)out_w);
    }

    nomos_ttf_vertex_t verts[NOMOS_TTF_MAX_VERTS];
    size_t             vcnt = 0U;
    if (!nomos_ttf_glyph_shape(font, glyph_id, verts, NOMOS_TTF_MAX_VERTS, &vcnt)) {
        return false;
    }
    if (vcnt == 0U) {
        return true;
    }

    int32_t full_em = (int32_t)font->ascent - (int32_t)font->descent;
    if (full_em <= 0) {
        full_em = (int32_t)font->units_per_em;
    }
    /* Scale factor in 16.16 fixed-point: pixels_fp = (design_unit * scale_fp) */
    int32_t scale_fp    = (int32_t)(((int64_t)pixel_height << FP_SHIFT) / (int64_t)full_em);
    int32_t baseline_fp = (int32_t)((int64_t)font->ascent * (int64_t)scale_fp);

    /* Find horizontal min_x so the glyph sits snugly inside `[0, out_w)` */
    int32_t min_x = INT32_MAX;
    for (size_t i = 0U; i < vcnt; ++i) {
        if ((int32_t)verts[i].x < min_x) {
            min_x = (int32_t)verts[i].x;
        }
    }
    int32_t ox_fp = (min_x < 0) ? 0 : (int32_t)((int64_t)min_x * (int64_t)scale_fp);

    vf_raster_buf_t rast;
    vf_zero(&rast, sizeof(rast));
    rast.width  = out_w;
    rast.height = out_h;

    int32_t cur_x = 0;
    int32_t cur_y = 0;
    for (size_t i = 0U; i < vcnt; ++i) {
        int32_t px = (int32_t)((int64_t)verts[i].x * (int64_t)scale_fp) - ox_fp;
        int32_t py = baseline_fp - (int32_t)((int64_t)verts[i].y * (int64_t)scale_fp);
        if (verts[i].kind == (uint8_t)NOMOS_TTF_VMOVE) {
            cur_x = px;
            cur_y = py;
        } else if (verts[i].kind == (uint8_t)NOMOS_TTF_VLINE) {
            vf_accum_edge_fp(&rast, cur_x, cur_y, px, py);
            cur_x = px;
            cur_y = py;
        } else if (verts[i].kind == (uint8_t)NOMOS_TTF_VQUAD) {
            int32_t cx = (int32_t)((int64_t)verts[i].cx * (int64_t)scale_fp) - ox_fp;
            int32_t cy = baseline_fp - (int32_t)((int64_t)verts[i].cy * (int64_t)scale_fp);
            vf_flatten_quad_fp(&rast, cur_x, cur_y, cx, cy, px, py, 0U);
            cur_x = px;
            cur_y = py;
        }
    }

    for (int32_t y = 0; y < out_h; ++y) {
        uint8_t* dst = out_alpha + (size_t)y * (size_t)out_stride;
        int32_t  acc = 0;
        for (int32_t x = 0; x < out_w; ++x) {
            acc += rast.deltas[y][x];
            int32_t cov = vf_abs32(acc);
            if (cov > FP_ONE) {
                cov = FP_ONE;
            }
            dst[x] = (uint8_t)(((uint32_t)cov * 255U + (uint32_t)FP_HALF) >> FP_SHIFT);
        }
    }
    return true;
}
