#include "ndron_internal.h"

ndron_status_t ndron_builder_init(ndron_builder_t* b, void* buf, uint32_t capacity) {
    if (b == NULL || buf == NULL) {
        return NDRON_ERR_NULL;
    }
    if (((uintptr_t)buf & 7U) != 0U) {
        return NDRON_ERR_ALIGNMENT;
    }
    if (capacity < sizeof(ndron_header_t) + sizeof(ndron_val_t)) {
        return NDRON_ERR_CAPACITY;
    }
    mem_zero(b, sizeof(*b));
    mem_zero(buf, sizeof(ndron_header_t));
    b->buf      = (uint8_t*)buf;
    b->capacity = capacity;
    b->cursor   = (uint32_t)sizeof(ndron_header_t);
    return NDRON_OK;
}

ndron_status_t ndron_intern(ndron_builder_t* b, const char* str, uint32_t len, uint32_t* sym_id_out) {
    if (b == NULL || (str == NULL && len > 0U) || sym_id_out == NULL) {
        return NDRON_ERR_NULL;
    }
    for (uint32_t i = 0; i < b->sym_count; ++i) {
        if (b->sym_str_lens[i] == len && mem_eq(b->buf + b->sym_str_offsets[i], str, len)) {
            *sym_id_out = i;
            return NDRON_OK;
        }
    }
    if (b->sym_count >= NDRON_BUILDER_MAX_SYMS) {
        return NDRON_ERR_CAPACITY;
    }
    uint32_t       str_off = 0;
    ndron_status_t st      = builder_alloc_raw(b, len + 1U, false, &str_off);
    if (st != NDRON_OK) {
        return st;
    }
    if (len > 0U) {
        mem_copy(b->buf + str_off, str, len);
    }
    b->buf[str_off + len]  = '\0';
    uint32_t id            = b->sym_count++;
    b->sym_str_offsets[id] = str_off;
    b->sym_str_lens[id]    = len;
    *sym_id_out            = id;
    return NDRON_OK;
}

ndron_status_t ndron_alloc_slots(ndron_builder_t* b, uint32_t count, uint32_t* offset_out) {
    if (b == NULL || offset_out == NULL) {
        return NDRON_ERR_NULL;
    }
    if (count > (UINT32_MAX / (uint32_t)sizeof(ndron_val_t))) {
        return NDRON_ERR_CAPACITY;
    }
    return builder_alloc_raw(b, count * (uint32_t)sizeof(ndron_val_t), true, offset_out);
}

ndron_val_t* ndron_slot_at(ndron_builder_t* b, uint32_t offset) {
    if (b == NULL || offset + sizeof(ndron_val_t) > b->cursor || (offset & 7U) != 0U) {
        return NULL;
    }
    return (ndron_val_t*)(void*)(b->buf + offset);
}

ndron_status_t ndron_set_nil(ndron_builder_t* b, uint32_t slot_off) {
    ndron_val_t* v = ndron_slot_at(b, slot_off);
    if (v == NULL) {
        return NDRON_ERR_BOUNDS;
    }
    mem_zero(v, sizeof(*v));
    v->kind = (uint8_t)NDRON_NIL;
    return NDRON_OK;
}

ndron_status_t ndron_set_bool(ndron_builder_t* b, uint32_t slot_off, bool val) {
    ndron_val_t* v = ndron_slot_at(b, slot_off);
    if (v == NULL) {
        return NDRON_ERR_BOUNDS;
    }
    mem_zero(v, sizeof(*v));
    v->kind   = (uint8_t)NDRON_BOOL;
    v->as.u64 = val ? 1ULL : 0ULL;
    return NDRON_OK;
}

ndron_status_t ndron_set_int(ndron_builder_t* b, uint32_t slot_off, int64_t val) {
    ndron_val_t* v = ndron_slot_at(b, slot_off);
    if (v == NULL) {
        return NDRON_ERR_BOUNDS;
    }
    mem_zero(v, sizeof(*v));
    v->kind   = (uint8_t)NDRON_INT64;
    v->as.i64 = val;
    return NDRON_OK;
}

