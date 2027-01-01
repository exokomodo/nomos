#ifndef NOMOS_NDRON_H
#define NOMOS_NDRON_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * DRON v2 ("Arena-DRON") — 16 KB Canonical Zero-Parse Structured Memory Codec.
 *
 * Preserves semantic and S-expression text equivalence with Summa DRON v1 while
 * using 64-bit aligned fixed-stride value slots (16 bytes) and signed 32-bit
 * slot-relative offsets so arenas can be mapped at arbitrary virtual addresses
 * across isolated processes without parsing or pointer fixups.
 */

#define NDRON_MAGIC 0x4E52444EU /* "NDRN" in little-endian */
#define NDRON_VERSION 2U
#define NDRON_ARENA_QUANTUM 16384U /* 16 KB minimum zero-copy MMU page quantum */
#define NDRON_MAX_DEPTH 64U

/* Header flags */
#define NDRON_FLAG_SEALED (1U << 0)
#define NDRON_FLAG_POD_ONLY (1U << 1)
#define NDRON_FLAG_HAS_CAPS (1U << 2)

typedef enum ndron_kind {
    NDRON_NIL     = 0,
    NDRON_BOOL    = 1,
    NDRON_INT64   = 2,
    NDRON_FLOAT64 = 3,
    NDRON_STRING  = 4,
    NDRON_BYTES   = 5,
    NDRON_SYMBOL  = 6,
    NDRON_KEYWORD = 7,
    NDRON_REF     = 8,
    NDRON_CAP     = 9,
    NDRON_LIST    = 10,
    NDRON_MAP     = 11,
    NDRON_TAGGED  = 12,
} ndron_kind_t;

typedef enum ndron_status {
    NDRON_OK              = 0,
    NDRON_ERR_NULL        = -1,
    NDRON_ERR_ALIGNMENT   = -2,
    NDRON_ERR_CAPACITY    = -3,
    NDRON_ERR_BAD_MAGIC   = -4,
    NDRON_ERR_BAD_VERSION = -5,
    NDRON_ERR_BOUNDS      = -6,
    NDRON_ERR_DEPTH       = -7,
    NDRON_ERR_SYNTAX      = -8,
    NDRON_ERR_NOT_FOUND   = -9,
} ndron_status_t;

typedef struct ndron_header {
    uint32_t magic;
    uint16_t version;
    uint16_t flags;
    uint32_t total_bytes;
    uint32_t root_offset;
    uint32_t symtab_offset;
    uint32_t sym_count;
    uint32_t cap_count;
    uint32_t reserved;
    uint8_t  schema_hash[32];
} ndron_header_t;

_Static_assert(sizeof(ndron_header_t) == 64, "ndron_header_t must be 64 bytes");

typedef struct ndron_sym_entry {
    int32_t  rel_off; /* Offset relative to this entry's own address */
    uint32_t byte_len;
} ndron_sym_entry_t;

_Static_assert(sizeof(ndron_sym_entry_t) == 8, "ndron_sym_entry_t must be 8 bytes");

typedef struct ndron_val {
    uint8_t  kind;
    uint8_t  flags;
    uint16_t reserved;
    uint32_t sym_or_len; /* sym_id for SYMBOL/KEYWORD/REF/TAGGED; cap slot for CAP; len for slices */
    union {
        int64_t  i64;
        double   f64;
        uint64_t u64;
        struct {
            int32_t  rel_off; /* Signed offset relative to this ndron_val_t's own address */
            uint32_t aux;
        } ref;
    } as;
} ndron_val_t;

_Static_assert(sizeof(ndron_val_t) == 16, "ndron_val_t must be 16 bytes");

/* Zero-allocation in-place arena builder */
#define NDRON_BUILDER_MAX_SYMS 256U

