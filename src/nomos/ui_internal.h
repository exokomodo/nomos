#ifndef NOMOS_UI_INTERNAL_H
#define NOMOS_UI_INTERNAL_H

#include <nomos/ui.h>

inline static void ui_zero(void* dst, size_t n) {
    uint8_t* p = (uint8_t*)dst;
    for (size_t i = 0U; i < n; ++i) {
        p[i] = 0U;
    }
}

inline static size_t ui_strlen(const char* s) {
    size_t n = 0U;
    while (s != NULL && s[n] != '\0') {
        ++n;
    }
    return n;
}

inline static bool ui_streq(const char* a, const char* b) {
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

inline static void ui_strlcpy(char* dst, size_t cap, const char* src, size_t len) {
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

inline static size_t ui_fmt_i64(char* dst, size_t cap, int64_t val) {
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

inline static void set_kv_kw(ndron_builder_t* b, uint32_t kv_base, uint32_t pair_idx, const char* kw) {
    uint32_t k_off = kv_base + pair_idx * 2U * (uint32_t)sizeof(ndron_val_t);
    ndron_set_sym_kind(b, k_off, NDRON_KEYWORD, kw, (uint32_t)ui_strlen(kw));
}

inline static uint32_t kv_val_off(uint32_t kv_base, uint32_t pair_idx) {
    return kv_base + (pair_idx * 2U + 1U) * (uint32_t)sizeof(ndron_val_t);
}

/* ---------------- Compositor, Pointer Hit-Testing, & AI Agent Bus ---------------- */

enum {
    COMP_DRAG_NONE    = 0,
    COMP_DRAG_MOVE    = 1,
    COMP_DRAG_RESIZE  = 2,
    COMP_DRAG_SPLIT_V = 3,
    COMP_DRAG_SPLIT_H = 4,
};

bool        nomos_ui_comp_win_on_active_ws(const nomos_compositor_t* comp, uint32_t slot);
uint32_t    nomos_ui_comp_collect_ws_windows(const nomos_compositor_t* comp, uint32_t out_slots[NOMOS_UI_MAX_WINDOWS]);
bool        nomos_ui_comp_read_win_frame(const nomos_compositor_t* comp,
                                         uint32_t                  slot,
                                         const void**              arena_out,
                                         int32_t*                  base_x_out,
                                         int32_t*                  base_y_out,
                                         int32_t*                  eff_x_out,
                                         int32_t*                  eff_y_out,
                                         int32_t*                  w_out,
                                         int32_t*                  h_out);
const void* nomos_ui_comp_resolve_buffer_cap(const nomos_compositor_t* comp, uint32_t cslot);
int32_t     nomos_ui_comp_topbar_pill_x(int32_t s, uint32_t pill_idx, int32_t* w_out);

#endif /* NOMOS_UI_INTERNAL_H */