ndron_status_t ndron_set_float(ndron_builder_t* b, uint32_t slot_off, double val) {
    ndron_val_t* v = ndron_slot_at(b, slot_off);
    if (v == NULL) {
        return NDRON_ERR_BOUNDS;
    }
    mem_zero(v, sizeof(*v));
    v->kind   = (uint8_t)NDRON_FLOAT64;
    v->as.f64 = val;
    return NDRON_OK;
}

ndron_status_t ndron_set_cap(ndron_builder_t* b, uint32_t slot_off, uint32_t cap_index) {
    ndron_val_t* v = ndron_slot_at(b, slot_off);
    if (v == NULL) {
        return NDRON_ERR_BOUNDS;
    }
    mem_zero(v, sizeof(*v));
    v->kind       = (uint8_t)NDRON_CAP;
    v->sym_or_len = cap_index;
    if (cap_index + 1U > b->cap_count) {
        b->cap_count = cap_index + 1U;
    }
    return NDRON_OK;
}

ndron_status_t
ndron_set_sym_kind(ndron_builder_t* b, uint32_t slot_off, ndron_kind_t kind, const char* name, uint32_t len) {
    if (kind != NDRON_SYMBOL && kind != NDRON_KEYWORD && kind != NDRON_REF) {
        return NDRON_ERR_SYNTAX;
    }
    uint32_t       sym_id = 0;
    ndron_status_t st     = ndron_intern(b, name, len, &sym_id);
    if (st != NDRON_OK) {
        return st;
    }
    ndron_val_t* v = ndron_slot_at(b, slot_off);
    if (v == NULL) {
        return NDRON_ERR_BOUNDS;
    }
    mem_zero(v, sizeof(*v));
    v->kind       = (uint8_t)kind;
    v->sym_or_len = sym_id;
    return NDRON_OK;
}

ndron_status_t
ndron_set_bytes_kind(ndron_builder_t* b, uint32_t slot_off, ndron_kind_t kind, const void* data, uint32_t len) {
    if (kind != NDRON_STRING && kind != NDRON_BYTES) {
        return NDRON_ERR_SYNTAX;
    }
    uint32_t       payload_off = 0;
    uint32_t       alloc_len   = (kind == NDRON_STRING) ? (len + 1U) : len;
    ndron_status_t st          = builder_alloc_raw(b, alloc_len, true, &payload_off);
    if (st != NDRON_OK) {
        return st;
    }
    if (len > 0U && data != NULL) {
        mem_copy(b->buf + payload_off, data, len);
    }
    if (kind == NDRON_STRING) {
        b->buf[payload_off + len] = '\0';
    }
    ndron_val_t* v = ndron_slot_at(b, slot_off);
    if (v == NULL) {
        return NDRON_ERR_BOUNDS;
    }
    mem_zero(v, sizeof(*v));
    v->kind           = (uint8_t)kind;
    v->sym_or_len     = len;
    v->as.ref.rel_off = (int32_t)payload_off - (int32_t)slot_off;
    return NDRON_OK;
}

ndron_status_t ndron_set_list(ndron_builder_t* b, uint32_t slot_off, uint32_t count, uint32_t* first_child_off_out) {
    uint32_t child_off = 0;
    if (count > 0U) {
        ndron_status_t st = ndron_alloc_slots(b, count, &child_off);
        if (st != NDRON_OK) {
            return st;
        }
    }
    ndron_val_t* v = ndron_slot_at(b, slot_off);
    if (v == NULL) {
        return NDRON_ERR_BOUNDS;
    }
    mem_zero(v, sizeof(*v));
    v->kind           = (uint8_t)NDRON_LIST;
    v->sym_or_len     = count;
    v->as.ref.rel_off = (count > 0U) ? ((int32_t)child_off - (int32_t)slot_off) : 0;
    if (first_child_off_out != NULL) {
        *first_child_off_out = child_off;
    }
    return NDRON_OK;
}

