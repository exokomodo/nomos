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

static size_t ui_fmt_i64(char* dst, size_t cap, int64_t val) {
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

/* ---------------- Crisp 8x16 Printable ASCII (0x20..0x7E) Bitmap Font ---------------- */

static const uint8_t NOMOS_FONT_8X16[95][16] = {
    /* 0x20 ' ' */ {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00},
    /* 0x21 '!' */ {0x00, 0x00, 0x18, 0x3C, 0x3C, 0x3C, 0x18, 0x18, 0x18, 0x00, 0x18, 0x18, 0x00, 0x00, 0x00, 0x00},
    /* 0x22 '"' */ {0x00, 0x66, 0x66, 0x66, 0x24, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00},
    /* 0x23 '#' */ {0x00, 0x00, 0x00, 0x6C, 0x6C, 0xFE, 0x6C, 0x6C, 0xFE, 0x6C, 0x6C, 0x00, 0x00, 0x00, 0x00, 0x00},
    /* 0x24 '$' */ {0x18, 0x18, 0x7C, 0xC6, 0xC2, 0xC0, 0x7C, 0x06, 0x86, 0xC6, 0x7C, 0x18, 0x18, 0x00, 0x00, 0x00},
    /* 0x25 '%' */ {0x00, 0x00, 0x00, 0x00, 0xC2, 0xC6, 0x0C, 0x18, 0x30, 0x60, 0xC6, 0x86, 0x00, 0x00, 0x00, 0x00},
    /* 0x26 '&' */ {0x00, 0x00, 0x38, 0x6C, 0x6C, 0x38, 0x76, 0xDC, 0xCC, 0xCC, 0x76, 0x00, 0x00, 0x00, 0x00, 0x00},
    /* 0x27 ''' */ {0x00, 0x18, 0x18, 0x18, 0x30, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00},
    /* 0x28 '(' */ {0x00, 0x00, 0x0C, 0x18, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x18, 0x0C, 0x00, 0x00, 0x00, 0x00},
    /* 0x29 ')' */ {0x00, 0x00, 0x30, 0x18, 0x0C, 0x0C, 0x0C, 0x0C, 0x0C, 0x0C, 0x18, 0x30, 0x00, 0x00, 0x00, 0x00},
    /* 0x2A '*' */ {0x00, 0x00, 0x00, 0x00, 0x66, 0x3C, 0xFF, 0x3C, 0x66, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00},
    /* 0x2B '+' */ {0x00, 0x00, 0x00, 0x00, 0x18, 0x18, 0x7E, 0x18, 0x18, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00},
    /* 0x2C ',' */ {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x18, 0x18, 0x18, 0x30, 0x00, 0x00, 0x00},
    /* 0x2D '-' */ {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xFE, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00},
    /* 0x2E '.' */ {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x18, 0x18, 0x00, 0x00, 0x00, 0x00},
    /* 0x2F '/' */ {0x00, 0x00, 0x00, 0x00, 0x02, 0x06, 0x0C, 0x18, 0x30, 0x60, 0xC0, 0x80, 0x00, 0x00, 0x00, 0x00},
    /* 0x30 '0' */ {0x00, 0x00, 0x7C, 0xC6, 0xCE, 0xDE, 0xF6, 0xE6, 0xC6, 0xC6, 0x7C, 0x00, 0x00, 0x00, 0x00, 0x00},
    /* 0x31 '1' */ {0x00, 0x00, 0x18, 0x38, 0x78, 0x18, 0x18, 0x18, 0x18, 0x18, 0x7E, 0x00, 0x00, 0x00, 0x00, 0x00},
    /* 0x32 '2' */ {0x00, 0x00, 0x7C, 0xC6, 0x06, 0x0C, 0x18, 0x30, 0x60, 0xC6, 0xFE, 0x00, 0x00, 0x00, 0x00, 0x00},
    /* 0x33 '3' */ {0x00, 0x00, 0x7C, 0xC6, 0x06, 0x06, 0x3C, 0x06, 0x06, 0xC6, 0x7C, 0x00, 0x00, 0x00, 0x00, 0x00},
    /* 0x34 '4' */ {0x00, 0x00, 0x0C, 0x1C, 0x3C, 0x6C, 0xCC, 0xFE, 0x0C, 0x0C, 0x1E, 0x00, 0x00, 0x00, 0x00, 0x00},
    /* 0x35 '5' */ {0x00, 0x00, 0xFE, 0xC0, 0xC0, 0xFC, 0x06, 0x06, 0x06, 0xC6, 0x7C, 0x00, 0x00, 0x00, 0x00, 0x00},
    /* 0x36 '6' */ {0x00, 0x00, 0x38, 0x60, 0xC0, 0xFC, 0xC6, 0xC6, 0xC6, 0xC6, 0x7C, 0x00, 0x00, 0x00, 0x00, 0x00},
    /* 0x37 '7' */ {0x00, 0x00, 0xFE, 0xC6, 0x06, 0x0C, 0x18, 0x30, 0x30, 0x30, 0x30, 0x00, 0x00, 0x00, 0x00, 0x00},
    /* 0x38 '8' */ {0x00, 0x00, 0x7C, 0xC6, 0xC6, 0xC6, 0x7C, 0xC6, 0xC6, 0xC6, 0x7C, 0x00, 0x00, 0x00, 0x00, 0x00},
    /* 0x39 '9' */ {0x00, 0x00, 0x7C, 0xC6, 0xC6, 0xC6, 0x7E, 0x06, 0x06, 0x0C, 0x78, 0x00, 0x00, 0x00, 0x00, 0x00},
    /* 0x3A ':' */ {0x00, 0x00, 0x00, 0x00, 0x18, 0x18, 0x00, 0x00, 0x00, 0x18, 0x18, 0x00, 0x00, 0x00, 0x00, 0x00},
    /* 0x3B ';' */ {0x00, 0x00, 0x00, 0x00, 0x18, 0x18, 0x00, 0x00, 0x00, 0x18, 0x18, 0x30, 0x00, 0x00, 0x00, 0x00},
    /* 0x3C '<' */ {0x00, 0x00, 0x00, 0x06, 0x18, 0x60, 0x80, 0x60, 0x18, 0x06, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00},
    /* 0x3D '=' */ {0x00, 0x00, 0x00, 0x00, 0x00, 0x7E, 0x00, 0x00, 0x7E, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00},
    /* 0x3E '>' */ {0x00, 0x00, 0x00, 0xC0, 0x30, 0x0C, 0x02, 0x0C, 0x30, 0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00},
    /* 0x3F '?' */ {0x00, 0x00, 0x7C, 0xC6, 0xC6, 0x0C, 0x18, 0x18, 0x00, 0x18, 0x18, 0x00, 0x00, 0x00, 0x00, 0x00},
    /* 0x40 '@' */ {0x00, 0x00, 0x7C, 0xC6, 0xC6, 0xDE, 0xDE, 0xDE, 0xDC, 0xC0, 0x7C, 0x00, 0x00, 0x00, 0x00, 0x00},
    /* 0x41 'A' */ {0x00, 0x00, 0x10, 0x38, 0x6C, 0xC6, 0xC6, 0xFE, 0xC6, 0xC6, 0xC6, 0x00, 0x00, 0x00, 0x00, 0x00},
    /* 0x42 'B' */ {0x00, 0x00, 0xFC, 0x66, 0x66, 0x66, 0x7C, 0x66, 0x66, 0x66, 0xFC, 0x00, 0x00, 0x00, 0x00, 0x00},
    /* 0x43 'C' */ {0x00, 0x00, 0x3C, 0x66, 0xC2, 0xC0, 0xC0, 0xC0, 0xC2, 0x66, 0x3C, 0x00, 0x00, 0x00, 0x00, 0x00},
    /* 0x44 'D' */ {0x00, 0x00, 0xF8, 0x6C, 0x66, 0x66, 0x66, 0x66, 0x66, 0x6C, 0xF8, 0x00, 0x00, 0x00, 0x00, 0x00},
    /* 0x45 'E' */ {0x00, 0x00, 0xFE, 0x66, 0x62, 0x68, 0x78, 0x68, 0x62, 0x66, 0xFE, 0x00, 0x00, 0x00, 0x00, 0x00},
    /* 0x46 'F' */ {0x00, 0x00, 0xFE, 0x66, 0x62, 0x68, 0x78, 0x68, 0x60, 0x60, 0xF0, 0x00, 0x00, 0x00, 0x00, 0x00},
    /* 0x47 'G' */ {0x00, 0x00, 0x3C, 0x66, 0xC2, 0xC0, 0xC0, 0xDE, 0xC6, 0x66, 0x3A, 0x00, 0x00, 0x00, 0x00, 0x00},
    /* 0x48 'H' */ {0x00, 0x00, 0xC6, 0xC6, 0xC6, 0xC6, 0xFE, 0xC6, 0xC6, 0xC6, 0xC6, 0x00, 0x00, 0x00, 0x00, 0x00},
    /* 0x49 'I' */ {0x00, 0x00, 0x3C, 0x18, 0x18, 0x18, 0x18, 0x18, 0x18, 0x18, 0x3C, 0x00, 0x00, 0x00, 0x00, 0x00},
    /* 0x4A 'J' */ {0x00, 0x00, 0x1E, 0x0C, 0x0C, 0x0C, 0x0C, 0x0C, 0xCC, 0xCC, 0x78, 0x00, 0x00, 0x00, 0x00, 0x00},
    /* 0x4B 'K' */ {0x00, 0x00, 0xE6, 0x66, 0x6C, 0x6C, 0x78, 0x6C, 0x6C, 0x66, 0xE6, 0x00, 0x00, 0x00, 0x00, 0x00},
    /* 0x4C 'L' */ {0x00, 0x00, 0xF0, 0x60, 0x60, 0x60, 0x60, 0x60, 0x62, 0x66, 0xFE, 0x00, 0x00, 0x00, 0x00, 0x00},
    /* 0x4D 'M' */ {0x00, 0x00, 0xC6, 0xEE, 0xFE, 0xFE, 0xD6, 0xC6, 0xC6, 0xC6, 0xC6, 0x00, 0x00, 0x00, 0x00, 0x00},
    /* 0x4E 'N' */ {0x00, 0x00, 0xC6, 0xE6, 0xF6, 0xFE, 0xDE, 0xCE, 0xC6, 0xC6, 0xC6, 0x00, 0x00, 0x00, 0x00, 0x00},
    /* 0x4F 'O' */ {0x00, 0x00, 0x7C, 0xC6, 0xC6, 0xC6, 0xC6, 0xC6, 0xC6, 0xC6, 0x7C, 0x00, 0x00, 0x00, 0x00, 0x00},
    /* 0x50 'P' */ {0x00, 0x00, 0xFC, 0x66, 0x66, 0x66, 0x7C, 0x60, 0x60, 0x60, 0xF0, 0x00, 0x00, 0x00, 0x00, 0x00},
    /* 0x51 'Q' */ {0x00, 0x00, 0x7C, 0xC6, 0xC6, 0xC6, 0xC6, 0xC6, 0xD6, 0xDE, 0x7C, 0x0E, 0x00, 0x00, 0x00, 0x00},
    /* 0x52 'R' */ {0x00, 0x00, 0xFC, 0x66, 0x66, 0x66, 0x7C, 0x6C, 0x66, 0x66, 0xE6, 0x00, 0x00, 0x00, 0x00, 0x00},
    /* 0x53 'S' */ {0x00, 0x00, 0x7C, 0xC6, 0xC6, 0x60, 0x38, 0x0C, 0xC6, 0xC6, 0x7C, 0x00, 0x00, 0x00, 0x00, 0x00},
    /* 0x54 'T' */ {0x00, 0x00, 0x7E, 0x7E, 0x5A, 0x18, 0x18, 0x18, 0x18, 0x18, 0x3C, 0x00, 0x00, 0x00, 0x00, 0x00},
    /* 0x55 'U' */ {0x00, 0x00, 0xC6, 0xC6, 0xC6, 0xC6, 0xC6, 0xC6, 0xC6, 0xC6, 0x7C, 0x00, 0x00, 0x00, 0x00, 0x00},
    /* 0x56 'V' */ {0x00, 0x00, 0xC6, 0xC6, 0xC6, 0xC6, 0xC6, 0xC6, 0x6C, 0x38, 0x10, 0x00, 0x00, 0x00, 0x00, 0x00},
    /* 0x57 'W' */ {0x00, 0x00, 0xC6, 0xC6, 0xC6, 0xC6, 0xD6, 0xD6, 0xFE, 0xEE, 0x6C, 0x00, 0x00, 0x00, 0x00, 0x00},
    /* 0x58 'X' */ {0x00, 0x00, 0xC6, 0xC6, 0x6C, 0x7C, 0x38, 0x38, 0x7C, 0x6C, 0xC6, 0x00, 0x00, 0x00, 0x00, 0x00},
    /* 0x59 'Y' */ {0x00, 0x00, 0x66, 0x66, 0x66, 0x66, 0x3C, 0x18, 0x18, 0x18, 0x3C, 0x00, 0x00, 0x00, 0x00, 0x00},
    /* 0x5A 'Z' */ {0x00, 0x00, 0xFE, 0xC6, 0x86, 0x0C, 0x18, 0x30, 0x62, 0xC6, 0xFE, 0x00, 0x00, 0x00, 0x00, 0x00},
    /* 0x5B '[' */ {0x00, 0x00, 0x3C, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x3C, 0x00, 0x00, 0x00, 0x00, 0x00},
    /* 0x5C '\' */ {0x00, 0x00, 0x00, 0x00, 0x80, 0xC0, 0x60, 0x30, 0x18, 0x0C, 0x06, 0x02, 0x00, 0x00, 0x00, 0x00},
    /* 0x5D ']' */ {0x00, 0x00, 0x3C, 0x0C, 0x0C, 0x0C, 0x0C, 0x0C, 0x0C, 0x0C, 0x3C, 0x00, 0x00, 0x00, 0x00, 0x00},
    /* 0x5E '^' */ {0x00, 0x10, 0x38, 0x6C, 0xC6, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00},
    /* 0x5F '_' */ {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xFF, 0x00, 0x00, 0x00},
    /* 0x60 '`' */ {0x00, 0x30, 0x18, 0x0C, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00},
    /* 0x61 'a' */ {0x00, 0x00, 0x00, 0x00, 0x00, 0x78, 0x0C, 0x7C, 0xCC, 0xCC, 0x76, 0x00, 0x00, 0x00, 0x00, 0x00},
    /* 0x62 'b' */ {0x00, 0x00, 0xE0, 0x60, 0x60, 0x78, 0x6C, 0x66, 0x66, 0x66, 0x7C, 0x00, 0x00, 0x00, 0x00, 0x00},
    /* 0x63 'c' */ {0x00, 0x00, 0x00, 0x00, 0x00, 0x7C, 0xC6, 0xC0, 0xC0, 0xC6, 0x7C, 0x00, 0x00, 0x00, 0x00, 0x00},
    /* 0x64 'd' */ {0x00, 0x00, 0x1C, 0x0C, 0x0C, 0x3C, 0x6C, 0xCC, 0xCC, 0xCC, 0x76, 0x00, 0x00, 0x00, 0x00, 0x00},
    /* 0x65 'e' */ {0x00, 0x00, 0x00, 0x00, 0x00, 0x7C, 0xC6, 0xFE, 0xC0, 0xC6, 0x7C, 0x00, 0x00, 0x00, 0x00, 0x00},
    /* 0x66 'f' */ {0x00, 0x00, 0x38, 0x6C, 0x64, 0x60, 0xF0, 0x60, 0x60, 0x60, 0xF0, 0x00, 0x00, 0x00, 0x00, 0x00},
    /* 0x67 'g' */ {0x00, 0x00, 0x00, 0x00, 0x00, 0x76, 0xCC, 0xCC, 0xCC, 0x7C, 0x0C, 0xCC, 0x78, 0x00, 0x00, 0x00},
    /* 0x68 'h' */ {0x00, 0x00, 0xE0, 0x60, 0x60, 0x6C, 0x76, 0x66, 0x66, 0x66, 0xE6, 0x00, 0x00, 0x00, 0x00, 0x00},
    /* 0x69 'i' */ {0x00, 0x00, 0x18, 0x18, 0x00, 0x38, 0x18, 0x18, 0x18, 0x18, 0x3C, 0x00, 0x00, 0x00, 0x00, 0x00},
    /* 0x6A 'j' */ {0x00, 0x00, 0x06, 0x06, 0x00, 0x0E, 0x06, 0x06, 0x06, 0x06, 0x66, 0x66, 0x3C, 0x00, 0x00, 0x00},
    /* 0x6B 'k' */ {0x00, 0x00, 0xE0, 0x60, 0x60, 0x66, 0x6C, 0x78, 0x6C, 0x66, 0xE6, 0x00, 0x00, 0x00, 0x00, 0x00},
    /* 0x6C 'l' */ {0x00, 0x00, 0x38, 0x18, 0x18, 0x18, 0x18, 0x18, 0x18, 0x18, 0x3C, 0x00, 0x00, 0x00, 0x00, 0x00},
    /* 0x6D 'm' */ {0x00, 0x00, 0x00, 0x00, 0x00, 0xEC, 0xFE, 0xD6, 0xD6, 0xD6, 0xC6, 0x00, 0x00, 0x00, 0x00, 0x00},
    /* 0x6E 'n' */ {0x00, 0x00, 0x00, 0x00, 0x00, 0xDC, 0x66, 0x66, 0x66, 0x66, 0x66, 0x00, 0x00, 0x00, 0x00, 0x00},
    /* 0x6F 'o' */ {0x00, 0x00, 0x00, 0x00, 0x00, 0x7C, 0xC6, 0xC6, 0xC6, 0xC6, 0x7C, 0x00, 0x00, 0x00, 0x00, 0x00},
    /* 0x70 'p' */ {0x00, 0x00, 0x00, 0x00, 0x00, 0xDC, 0x66, 0x66, 0x66, 0x7C, 0x60, 0x60, 0xF0, 0x00, 0x00, 0x00},
    /* 0x71 'q' */ {0x00, 0x00, 0x00, 0x00, 0x00, 0x76, 0xCC, 0xCC, 0xCC, 0x7C, 0x0C, 0x0C, 0x1E, 0x00, 0x00, 0x00},
    /* 0x72 'r' */ {0x00, 0x00, 0x00, 0x00, 0x00, 0xDC, 0x76, 0x66, 0x60, 0x60, 0xF0, 0x00, 0x00, 0x00, 0x00, 0x00},
    /* 0x73 's' */ {0x00, 0x00, 0x00, 0x00, 0x00, 0x7C, 0xC6, 0x60, 0x18, 0xC6, 0x7C, 0x00, 0x00, 0x00, 0x00, 0x00},
    /* 0x74 't' */ {0x00, 0x00, 0x10, 0x30, 0x30, 0xFC, 0x30, 0x30, 0x30, 0x36, 0x1C, 0x00, 0x00, 0x00, 0x00, 0x00},
    /* 0x75 'u' */ {0x00, 0x00, 0x00, 0x00, 0x00, 0xCC, 0xCC, 0xCC, 0xCC, 0xCC, 0x76, 0x00, 0x00, 0x00, 0x00, 0x00},
    /* 0x76 'v' */ {0x00, 0x00, 0x00, 0x00, 0x00, 0xC6, 0xC6, 0xC6, 0x6C, 0x38, 0x10, 0x00, 0x00, 0x00, 0x00, 0x00},
    /* 0x77 'w' */ {0x00, 0x00, 0x00, 0x00, 0x00, 0xC6, 0xC6, 0xD6, 0xFE, 0xFE, 0x6C, 0x00, 0x00, 0x00, 0x00, 0x00},
    /* 0x78 'x' */ {0x00, 0x00, 0x00, 0x00, 0x00, 0xC6, 0x6C, 0x38, 0x38, 0x6C, 0xC6, 0x00, 0x00, 0x00, 0x00, 0x00},
    /* 0x79 'y' */ {0x00, 0x00, 0x00, 0x00, 0x00, 0xC6, 0xC6, 0xC6, 0xCE, 0x76, 0x06, 0xC6, 0x7C, 0x00, 0x00, 0x00},
    /* 0x7A 'z' */ {0x00, 0x00, 0x00, 0x00, 0x00, 0xFE, 0xCC, 0x18, 0x30, 0x66, 0xFE, 0x00, 0x00, 0x00, 0x00, 0x00},
    /* 0x7B '{' */ {0x00, 0x00, 0x0E, 0x18, 0x18, 0x18, 0x70, 0x18, 0x18, 0x18, 0x18, 0x0E, 0x00, 0x00, 0x00, 0x00},
    /* 0x7C '|' */ {0x00, 0x00, 0x18, 0x18, 0x18, 0x18, 0x18, 0x18, 0x18, 0x18, 0x18, 0x18, 0x00, 0x00, 0x00, 0x00},
    /* 0x7D '}' */ {0x00, 0x00, 0x70, 0x18, 0x18, 0x18, 0x0E, 0x18, 0x18, 0x18, 0x18, 0x70, 0x00, 0x00, 0x00, 0x00},
    /* 0x7E '~' */ {0x00, 0x00, 0x76, 0xDC, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00},
};

static void nomos_fb_draw_char_scaled(
    uint32_t* fb, uint32_t fb_w, uint32_t fb_h, int32_t x, int32_t y, char c, uint32_t fg_rgba, int32_t scale) {
    if (fb == NULL || (uint8_t)c < 0x20U || (uint8_t)c > 0x7EU || scale <= 0) {
        return;
    }
    const uint8_t* glyph = NOMOS_FONT_8X16[(uint8_t)c - 0x20U];
    for (int32_t row = 0; row < NOMOS_FONT_H; ++row) {
        uint8_t bits = glyph[row];
        if (bits == 0U) {
            continue;
        }
        for (int32_t sy = 0; sy < scale; ++sy) {
            int32_t py = y + row * scale + sy;
            if (py < 0 || py >= (int32_t)fb_h) {
                continue;
            }
            uint32_t* dst = fb + (uint32_t)py * fb_w;
            for (int32_t col = 0; col < NOMOS_FONT_W; ++col) {
                if ((bits & (uint8_t)(0x80U >> (unsigned)col)) != 0U) {
                    for (int32_t sx = 0; sx < scale; ++sx) {
                        int32_t px = x + col * scale + sx;
                        if (px >= 0 && px < (int32_t)fb_w) {
                            dst[px] = fg_rgba;
                        }
                    }
                }
            }
        }
    }
}

void nomos_fb_draw_char(uint32_t* fb, uint32_t fb_w, uint32_t fb_h, int32_t x, int32_t y, char c, uint32_t fg_rgba) {
    nomos_fb_draw_char_scaled(fb, fb_w, fb_h, x, y, c, fg_rgba, 1);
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
    int32_t cell_w = NOMOS_FONT_W * scale;
    if (fb == NULL || text == NULL || scale <= 0 || max_w < cell_w) {
        return;
    }
    int32_t cur_x = x;
    int32_t end_x = x + max_w;
    for (size_t i = 0U; text[i] != '\0'; ++i) {
        if (cur_x + cell_w > end_x) {
            break;
        }
        nomos_fb_draw_char_scaled(fb, fb_w, fb_h, cur_x, y, text[i], fg_rgba, scale);
        cur_x += cell_w;
    }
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
            .accent     = 0xFF00FFCCU,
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
    ui->scale          = 1;
}

void nomos_ui_set_scale(nomos_ui_client_t* ui, int32_t scale) {
    if (ui != NULL) {
        ui->scale = (scale >= 2) ? 2 : 1;
    }
}

void nomos_ui_begin(nomos_ui_client_t* ui, const char* window_title, int32_t x, int32_t y, int32_t w, int32_t h) {
    int32_t s           = ui->scale >= 2 ? 2 : 1;
    ui->window_title    = window_title != NULL ? window_title : "Window";
    ui->win_x           = x;
    ui->win_y           = y;
    ui->win_w           = w;
    ui->win_h           = h;
    ui->layout_cursor_y = y + 30 * s; /* 24*s header + 6*s top padding */
    ui->widget_count    = 0U;
    ui->intent_count    = 0U;

    /* Drain incoming `^UiIntent` messages from user input or authorized AI agents */
    if (ui->intent_recv_ep != NOMOS_CAP_INVALID) {
        nomos_ipc_msg_t msg;
        while (ui->intent_count < NOMOS_UI_MAX_INTENTS &&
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

static void init_widget_strings(nomos_ui_widget_spec_t* w, const char* id_kw, const char* label) {
    const char* raw_id = (id_kw != NULL && id_kw[0] == ':') ? (id_kw + 1U) : (id_kw != NULL ? id_kw : "w");
    ui_strlcpy(w->id_buf, sizeof(w->id_buf), raw_id, ui_strlen(raw_id));
    w->id_kw = w->id_buf;
    ui_strlcpy(w->label_buf, sizeof(w->label_buf), label != NULL ? label : "", ui_strlen(label));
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
        int32_t                 s = ui->scale >= 2 ? 2 : 1;
        nomos_ui_widget_spec_t* w = &ui->widgets[ui->widget_count++];
        ui_zero(w, sizeof(*w));
        w->role = "button";
        init_widget_strings(w, id_kw, label);
        w->val = triggered ? 1 : 0;
        w->x   = ui->win_x + 8 * s;
        w->y   = ui->layout_cursor_y;
        w->w   = ui->win_w - 16 * s;
        w->h   = 24 * s;
        ui->layout_cursor_y += 28 * s;
    }
    return triggered;
}

bool nomos_ui_button_row(nomos_ui_client_t* ui,
                         uint32_t           count,
                         const char* const* id_kws,
                         const char* const* labels,
                         int32_t*           clicked_idx_out) {
    if (clicked_idx_out != NULL) {
        *clicked_idx_out = -1;
    }
    if (ui == NULL || count == 0U || id_kws == NULL || labels == NULL) {
        return false;
    }
    int32_t s           = ui->scale >= 2 ? 2 : 1;
    bool    any_clicked = false;
    int32_t gap         = 6 * s;
    int32_t avail_w     = ui->win_w - 16 * s - gap * ((int32_t)count - 1);
    int32_t cell_w      = avail_w / (int32_t)count;
    int32_t row_y       = ui->layout_cursor_y;

    for (uint32_t c = 0U; c < count; ++c) {
        bool trig = false;
        for (uint32_t i = 0U; i < ui->intent_count; ++i) {
            if (ui->intents[i].valid && ui_streq(ui->intents[i].target_kw, id_kws[c]) &&
                ui_streq(ui->intents[i].op, "invoke")) {
                trig = true;
            }
        }
        if (trig && !any_clicked) {
            any_clicked = true;
            if (clicked_idx_out != NULL) {
                *clicked_idx_out = (int32_t)c;
            }
        }
        if (ui->widget_count < NOMOS_UI_MAX_WIDGETS) {
            nomos_ui_widget_spec_t* w = &ui->widgets[ui->widget_count++];
            ui_zero(w, sizeof(*w));
            w->role = "button";
            init_widget_strings(w, id_kws[c], labels[c]);
            w->val = trig ? 1 : 0;
            w->x   = ui->win_x + 8 * s + (int32_t)c * (cell_w + gap);
            w->y   = row_y;
            w->w   = cell_w;
            w->h   = 24 * s;
        }
    }
    ui->layout_cursor_y += 28 * s;
    return any_clicked;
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
        int32_t                 s = ui->scale >= 2 ? 2 : 1;
        nomos_ui_widget_spec_t* w = &ui->widgets[ui->widget_count++];
        ui_zero(w, sizeof(*w));
        w->role = "slider";
        init_widget_strings(w, id_kw, label);
        w->val     = *val_inout;
        w->min_val = min_val;
        w->max_val = max_val;
        w->x       = ui->win_x + 8 * s;
        w->y       = ui->layout_cursor_y;
        w->w       = ui->win_w - 16 * s;
        w->h       = 24 * s;
        ui->layout_cursor_y += 28 * s;
    }
    return changed;
}

void nomos_ui_label(nomos_ui_client_t* ui, const char* id_kw, const char* text, uint32_t fg_rgba) {
    if (ui != NULL && ui->widget_count < NOMOS_UI_MAX_WIDGETS) {
        int32_t                 s = ui->scale >= 2 ? 2 : 1;
        nomos_ui_widget_spec_t* w = &ui->widgets[ui->widget_count++];
        ui_zero(w, sizeof(*w));
        w->role = "label";
        init_widget_strings(w, id_kw, text);
        w->x        = ui->win_x + 8 * s;
        w->y        = ui->layout_cursor_y;
        w->w        = ui->win_w - 16 * s;
        w->h        = 17 * s;
        w->aux_rgba = fg_rgba;
        ui->layout_cursor_y += 22 * s;
    }
}

void nomos_ui_text_editor(nomos_ui_client_t* ui,
                          const char*        id_kw,
                          uint32_t           buffer_cap_slot_idx,
                          int64_t            cursor_line) {
    if (ui->widget_count < NOMOS_UI_MAX_WIDGETS) {
        nomos_ui_widget_spec_t* w = &ui->widgets[ui->widget_count++];
        ui_zero(w, sizeof(*w));
        w->role = "text-editor";
        init_widget_strings(w, id_kw, "TextBuffer");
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
        int32_t                 s = ui->scale >= 2 ? 2 : 1;
        nomos_ui_widget_spec_t* w = &ui->widgets[ui->widget_count++];
        ui_zero(w, sizeof(*w));
        w->role = "canvas";
        init_widget_strings(w, id_kw, spirv_words != NULL ? "SPIR-V ^Canvas" : "2D ^Canvas");
        w->val      = (int64_t)spirv_word_count;
        w->x        = ui->win_x + 8 * s;
        w->y        = ui->layout_cursor_y;
        w->w        = w_px;
        w->h        = h_px;
        w->aux_rgba = clear_rgba;
        ui->layout_cursor_y += h_px + 8 * s;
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
        ndron_set_bytes_kind(
            &b, kv_val_off(w_kv, 2U), NDRON_STRING, ws->label_buf, (uint32_t)ui_strlen(ws->label_buf));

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

/* ---------------- Compositor, Pointer Hit-Testing, & AI Agent Bus ---------------- */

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
            if (comp->focused_slot == 0U) {
                comp->focused_slot = i;
            }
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

    if (agent_pid == comp->comp_pid) {
        return nomos_sys_chan_send(comp->kernel,
                                   comp->comp_pid,
                                   comp->windows[slot].intent_send_ep,
                                   intent_dron_arena_cap,
                                   NOMOS_XFER_MOVE,
                                   NULL,
                                   0U);
    }

    /* Move arena from agent -> compositor -> target window's event mailbox */
    nomos_cap_t relay_a = NOMOS_CAP_INVALID;
    nomos_cap_t relay_b = NOMOS_CAP_INVALID;
    st                  = nomos_sys_chan_create(comp->kernel, agent_pid, 2U, &relay_a, &relay_b);
    if (st != NOMOS_OK) {
        return st;
    }
    nomos_cap_t comp_rx_ep = NOMOS_CAP_INVALID;
    st                     = nomos_sys_chan_grant_ep(comp->kernel, agent_pid, relay_b, comp->comp_pid, &comp_rx_ep);
    if (st != NOMOS_OK) {
        (void)nomos_sys_cap_drop(comp->kernel, agent_pid, relay_a);
        (void)nomos_sys_cap_drop(comp->kernel, agent_pid, relay_b);
        return st;
    }
    st = nomos_sys_chan_send(comp->kernel, agent_pid, relay_a, intent_dron_arena_cap, NOMOS_XFER_MOVE, NULL, 0U);
    if (st != NOMOS_OK) {
        (void)nomos_sys_cap_drop(comp->kernel, agent_pid, relay_a);
        (void)nomos_sys_cap_drop(comp->kernel, comp->comp_pid, comp_rx_ep);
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

static nomos_status_t comp_emit_intent(
    nomos_compositor_t* comp, uint32_t win_slot, const char* id_kw, uint32_t id_len, const char* op, int64_t val) {
    nomos_cap_t    icap = NOMOS_CAP_INVALID;
    void*          imem = NULL;
    nomos_status_t st   = nomos_sys_arena_create(comp->kernel, comp->comp_pid, &icap, &imem);
    if (st != NOMOS_OK) {
        return st;
    }
    ndron_builder_t b;
    ndron_builder_init(&b, imem, NDRON_ARENA_QUANTUM);
    uint32_t root = 0U;
    uint32_t map  = 0U;
    uint32_t kv   = 0U;
    ndron_alloc_slots(&b, 1U, &root);
    ndron_set_tagged(&b, root, "UiIntent", 8U, &map);
    ndron_set_map(&b, map, 3U, &kv);
    set_kv_kw(&b, kv, 0U, "target");
    ndron_set_sym_kind(&b, kv_val_off(kv, 0U), NDRON_KEYWORD, id_kw, id_len);
    set_kv_kw(&b, kv, 1U, "op");
    ndron_set_sym_kind(&b, kv_val_off(kv, 1U), NDRON_KEYWORD, op, (uint32_t)ui_strlen(op));
    set_kv_kw(&b, kv, 2U, "value");
    ndron_set_int(&b, kv_val_off(kv, 2U), val);
    if (ndron_builder_finish(&b, root, NULL, NULL) != NDRON_OK) {
        (void)nomos_sys_cap_drop(comp->kernel, comp->comp_pid, icap);
        return NOMOS_ERR_INVALID_DRON;
    }
    st = nomos_sys_chan_send(
        comp->kernel, comp->comp_pid, comp->windows[win_slot].intent_send_ep, icap, NOMOS_XFER_MOVE, NULL, 0U);
    if (st != NOMOS_OK) {
        (void)nomos_sys_cap_drop(comp->kernel, comp->comp_pid, icap);
    }
    return st;
}

nomos_status_t nomos_compositor_pointer_event(
    nomos_compositor_t* comp, int32_t mx, int32_t my, bool left_down, bool left_just_pressed, bool* handled_out) {
    if (handled_out != NULL) {
        *handled_out = false;
    }
    if (comp == NULL) {
        return NOMOS_ERR_NULL;
    }
    if (!left_down && !left_just_pressed) {
        return NOMOS_OK;
    }

    for (uint32_t idx = NOMOS_UI_MAX_WINDOWS - 1U; idx >= 1U; --idx) {
        if (!comp->windows[idx].active) {
            continue;
        }
        const void* arena = NULL;
        if (nomos_sys_slot_read_latest(comp->kernel, comp->comp_pid, comp->windows[idx].slot_read_cap, &arena, NULL) !=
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
        if (mx < wx || mx >= wx + ww || my < wy || my >= wy + wh) {
            continue;
        }
        if (left_just_pressed) {
            comp->focused_slot = idx;
        }

        const ndron_val_t* widgets = ndron_map_get_kw(arena, fmap, ":widgets");
        if (widgets == NULL || widgets->kind != (uint8_t)NDRON_LIST) {
            break;
        }
        for (uint32_t i = 0U; i < widgets->sym_or_len; ++i) {
            const ndron_val_t* wmap   = ndron_tagged_inner(ndron_list_get(widgets, i));
            const ndron_val_t* wb     = ndron_map_get_kw(arena, wmap, ":bounds");
            const ndron_val_t* id_v   = ndron_map_get_kw(arena, wmap, ":id");
            const ndron_val_t* role_v = ndron_map_get_kw(arena, wmap, ":role");
            const ndron_val_t* val_v  = ndron_map_get_kw(arena, wmap, ":value");
            const ndron_val_t* rng_v  = ndron_map_get_kw(arena, wmap, ":range");
            if (wb == NULL || wb->sym_or_len < 4U || id_v == NULL || role_v == NULL) {
                continue;
            }
            int32_t cx = (int32_t)ndron_list_get(wb, 0U)->as.i64;
            int32_t cy = (int32_t)ndron_list_get(wb, 1U)->as.i64;
            int32_t cw = (int32_t)ndron_list_get(wb, 2U)->as.i64;
            int32_t ch = (int32_t)ndron_list_get(wb, 3U)->as.i64;
            if (mx < cx || mx >= cx + cw || my < cy || my >= cy + ch) {
                continue;
            }
            uint32_t    id_len = 0U;
            const char* id_str = ndron_sym_lookup(arena, id_v->sym_or_len, &id_len);
            const char* role   = ndron_sym_lookup(arena, role_v->sym_or_len, NULL);

            if (ui_streq(role, "button") && left_just_pressed) {
                nomos_status_t st = comp_emit_intent(comp, idx, id_str, id_len, "invoke", 1);
                if (st == NOMOS_OK && handled_out != NULL) {
                    *handled_out = true;
                }
                return st;
            }
            if (ui_streq(role, "slider") && left_down && rng_v != NULL && rng_v->sym_or_len >= 2U) {
                int64_t lo    = ndron_list_get(rng_v, 0U)->as.i64;
                int64_t hi    = ndron_list_get(rng_v, 1U)->as.i64;
                int64_t denom = cw > 1 ? (int64_t)(cw - 1) : 1;
                int64_t nv    = lo + ((int64_t)(mx - cx) * (hi - lo)) / denom;
                if (nv < lo) {
                    nv = lo;
                }
                if (nv > hi) {
                    nv = hi;
                }
                int64_t cur = val_v != NULL ? val_v->as.i64 : lo;
                if (nv != cur || left_just_pressed) {
                    nomos_status_t st = comp_emit_intent(comp, idx, id_str, id_len, "set-value", nv);
                    if (st == NOMOS_OK && handled_out != NULL) {
                        *handled_out = true;
                    }
                    return st;
                }
            }
        }
        break;
    }
    return NOMOS_OK;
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

static void stroke_rect_scaled(
    uint32_t* fb, uint32_t fb_w, uint32_t fb_h, int32_t x, int32_t y, int32_t w, int32_t h, int32_t t, uint32_t rgba) {
    if (w <= t || h <= t || t <= 0) {
        return;
    }
    fill_rect(fb, fb_w, fb_h, x, y, w, t, rgba);
    fill_rect(fb, fb_w, fb_h, x, y + h - t, w, t, rgba);
    fill_rect(fb, fb_w, fb_h, x, y, t, h, rgba);
    fill_rect(fb, fb_w, fb_h, x + w - t, y, t, h, rgba);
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

    uint32_t drawn = 0U;
    for (uint32_t sl = 1U; sl < NOMOS_UI_MAX_WINDOWS; ++sl) {
        if (!comp->windows[sl].active) {
            continue;
        }
        const void* arena = NULL;
        if (nomos_sys_slot_read_latest(comp->kernel, comp->comp_pid, comp->windows[sl].slot_read_cap, &arena, NULL) !=
            NOMOS_OK) {
            continue;
        }
        const ndron_val_t* fmap    = ndron_tagged_inner(ndron_root(arena));
        const ndron_val_t* bounds  = ndron_map_get_kw(arena, fmap, ":bounds");
        const ndron_val_t* title_v = ndron_map_get_kw(arena, fmap, ":title");
        if (bounds == NULL || bounds->sym_or_len < 4U) {
            continue;
        }
        int32_t wx = (int32_t)ndron_list_get(bounds, 0U)->as.i64;
        int32_t wy = (int32_t)ndron_list_get(bounds, 1U)->as.i64;
        int32_t ww = (int32_t)ndron_list_get(bounds, 2U)->as.i64;
        int32_t wh = (int32_t)ndron_list_get(bounds, 3U)->as.i64;

        if (desktop_chrome) {
            fill_rect(fb_rgba, fb_w, fb_h, wx + 4 * s, wy + 4 * s, ww, wh, 0xFF090C12U);
        }

        uint32_t border_c = (desktop_chrome && comp->focused_slot == sl) ? th.accent : th.win_border;
        fill_rect(fb_rgba, fb_w, fb_h, wx - s, wy - s, ww + 2 * s, wh + 2 * s, border_c);
        fill_rect(fb_rgba, fb_w, fb_h, wx, wy, ww, wh, th.win_bg);
        fill_rect(fb_rgba, fb_w, fb_h, wx, wy, ww, 24 * s, th.header_bg);

        if (title_v != NULL && title_v->kind == (uint8_t)NDRON_STRING && ww > 24 * s) {
            uint32_t       tlen = 0U;
            const uint8_t* tptr = ndron_bytes_ptr(title_v, &tlen);
            char           tbuf[80];
            ui_strlcpy(tbuf, sizeof(tbuf), (const char*)tptr, tlen);
            nomos_fb_draw_text_scaled(fb_rgba, fb_w, fb_h, wx + 10 * s, wy + 4 * s, ww - 20 * s, tbuf, th.text_fg, s);
        }

        const ndron_val_t* widgets = ndron_map_get_kw(arena, fmap, ":widgets");
        if (widgets == NULL || widgets->kind != (uint8_t)NDRON_LIST) {
            continue;
        }
        for (uint32_t i = 0U; i < widgets->sym_or_len; ++i) {
            const ndron_val_t* wmap    = ndron_tagged_inner(ndron_list_get(widgets, i));
            const ndron_val_t* wb      = ndron_map_get_kw(arena, wmap, ":bounds");
            const ndron_val_t* role_v  = ndron_map_get_kw(arena, wmap, ":role");
            const ndron_val_t* label_v = ndron_map_get_kw(arena, wmap, ":label");
            const ndron_val_t* val_v   = ndron_map_get_kw(arena, wmap, ":value");
            const ndron_val_t* rng_v   = ndron_map_get_kw(arena, wmap, ":range");
            if (wb == NULL || wb->sym_or_len < 4U || role_v == NULL) {
                continue;
            }
            int32_t     cx   = (int32_t)ndron_list_get(wb, 0U)->as.i64;
            int32_t     cy   = (int32_t)ndron_list_get(wb, 1U)->as.i64;
            int32_t     cw   = (int32_t)ndron_list_get(wb, 2U)->as.i64;
            int32_t     ch   = (int32_t)ndron_list_get(wb, 3U)->as.i64;
            const char* role = ndron_sym_lookup(arena, role_v->sym_or_len, NULL);

            char lbuf[104];
            lbuf[0] = '\0';
            if (label_v != NULL && label_v->kind == (uint8_t)NDRON_STRING) {
                uint32_t       llen = 0U;
                const uint8_t* lptr = ndron_bytes_ptr(label_v, &llen);
                ui_strlcpy(lbuf, sizeof(lbuf), (const char*)lptr, llen);
            }
            bool hovered =
                desktop_chrome && (hover_x >= cx && hover_x < cx + cw && hover_y >= cy && hover_y < cy + ch);

            if (ui_streq(role, "label")) {
                uint32_t fg = (rng_v != NULL && rng_v->sym_or_len >= 3U && ndron_list_get(rng_v, 2U)->as.i64 != 0)
                                  ? (uint32_t)ndron_list_get(rng_v, 2U)->as.i64
                                  : th.text_fg;
                nomos_fb_draw_text_scaled(fb_rgba, fb_w, fb_h, cx + 2 * s, cy, cw - 4 * s, lbuf, fg, s);
            } else if (ui_streq(role, "canvas") && rng_v != NULL && rng_v->sym_or_len >= 3U) {
                uint32_t canvas_bg = (uint32_t)ndron_list_get(rng_v, 2U)->as.i64;
                fill_rect(fb_rgba, fb_w, fb_h, cx, cy, cw, ch, canvas_bg != 0U ? canvas_bg : th.accent);
                stroke_rect_scaled(fb_rgba, fb_w, fb_h, cx, cy, cw, ch, s, th.win_border);
                if (desktop_chrome && cw >= 64 * s && ch >= 32 * s) {
                    int32_t bars  = 24;
                    int32_t bar_w = (cw - 20 * s) / bars;
                    for (int32_t b = 0; b < bars; ++b) {
                        uint32_t wave = ((uint32_t)b * 29U + anim_tick * 4U) & 63U;
                        int32_t  amp  = (wave < 32U) ? (int32_t)wave : (int32_t)(63U - wave);
                        int32_t  bh   = 6 * s + (amp * (ch - 28 * s)) / 32;
                        int32_t  bx   = cx + 10 * s + b * bar_w;
                        int32_t  by   = cy + ch - 6 * s - bh;
                        fill_rect(fb_rgba, fb_w, fb_h, bx, by, bar_w - 3 * s, bh, th.accent);
                    }
                    nomos_fb_draw_text_scaled(
                        fb_rgba, fb_w, fb_h, cx + 6 * s, cy + 4 * s, cw - 12 * s, lbuf, 0xFFFFFFFFU, s);
                }
            } else if (ui_streq(role, "slider") && rng_v != NULL && rng_v->sym_or_len >= 2U) {
                fill_rect(fb_rgba, fb_w, fb_h, cx, cy, cw, ch, th.widget_bg);
                int64_t lo  = ndron_list_get(rng_v, 0U)->as.i64;
                int64_t hi  = ndron_list_get(rng_v, 1U)->as.i64;
                int64_t cur = val_v != NULL ? val_v->as.i64 : lo;
                if (hi > lo && cur > lo) {
                    int32_t fill_w = (int32_t)(((cur - lo) * cw) / (hi - lo));
                    fill_rect(fb_rgba, fb_w, fb_h, cx, cy, fill_w, ch, th.accent);
                }
                stroke_rect_scaled(fb_rgba, fb_w, fb_h, cx, cy, cw, ch, s, hovered ? th.text_fg : th.win_border);
                if (ch >= 18 * s && cw >= 32 * s) {
                    char   sline[120];
                    size_t ll = ui_strlen(lbuf);
                    ui_strlcpy(sline, sizeof(sline), lbuf, ll);
                    if (ll + 3U < sizeof(sline)) {
                        sline[ll++] = ':';
                        sline[ll++] = ' ';
                        (void)ui_fmt_i64(sline + ll, sizeof(sline) - ll, cur);
                    }
                    nomos_fb_draw_text_scaled(
                        fb_rgba, fb_w, fb_h, cx + 6 * s, cy + 4 * s, cw - 12 * s, sline, th.text_fg, s);
                }
            } else {
                bool     active = (val_v != NULL && val_v->as.i64 != 0);
                uint32_t bg     = active ? th.accent : (hovered ? th.header_bg : th.widget_bg);
                fill_rect(fb_rgba, fb_w, fb_h, cx, cy, cw, ch, bg);
                stroke_rect_scaled(fb_rgba, fb_w, fb_h, cx, cy, cw, ch, s, hovered ? th.accent : th.win_border);
                if (ch >= 18 * s && cw >= 16 * s) {
                    int32_t text_w = (int32_t)ui_strlen(lbuf) * NOMOS_FONT_W * s;
                    int32_t tx     = (text_w + 12 * s < cw) ? (cx + (cw - text_w) / 2) : (cx + 6 * s);
                    nomos_fb_draw_text_scaled(fb_rgba, fb_w, fb_h, tx, cy + 4 * s, cw - 8 * s, lbuf, th.text_fg, s);
                }
            }
            drawn++;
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

    /* Top OS System Bar (26 * s px) */
    fill_rect(fb_rgba, fb_w, fb_h, 0, 0, (int32_t)fb_w, 26 * s, th.header_bg);
    fill_rect(fb_rgba, fb_w, fb_h, 0, 26 * s, (int32_t)fb_w, s, th.accent);
    if (status_left != NULL) {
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
