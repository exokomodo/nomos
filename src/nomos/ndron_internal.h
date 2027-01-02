#ifndef NOMOS_NDRON_INTERNAL_H
#define NOMOS_NDRON_INTERNAL_H

#include <nomos/ndron.h>

inline static uint32_t align8_u32(uint32_t x) { return (x + 7U) & ~7U; }

inline static void mem_zero(void* dst, size_t n) {
    uint8_t* p = (uint8_t*)dst;
    for (size_t i = 0; i < n; ++i) {
        p[i] = 0;
    }
}

inline static void mem_copy(void* dst, const void* src, size_t n) {
    uint8_t*       d = (uint8_t*)dst;
    const uint8_t* s = (const uint8_t*)src;
    for (size_t i = 0; i < n; ++i) {
        d[i] = s[i];
    }
}

inline static bool mem_eq(const void* a, const void* b, size_t n) {
    const uint8_t* pa = (const uint8_t*)a;
    const uint8_t* pb = (const uint8_t*)b;
    for (size_t i = 0; i < n; ++i) {
        if (pa[i] != pb[i]) {
            return false;
        }
    }
    return true;
}

inline static size_t cstr_len(const char* s) {
    size_t n = 0;
    while (s[n] != '\0') {
        ++n;
    }
    return n;
}

inline static ndron_status_t builder_alloc_raw(ndron_builder_t* b, uint32_t bytes, bool align8, uint32_t* off_out) {
    uint32_t start = align8 ? align8_u32(b->cursor) : b->cursor;
    if (start > b->capacity || bytes > b->capacity - start) {
        return NDRON_ERR_CAPACITY;
    }
    mem_zero(b->buf + b->cursor, (size_t)(start - b->cursor) + bytes);
    b->cursor = start + bytes;
    *off_out  = start;
    return NDRON_OK;
}

#endif /* NOMOS_NDRON_INTERNAL_H */