ndron_status_t ndron_set_map(ndron_builder_t* b, uint32_t slot_off, uint32_t pair_count, uint32_t* first_kv_off_out) {
    uint32_t kv_off = 0;
    if (pair_count > 0U) {
        ndron_status_t st = ndron_alloc_slots(b, pair_count * 2U, &kv_off);
        if (st != NDRON_OK) {
            return st;
        }
    }
    ndron_val_t* v = ndron_slot_at(b, slot_off);
    if (v == NULL) {
        return NDRON_ERR_BOUNDS;
    }
    mem_zero(v, sizeof(*v));
    v->kind           = (uint8_t)NDRON_MAP;
    v->sym_or_len     = pair_count;
    v->as.ref.rel_off = (pair_count > 0U) ? ((int32_t)kv_off - (int32_t)slot_off) : 0;
    if (first_kv_off_out != NULL) {
        *first_kv_off_out = kv_off;
    }
    return NDRON_OK;
}

ndron_status_t
ndron_set_tagged(ndron_builder_t* b, uint32_t slot_off, const char* tag, uint32_t tag_len, uint32_t* inner_off_out) {
    uint32_t       sym_id = 0;
    ndron_status_t st     = ndron_intern(b, tag, tag_len, &sym_id);
    if (st != NDRON_OK) {
        return st;
    }
    uint32_t inner_off = 0;
    st                 = ndron_alloc_slots(b, 1U, &inner_off);
    if (st != NDRON_OK) {
        return st;
    }
    ndron_val_t* v = ndron_slot_at(b, slot_off);
    if (v == NULL) {
        return NDRON_ERR_BOUNDS;
    }
    mem_zero(v, sizeof(*v));
    v->kind           = (uint8_t)NDRON_TAGGED;
    v->sym_or_len     = sym_id;
    v->as.ref.rel_off = (int32_t)inner_off - (int32_t)slot_off;
    if (inner_off_out != NULL) {
        *inner_off_out = inner_off;
    }
    return NDRON_OK;
}