typedef struct ndron_builder {
    uint8_t* buf;
    uint32_t capacity;
    uint32_t cursor;
    uint32_t cap_count;
    uint32_t sym_count;
    uint32_t sym_str_offsets[NDRON_BUILDER_MAX_SYMS];
    uint32_t sym_str_lens[NDRON_BUILDER_MAX_SYMS];
} ndron_builder_t;

/* Builder lifecycle */
ndron_status_t ndron_builder_init(ndron_builder_t* b, void* buf, uint32_t capacity);
ndron_status_t ndron_intern(ndron_builder_t* b, const char* str, uint32_t len, uint32_t* sym_id_out);
ndron_status_t ndron_alloc_slots(ndron_builder_t* b, uint32_t count, uint32_t* offset_out);
ndron_val_t*   ndron_slot_at(ndron_builder_t* b, uint32_t offset);

/* Value constructors writing into an allocated slot offset */
ndron_status_t ndron_set_nil(ndron_builder_t* b, uint32_t slot_off);
ndron_status_t ndron_set_bool(ndron_builder_t* b, uint32_t slot_off, bool v);
ndron_status_t ndron_set_int(ndron_builder_t* b, uint32_t slot_off, int64_t v);
ndron_status_t ndron_set_float(ndron_builder_t* b, uint32_t slot_off, double v);
ndron_status_t ndron_set_cap(ndron_builder_t* b, uint32_t slot_off, uint32_t cap_index);
ndron_status_t
ndron_set_sym_kind(ndron_builder_t* b, uint32_t slot_off, ndron_kind_t kind, const char* name, uint32_t len);
ndron_status_t
ndron_set_bytes_kind(ndron_builder_t* b, uint32_t slot_off, ndron_kind_t kind, const void* data, uint32_t len);
ndron_status_t ndron_set_list(ndron_builder_t* b, uint32_t slot_off, uint32_t count, uint32_t* first_child_off_out);
ndron_status_t ndron_set_map(ndron_builder_t* b, uint32_t slot_off, uint32_t pair_count, uint32_t* first_kv_off_out);
ndron_status_t
ndron_set_tagged(ndron_builder_t* b, uint32_t slot_off, const char* tag, uint32_t tag_len, uint32_t* inner_off_out);

/* Finalizes header, writes O(1) symbol directory, and computes POD-only eligibility */
ndron_status_t ndron_builder_finish(ndron_builder_t* b,
                                    uint32_t         root_slot_off,
                                    const uint8_t    schema_hash[32],
                                    uint32_t*        total_bytes_out);

/* Zero-parse validation & O(1) random-access readers */
ndron_status_t        ndron_validate(const void* arena, size_t arena_capacity);
const ndron_header_t* ndron_header(const void* arena);
const ndron_val_t*    ndron_root(const void* arena);
bool                  ndron_is_pod_arena(const void* arena);

const char*        ndron_sym_lookup(const void* arena, uint32_t sym_id, uint32_t* len_out);
const uint8_t*     ndron_bytes_ptr(const ndron_val_t* val, uint32_t* len_out);
const ndron_val_t* ndron_tagged_inner(const ndron_val_t* val);
const ndron_val_t* ndron_list_get(const ndron_val_t* list_val, uint32_t index);
const ndron_val_t* ndron_map_key_at(const ndron_val_t* map_val, uint32_t pair_index);
const ndron_val_t* ndron_map_val_at(const ndron_val_t* map_val, uint32_t pair_index);
const ndron_val_t* ndron_map_get_kw(const void* arena, const ndron_val_t* map_val, const char* kw);

/* Bidirectional S-expression DRON text parser & formatter (zero malloc) */
ndron_status_t ndron_parse_text(
    const char* text, size_t text_len, void* arena_buf, uint32_t arena_capacity, uint32_t* total_bytes_out);

ndron_status_t ndron_format_text(const void* arena, char* out_buf, size_t out_capacity, size_t* written_out);

#ifdef __cplusplus
}
#endif

#endif /* NOMOS_NDRON_H */
