#ifndef NOMOS_VECFONT_INTERNAL_H
#define NOMOS_VECFONT_INTERNAL_H

#include <nomos/vecfont.h>

#define VF_TAG(a, b, c, d)                                                                                \
    (((uint32_t)(uint8_t)(a) << 24U) | ((uint32_t)(uint8_t)(b) << 16U) | ((uint32_t)(uint8_t)(c) << 8U) | \
     (uint32_t)(uint8_t)(d))

/* Fixed-point 16.16 constants for zero-float bare-metal analytical coverage rasterization */
#define FP_SHIFT 16
#define FP_ONE (1 << FP_SHIFT)
#define FP_HALF (1 << (FP_SHIFT - 1))
#define VF_MAX_CURVE_DEPTH 6U

inline static void vf_zero(void* dst, size_t n) {
    uint8_t* p = (uint8_t*)dst;
    for (size_t i = 0U; i < n; ++i) {
        p[i] = 0U;
    }
}

inline static bool vf_range_ok(size_t total, size_t off, size_t len) { return off <= total && len <= (total - off); }

inline static uint16_t vf_u16(const uint8_t* p) { return (uint16_t)(((uint16_t)p[0] << 8U) | (uint16_t)p[1]); }

inline static int16_t vf_i16(const uint8_t* p) { return (int16_t)vf_u16(p); }

inline static uint32_t vf_u32(const uint8_t* p) {
    return ((uint32_t)p[0] << 24U) | ((uint32_t)p[1] << 16U) | ((uint32_t)p[2] << 8U) | (uint32_t)p[3];
}

inline static int32_t vf_abs32(int32_t v) { return v < 0 ? -v : v; }

inline static int32_t vf_min32(int32_t a, int32_t b) { return a < b ? a : b; }

inline static int32_t vf_max32(int32_t a, int32_t b) { return a > b ? a : b; }

#endif /* NOMOS_VECFONT_INTERNAL_H */