static bool check_val_pod_and_bounds(const uint8_t*  base,
                                     uint32_t        total_bytes,
                                     uint32_t        sym_count,
                                     uint32_t        slot_off,
                                     uint32_t        depth,
                                     bool*           is_pod_inout,
                                     ndron_status_t* err_out) {
    if (depth > NDRON_MAX_DEPTH) {
        *err_out = NDRON_ERR_DEPTH;
        return false;
    }
    if ((slot_off & 7U) != 0U || slot_off < sizeof(ndron_header_t) || slot_off > total_bytes - sizeof(ndron_val_t)) {
        *err_out = NDRON_ERR_BOUNDS;
        return false;
    }
    const ndron_val_t* v = (const ndron_val_t*)(const void*)(base + slot_off);
    switch ((ndron_kind_t)v->kind) {
    case NDRON_NIL:
    case NDRON_BOOL:
    case NDRON_INT64:
    case NDRON_FLOAT64:
        return true;

    case NDRON_CAP:
        *is_pod_inout = false;
        return true;

    case NDRON_SYMBOL:
    case NDRON_KEYWORD:
    case NDRON_REF:
        *is_pod_inout = false;
        if (v->sym_or_len >= sym_count) {
            *err_out = NDRON_ERR_BOUNDS;
            return false;
        }
        return true;

    case NDRON_STRING:
    case NDRON_BYTES: {
        *is_pod_inout   = false;
        int64_t  target = (int64_t)slot_off + (int64_t)v->as.ref.rel_off;
        uint64_t need   = (uint64_t)v->sym_or_len + ((v->kind == (uint8_t)NDRON_STRING) ? 1ULL : 0ULL);
        if (target < (int64_t)sizeof(ndron_header_t) || (uint64_t)target + need > total_bytes) {
            *err_out = NDRON_ERR_BOUNDS;
            return false;
        }
        if (v->kind == (uint8_t)NDRON_STRING && base[(uint32_t)target + v->sym_or_len] != '\0') {
            *err_out = NDRON_ERR_BOUNDS;
            return false;
        }
        return true;
    }

    case NDRON_TAGGED: {
        *is_pod_inout = false;
        if (v->sym_or_len >= sym_count) {
            *err_out = NDRON_ERR_BOUNDS;
            return false;
        }
        int64_t inner = (int64_t)slot_off + (int64_t)v->as.ref.rel_off;
        if (inner < (int64_t)sizeof(ndron_header_t) || (uint64_t)inner > total_bytes) {
            *err_out = NDRON_ERR_BOUNDS;
            return false;
        }
        return check_val_pod_and_bounds(
            base, total_bytes, sym_count, (uint32_t)inner, depth + 1U, is_pod_inout, err_out);
    }

    case NDRON_LIST:
    case NDRON_MAP: {
        *is_pod_inout       = false;
        uint32_t elem_count = (v->kind == (uint8_t)NDRON_MAP) ? (v->sym_or_len * 2U) : v->sym_or_len;
        if (elem_count == 0U) {
            return true;
        }
        int64_t  arr       = (int64_t)slot_off + (int64_t)v->as.ref.rel_off;
        uint64_t byte_span = (uint64_t)elem_count * sizeof(ndron_val_t);
        if (arr < (int64_t)sizeof(ndron_header_t) || ((uint64_t)arr & 7ULL) != 0ULL ||
            (uint64_t)arr + byte_span > total_bytes) {
            *err_out = NDRON_ERR_BOUNDS;
            return false;
        }
        for (uint32_t i = 0; i < elem_count; ++i) {
            uint32_t child_off = (uint32_t)arr + i * (uint32_t)sizeof(ndron_val_t);
            if (!check_val_pod_and_bounds(
                    base, total_bytes, sym_count, child_off, depth + 1U, is_pod_inout, err_out)) {
                return false;
            }
        }
        return true;
    }

    default:
        *err_out = NDRON_ERR_SYNTAX;
        return false;
    }
}

ndron_status_t ndron_builder_finish(ndron_builder_t* b,
                                    uint32_t         root_slot_off,
                                    const uint8_t    schema_hash[32],
                                    uint32_t*        total_bytes_out) {
    if (b == NULL) {
        return NDRON_ERR_NULL;
    }
    if (root_slot_off < sizeof(ndron_header_t) || root_slot_off + sizeof(ndron_val_t) > b->cursor ||
        (root_slot_off & 7U) != 0U) {
        return NDRON_ERR_BOUNDS;
    }

    uint32_t symtab_off = 0;
    if (b->sym_count > 0U) {
        ndron_status_t st =
            builder_alloc_raw(b, b->sym_count * (uint32_t)sizeof(ndron_sym_entry_t), true, &symtab_off);
        if (st != NDRON_OK) {
            return st;
        }
        for (uint32_t i = 0; i < b->sym_count; ++i) {
            uint32_t           entry_off = symtab_off + i * (uint32_t)sizeof(ndron_sym_entry_t);
            ndron_sym_entry_t* e         = (ndron_sym_entry_t*)(void*)(b->buf + entry_off);
            e->rel_off                   = (int32_t)b->sym_str_offsets[i] - (int32_t)entry_off;
            e->byte_len                  = b->sym_str_lens[i];
        }
    }

    uint32_t total = align8_u32(b->cursor);
    if (total > b->capacity) {
        return NDRON_ERR_CAPACITY;
    }
    mem_zero(b->buf + b->cursor, total - b->cursor);
    b->cursor = total;

    bool           is_pod    = (b->sym_count == 0U && b->cap_count == 0U);
    ndron_status_t check_err = NDRON_OK;
    if (!check_val_pod_and_bounds(b->buf, total, b->sym_count, root_slot_off, 0U, &is_pod, &check_err)) {
        return check_err;
    }

    ndron_header_t* hdr = (ndron_header_t*)(void*)b->buf;
    hdr->magic          = NDRON_MAGIC;
    hdr->version        = NDRON_VERSION;
    hdr->flags = (uint16_t)((is_pod ? NDRON_FLAG_POD_ONLY : 0U) | (b->cap_count > 0U ? NDRON_FLAG_HAS_CAPS : 0U));
    hdr->total_bytes   = total;
    hdr->root_offset   = root_slot_off;
    hdr->symtab_offset = symtab_off;
    hdr->sym_count     = b->sym_count;
    hdr->cap_count     = b->cap_count;
    hdr->reserved      = 0U;
    if (schema_hash != NULL) {
        mem_copy(hdr->schema_hash, schema_hash, 32U);
    } else {
        mem_zero(hdr->schema_hash, 32U);
    }

    if (total_bytes_out != NULL) {
        *total_bytes_out = total;
    }
    return NDRON_OK;
}

