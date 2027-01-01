#include <nomos/ndron.h>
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

int main(void) {
    uint8_t arena_a[NDRON_ARENA_QUANTUM] __attribute__((aligned(16)));
    uint8_t arena_b[NDRON_ARENA_QUANTUM] __attribute__((aligned(16)));

    const char* src = "; Nomos package & UI frame fixture\n"
                      "^Package {"
                      "  :name \"bred\""
                      "  :version 2"
                      "  :scale 1.5"
                      "  :active #t"
                      "  :fallback nil"
                      "  :display @cap/3"
                      "  :entry @blake3/4a1e"
                      "  :dims (1280 800)"
                      "  :magic #x\"deadbeef\""
                      "}";

    uint32_t used_bytes = 0U;
    CHECK(ndron_parse_text(src, strlen(src), arena_a, sizeof(arena_a), &used_bytes) == NDRON_OK);
    CHECK(used_bytes > sizeof(ndron_header_t) && (used_bytes & 7U) == 0U);
    CHECK(ndron_validate(arena_a, sizeof(arena_a)) == NDRON_OK);
    CHECK(!ndron_is_pod_arena(arena_a));
    CHECK(ndron_header(arena_a)->cap_count == 4U);

    /* Relocate raw bytes via memcpy to a completely different address and poison arena_a! */
    memset(arena_b, 0, sizeof(arena_b));
    memcpy(arena_b, arena_a, used_bytes);
    memset(arena_a, 0xAA, sizeof(arena_a));

    /* Zero-parse O(1) reads directly out of relocated arena_b */
    CHECK(ndron_validate(arena_b, sizeof(arena_b)) == NDRON_OK);
    const ndron_val_t* root = ndron_root(arena_b);
    CHECK(root != NULL && root->kind == NDRON_TAGGED);

    uint32_t    tag_len = 0U;
    const char* tag     = ndron_sym_lookup(arena_b, root->sym_or_len, &tag_len);
    CHECK(tag != NULL && tag_len == 7U && memcmp(tag, "Package", 7U) == 0);

    const ndron_val_t* pkg = ndron_tagged_inner(root);
    CHECK(pkg != NULL && pkg->kind == NDRON_MAP);

    const ndron_val_t* name_v   = ndron_map_get_kw(arena_b, pkg, ":name");
    uint32_t           name_len = 0U;
    const uint8_t*     name_ptr = ndron_bytes_ptr(name_v, &name_len);
    CHECK(name_ptr != NULL && name_len == 4U && memcmp(name_ptr, "bred", 4U) == 0);

    const ndron_val_t* ver_v = ndron_map_get_kw(arena_b, pkg, "version");
    CHECK(ver_v != NULL && ver_v->kind == NDRON_INT64 && ver_v->as.i64 == 2);

    const ndron_val_t* disp_v = ndron_map_get_kw(arena_b, pkg, ":display");
    CHECK(disp_v != NULL && disp_v->kind == NDRON_CAP && disp_v->sym_or_len == 3U);

    const ndron_val_t* dims_v = ndron_map_get_kw(arena_b, pkg, ":dims");
    CHECK(dims_v != NULL && dims_v->kind == NDRON_LIST && dims_v->sym_or_len == 2U);
    CHECK(ndron_list_get(dims_v, 0U)->as.i64 == 1280);
    CHECK(ndron_list_get(dims_v, 1U)->as.i64 == 800);

    const ndron_val_t* magic_v           = ndron_map_get_kw(arena_b, pkg, ":magic");
    uint32_t           magic_len         = 0U;
    const uint8_t*     magic_bytes       = ndron_bytes_ptr(magic_v, &magic_len);
    const uint8_t      expected_magic[4] = {0xDE, 0xAD, 0xBE, 0xEF};
    CHECK(magic_bytes != NULL && magic_len == 4U && memcmp(magic_bytes, expected_magic, 4U) == 0);

    /* Text round-trip equivalence */
    char   formatted[1024];
    size_t formatted_len = 0U;
    CHECK(ndron_format_text(arena_b, formatted, sizeof(formatted), &formatted_len) == NDRON_OK);
    CHECK(ndron_parse_text(formatted, formatted_len, arena_a, sizeof(arena_a), NULL) == NDRON_OK);
    const ndron_val_t* rt_map = ndron_tagged_inner(ndron_root(arena_a));
    CHECK(ndron_map_get_kw(arena_a, rt_map, ":version")->as.i64 == 2);

    /* POD-only identification for PodRing safety law */
    CHECK(ndron_parse_text("-9876543210", 11U, arena_a, sizeof(arena_a), NULL) == NDRON_OK);
    CHECK(ndron_is_pod_arena(arena_a));
    CHECK(ndron_root(arena_a)->as.i64 == -9876543210LL);

    printf("All DRON v2 zero-parse arena tests passed.\n");
    return 0;
}
