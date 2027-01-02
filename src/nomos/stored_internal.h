#ifndef NOMOS_STORED_INTERNAL_H
#define NOMOS_STORED_INTERNAL_H

#include <nomos/stored.h>

inline static void st_zero(void* dst, size_t n) {
    uint8_t* p = (uint8_t*)dst;
    for (size_t i = 0U; i < n; ++i) {
        p[i] = 0U;
    }
}

inline static void st_copy(void* dst, const void* src, size_t n) {
    uint8_t*       d = (uint8_t*)dst;
    const uint8_t* s = (const uint8_t*)src;
    for (size_t i = 0U; i < n; ++i) {
        d[i] = s[i];
    }
}

inline static bool st_streq(const char* a, const char* b) {
    size_t i = 0U;
    while (a[i] != '\0' && b[i] != '\0') {
        if (a[i] != b[i]) {
            return false;
        }
        ++i;
    }
    return a[i] == b[i];
}

inline static void st_strlcpy(char* dst, size_t cap, const char* src, size_t src_len) {
    if (cap == 0U) {
        return;
    }
    size_t n = src_len < (cap - 1U) ? src_len : (cap - 1U);
    if (n > 0U && src != NULL) {
        st_copy(dst, src, n);
    }
    dst[n] = '\0';
}

inline static size_t st_strlen(const char* s) {
    size_t n = 0U;
    while (s != NULL && s[n] != '\0') {
        ++n;
    }
    return n;
}

inline static int find_obj_by_oid(const nomos_store_t* s, const nomos_oid_t* oid) {
    for (uint32_t i = 0U; i < s->obj_count; ++i) {
        if (s->objs[i].used && nomos_oid_equal(&s->objs[i].oid, oid)) {
            return (int)i;
        }
    }
    return -1;
}

#endif /* NOMOS_STORED_INTERNAL_H */
