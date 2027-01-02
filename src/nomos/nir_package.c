#include "lang_nir_internal.h"

nomos_status_t nomos_package_build_nir(
    void* arena_16k, const char* pkg_name, const char* lang_name, const nir_module_t* mod, uint32_t* total_bytes_out) {
    if (arena_16k == NULL || pkg_name == NULL || mod == NULL) {
        return NOMOS_ERR_NULL;
    }
    if (nir_verify(mod, NULL) != NIR_OK) {
        return NOMOS_ERR_INVALID_DRON;
    }

    uint8_t wire[4096];
    size_t  wire_len = 0U;
    if (nir_serialize(mod, wire, sizeof(wire), &wire_len) != NIR_OK) {
        return NOMOS_ERR_NO_MEMORY;
    }

    const char*     lang = (lang_name != NULL && lang_name[0] != '\0') ? lang_name : "nir";
    ndron_builder_t b;
    if (ndron_builder_init(&b, arena_16k, NDRON_ARENA_QUANTUM) != NDRON_OK) {
        return NOMOS_ERR_NO_MEMORY;
    }

    uint32_t root = 0U;
    uint32_t map  = 0U;
    uint32_t kv   = 0U;
    ndron_alloc_slots(&b, 1U, &root);
    ndron_set_tagged(&b, root, "Package", 7U, &map);
    ndron_set_map(&b, map, 4U, &kv);

    ndron_set_sym_kind(&b, kv + 0U, NDRON_KEYWORD, "name", 4U);
    ndron_set_bytes_kind(&b, kv + 16U, NDRON_STRING, pkg_name, (uint32_t)ln_strlen(pkg_name));

    ndron_set_sym_kind(&b, kv + 32U, NDRON_KEYWORD, "lang", 4U);
    ndron_set_bytes_kind(&b, kv + 48U, NDRON_STRING, lang, (uint32_t)ln_strlen(lang));

    ndron_set_sym_kind(&b, kv + 64U, NDRON_KEYWORD, "arity", 5U);
    ndron_set_int(&b, kv + 80U, (int64_t)mod->param_count);

    ndron_set_sym_kind(&b, kv + 96U, NDRON_KEYWORD, "nir", 3U);
    ndron_set_bytes_kind(&b, kv + 112U, NDRON_BYTES, wire, (uint32_t)wire_len);

    if (ndron_builder_finish(&b, root, NULL, total_bytes_out) != NDRON_OK) {
        return NOMOS_ERR_INVALID_DRON;
    }
    return NOMOS_OK;
}

nomos_status_t nomos_package_extract_nir(
    const void* pkg_arena, size_t arena_cap_bytes, nir_module_t* out_mod, char* name_out, size_t name_cap) {
    if (pkg_arena == NULL || out_mod == NULL) {
        return NOMOS_ERR_NULL;
    }
    if (ndron_validate(pkg_arena, arena_cap_bytes) != NDRON_OK) {
        return NOMOS_ERR_INVALID_DRON;
    }
    const ndron_val_t* root = ndron_root(pkg_arena);
    if (root == NULL || root->kind != (uint8_t)NDRON_TAGGED) {
        return NOMOS_ERR_INVALID_DRON;
    }
    uint32_t    tlen = 0U;
    const char* tag  = ndron_sym_lookup(pkg_arena, root->sym_or_len, &tlen);
    if (tag == NULL || !ln_eq_lit(tag, tlen, "Package")) {
        return NOMOS_ERR_INVALID_DRON;
    }
    const ndron_val_t* pmap = ndron_tagged_inner(root);
    if (name_out != NULL && name_cap > 0U) {
        const ndron_val_t* nv   = ndron_map_get_kw(pkg_arena, pmap, ":name");
        uint32_t           nlen = 0U;
        const uint8_t*     nptr = ndron_bytes_ptr(nv, &nlen);
        ln_strlcpy(name_out, name_cap, (const char*)nptr, nlen);
    }
    const ndron_val_t* nir_v = ndron_map_get_kw(pkg_arena, pmap, ":nir");
    if (nir_v == NULL || nir_v->kind != (uint8_t)NDRON_BYTES) {
        return NOMOS_ERR_INVALID_DRON;
    }
    uint32_t       wlen = 0U;
    const uint8_t* wptr = ndron_bytes_ptr(nir_v, &wlen);
    if (wptr == NULL || nir_deserialize(wptr, wlen, out_mod) != NIR_OK) {
        return NOMOS_ERR_INVALID_DRON;
    }
    return NOMOS_OK;
}
