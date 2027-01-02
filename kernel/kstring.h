#ifndef NOMOS_KERNEL_KSTRING_H
#define NOMOS_KERNEL_KSTRING_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Freestanding C23 compiler-required memory intrinsics (defined in kstring.c) */
void* memset(void* dst, int c, size_t n);
void* memcpy(void* dst, const void* src, size_t n);
void* memmove(void* dst, const void* src, size_t n);
int   memcmp(const void* a, const void* b, size_t n);

inline static size_t k_strlen(const char* s) {
    size_t n = 0U;
    while (s != NULL && s[n] != '\0') {
        ++n;
    }
    return n;
}

inline static bool k_streq(const char* a, const char* b) {
    size_t i = 0U;
    while (a[i] != '\0' && b[i] != '\0') {
        if (a[i] != b[i]) {
            return false;
        }
        ++i;
    }
    return a[i] == b[i];
}

inline static size_t k_fmt_i64(char* dst, size_t cap, int64_t val) {
    if (cap == 0U) {
        return 0U;
    }
    size_t   out = 0U;
    uint64_t mag = 0ULL;
    if (val < 0) {
        if (out + 1U < cap) {
            dst[out++] = '-';
        }
        mag = (uint64_t)(-(val + 1)) + 1ULL;
    } else {
        mag = (uint64_t)val;
    }
    if (mag == 0ULL) {
        if (out + 1U < cap) {
            dst[out++] = '0';
        }
        dst[out] = '\0';
        return out;
    }
    char   rev[24];
    size_t rn = 0U;
    while (mag > 0ULL) {
        rev[rn++] = (char)('0' + (mag % 10ULL));
        mag /= 10ULL;
    }
    while (rn > 0U && out + 1U < cap) {
        dst[out++] = rev[--rn];
    }
    dst[out] = '\0';
    return out;
}

inline static void k_append_str(char* dst, size_t cap, const char* src) {
    size_t cur = k_strlen(dst);
    size_t i   = 0U;
    while (src[i] != '\0' && cur + 1U < cap) {
        dst[cur++] = src[i++];
    }
    dst[cur] = '\0';
}

inline static void k_append_i64(char* dst, size_t cap, int64_t val) {
    char tmp[24];
    (void)k_fmt_i64(tmp, sizeof(tmp), val);
    k_append_str(dst, cap, tmp);
}

inline static void k_append_hex32(char* dst, size_t cap, uint32_t v) {
    static const char HEX[] = "0123456789abcdef";
    char              buf[11];
    buf[0] = '0';
    buf[1] = 'x';
    for (int i = 0; i < 8; ++i) {
        buf[2 + i] = HEX[(v >> (unsigned)((7 - i) * 4)) & 0xFU];
    }
    buf[10] = '\0';
    k_append_str(dst, cap, buf);
}

#endif /* NOMOS_KERNEL_KSTRING_H */