ndron_status_t ndron_validate(const void* arena, size_t arena_capacity) {
    if (arena == NULL) {
        return NDRON_ERR_NULL;
    }
    if (((uintptr_t)arena & 7U) != 0U) {
        return NDRON_ERR_ALIGNMENT;
    }
    if (arena_capacity < sizeof(ndron_header_t) + sizeof(ndron_val_t)) {
        return NDRON_ERR_BOUNDS;
    }
    const ndron_header_t* hdr = (const ndron_header_t*)arena;
    if (hdr->magic != NDRON_MAGIC) {
        return NDRON_ERR_BAD_MAGIC;
    }
    if (hdr->version != NDRON_VERSION) {
        return NDRON_ERR_BAD_VERSION;
    }
    if (hdr->total_bytes < sizeof(ndron_header_t) + sizeof(ndron_val_t) || hdr->total_bytes > arena_capacity ||
        (hdr->total_bytes & 7U) != 0U) {
        return NDRON_ERR_BOUNDS;
    }
    const uint8_t* base = (const uint8_t*)arena;
    if (hdr->sym_count > 0U) {
        uint64_t tab_span = (uint64_t)hdr->sym_count * sizeof(ndron_sym_entry_t);
        if ((hdr->symtab_offset & 7U) != 0U || hdr->symtab_offset < sizeof(ndron_header_t) ||
            (uint64_t)hdr->symtab_offset + tab_span > hdr->total_bytes) {
            return NDRON_ERR_BOUNDS;
        }
        for (uint32_t i = 0; i < hdr->sym_count; ++i) {
            uint32_t                 e_off = hdr->symtab_offset + i * (uint32_t)sizeof(ndron_sym_entry_t);
            const ndron_sym_entry_t* e     = (const ndron_sym_entry_t*)(const void*)(base + e_off);
            int64_t                  s_off = (int64_t)e_off + (int64_t)e->rel_off;
            if (s_off < (int64_t)sizeof(ndron_header_t) ||
                (uint64_t)s_off + (uint64_t)e->byte_len + 1ULL > hdr->total_bytes ||
                base[(uint32_t)s_off + e->byte_len] != '\0') {
                return NDRON_ERR_BOUNDS;
            }
        }
    }

    bool           is_pod = true;
    ndron_status_t err    = NDRON_OK;
    if (!check_val_pod_and_bounds(base, hdr->total_bytes, hdr->sym_count, hdr->root_offset, 0U, &is_pod, &err)) {
        return err;
    }
    if ((hdr->flags & NDRON_FLAG_POD_ONLY) != 0U && !is_pod) {
        return NDRON_ERR_SYNTAX;
    }
    return NDRON_OK;
}

const ndron_header_t* ndron_header(const void* arena) { return (const ndron_header_t*)arena; }

const ndron_val_t* ndron_root(const void* arena) {
    if (arena == NULL) {
        return NULL;
    }
    const ndron_header_t* hdr = (const ndron_header_t*)arena;
    return (const ndron_val_t*)(const void*)((const uint8_t*)arena + hdr->root_offset);
}

bool ndron_is_pod_arena(const void* arena) {
    if (arena == NULL) {
        return false;
    }
    const ndron_header_t* hdr = (const ndron_header_t*)arena;
    return (hdr->flags & NDRON_FLAG_POD_ONLY) != 0U;
}

const char* ndron_sym_lookup(const void* arena, uint32_t sym_id, uint32_t* len_out) {
    if (arena == NULL) {
        return NULL;
    }
    const ndron_header_t* hdr = (const ndron_header_t*)arena;
    if (sym_id >= hdr->sym_count) {
        return NULL;
    }
    const uint8_t*           base  = (const uint8_t*)arena;
    uint32_t                 e_off = hdr->symtab_offset + sym_id * (uint32_t)sizeof(ndron_sym_entry_t);
    const ndron_sym_entry_t* e     = (const ndron_sym_entry_t*)(const void*)(base + e_off);
    if (len_out != NULL) {
        *len_out = e->byte_len;
    }
    return (const char*)(base + ((int64_t)e_off + (int64_t)e->rel_off));
}

const uint8_t* ndron_bytes_ptr(const ndron_val_t* val, uint32_t* len_out) {
    if (val == NULL || (val->kind != (uint8_t)NDRON_STRING && val->kind != (uint8_t)NDRON_BYTES)) {
        return NULL;
    }
    if (len_out != NULL) {
        *len_out = val->sym_or_len;
    }
    return (const uint8_t*)val + val->as.ref.rel_off;
}

const ndron_val_t* ndron_tagged_inner(const ndron_val_t* val) {
    if (val == NULL || val->kind != (uint8_t)NDRON_TAGGED) {
        return NULL;
    }
    return (const ndron_val_t*)(const void*)((const uint8_t*)val + val->as.ref.rel_off);
}

const ndron_val_t* ndron_list_get(const ndron_val_t* list_val, uint32_t index) {
    if (list_val == NULL || list_val->kind != (uint8_t)NDRON_LIST || index >= list_val->sym_or_len) {
        return NULL;
    }
    const ndron_val_t* arr = (const ndron_val_t*)(const void*)((const uint8_t*)list_val + list_val->as.ref.rel_off);
    return &arr[index];
}

const ndron_val_t* ndron_map_key_at(const ndron_val_t* map_val, uint32_t pair_index) {
    if (map_val == NULL || map_val->kind != (uint8_t)NDRON_MAP || pair_index >= map_val->sym_or_len) {
        return NULL;
    }
    const ndron_val_t* arr = (const ndron_val_t*)(const void*)((const uint8_t*)map_val + map_val->as.ref.rel_off);
    return &arr[pair_index * 2U];
}

const ndron_val_t* ndron_map_val_at(const ndron_val_t* map_val, uint32_t pair_index) {
    if (map_val == NULL || map_val->kind != (uint8_t)NDRON_MAP || pair_index >= map_val->sym_or_len) {
        return NULL;
    }
    const ndron_val_t* arr = (const ndron_val_t*)(const void*)((const uint8_t*)map_val + map_val->as.ref.rel_off);
    return &arr[pair_index * 2U + 1U];
}

const ndron_val_t* ndron_map_get_kw(const void* arena, const ndron_val_t* map_val, const char* kw) {
    if (arena == NULL || map_val == NULL || kw == NULL || map_val->kind != (uint8_t)NDRON_MAP) {
        return NULL;
    }
    if (kw[0] == ':') {
        ++kw;
    }
    size_t target_len = cstr_len(kw);
    for (uint32_t i = 0; i < map_val->sym_or_len; ++i) {
        const ndron_val_t* k = ndron_map_key_at(map_val, i);
        if (k != NULL && k->kind == (uint8_t)NDRON_KEYWORD) {
            uint32_t    klen  = 0;
            const char* kname = ndron_sym_lookup(arena, k->sym_or_len, &klen);
            if (kname != NULL && klen == target_len && mem_eq(kname, kw, target_len)) {
                return ndron_map_val_at(map_val, i);
            }
        }
    }
    return NULL;
}
