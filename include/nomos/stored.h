#ifndef NOMOS_STORED_H
#define NOMOS_STORED_H

#include <nomos/blake3.h>
#include <nomos/ipc.h>
#include <nomos/ndron.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Milestone M3 — `stored`: Content-Addressed BLAKE3 Sealed Arena Store,
 * Transactional Root CAS Capabilities, Stratified Datalog Index, & ^Package Sysroots.
 *
 * Replaces mandatory hierarchical filesystems with immutable zero-parse DRON v2
 * arenas indexed by tag and keyword attributes and gated strictly by Root reachability.
 */

#define NOMOS_STORE_MAX_OBJECTS 48U
#define NOMOS_STORE_MAX_ROOTS 16U
#define NOMOS_STORE_MAX_FACTS 384U
#define NOMOS_STORE_MAX_REFS_PER_OBJ 24U
#define NOMOS_DATALOG_MAX_CLAUSES 8U

typedef struct nomos_oid {
    uint8_t bytes[NOMOS_BLAKE3_OUT_LEN];
} nomos_oid_t;

typedef struct nomos_store_obj {
    bool        used;
    nomos_oid_t oid;
    char        hex_prefix[17]; /* First 16 hex chars for `@blake3/<prefix>` reference matching */
    uint32_t    arena_bytes;
    nomos_cap_t kernel_sealed_cap;
    const void* sealed_ro_ptr;
    uint32_t    ref_count;
    char        child_ref_prefixes[NOMOS_STORE_MAX_REFS_PER_OBJ][17];
} nomos_store_obj_t;

typedef struct nomos_store_root {
    bool        active;
    char        name[24];
    uint32_t    owner_pid;
    uint64_t    generation;
    nomos_oid_t head;
    bool        has_head;
} nomos_store_root_t;

typedef enum nomos_fact_kind {
    NOMOS_FACT_TAG      = 1, /* (tag ?obj "Doc") */
    NOMOS_FACT_ATTR_STR = 2, /* (attr ?obj :status "draft") */
    NOMOS_FACT_ATTR_INT = 3, /* (attr ?obj :priority 1) */
    NOMOS_FACT_ATTR_REF = 4, /* (attr ?obj :project "nomos") */
} nomos_fact_kind_t;

typedef struct nomos_fact {
    uint8_t  kind;
    uint32_t obj_idx;
    char     key[24];
    char     str_val[32];
    int64_t  int_val;
} nomos_fact_t;

typedef enum nomos_dl_op {
    NOMOS_DL_TAG_EQ = 1,
    NOMOS_DL_STR_EQ = 2,
    NOMOS_DL_REF_EQ = 3,
    NOMOS_DL_INT_EQ = 4,
    NOMOS_DL_INT_GT = 5,
    NOMOS_DL_INT_LT = 6,
} nomos_dl_op_t;

typedef struct nomos_dl_clause {
    nomos_dl_op_t op;
    bool          negated; /* Stratified negation-as-failure (`not`) */
    char          key[24];
    char          str_val[32];
    int64_t       int_val;
} nomos_dl_clause_t;

typedef struct nomos_dl_query {
    uint32_t          clause_count;
    nomos_dl_clause_t clauses[NOMOS_DATALOG_MAX_CLAUSES];
} nomos_dl_query_t;

/* Root capability handle (`slot | gen | rights`) issued by `stored` */
typedef uint64_t nomos_root_cap_t;

typedef struct nomos_store {
    nomos_kernel_t*    kernel;
    uint32_t           store_service_pid;
    uint32_t           obj_count;
    uint32_t           fact_count;
    nomos_store_obj_t  objs[NOMOS_STORE_MAX_OBJECTS];
    nomos_store_root_t roots[NOMOS_STORE_MAX_ROOTS];
    uint32_t           root_gens[NOMOS_STORE_MAX_ROOTS];
    nomos_fact_t       facts[NOMOS_STORE_MAX_FACTS];
} nomos_store_t;

/* Store initialization */
nomos_status_t nomos_store_init(nomos_store_t* s, nomos_kernel_t* k, uint32_t service_pid);

/* Seals a DRON v2 arena, content-addresses with BLAKE3-256, deduplicates, and indexes Datalog facts */
nomos_status_t
nomos_store_put(nomos_store_t* s, uint32_t caller_pid, nomos_cap_t* arena_cap_inout, nomos_oid_t* oid_out);

/* Capability-gated mutable transactional Root handles (CAS + read-only derivation) */
nomos_status_t nomos_store_root_create(nomos_store_t*     s,
                                       uint32_t           owner_pid,
                                       const char*        name,
                                       const nomos_oid_t* initial_oid,
                                       nomos_root_cap_t*  rw_root_cap_out);

nomos_status_t nomos_store_root_derive_ro(nomos_store_t* s, nomos_root_cap_t rw_cap, nomos_root_cap_t* ro_cap_out);

nomos_status_t nomos_store_root_cas(nomos_store_t*     s,
                                    nomos_root_cap_t   rw_cap,
                                    const nomos_oid_t* expected_old,
                                    const nomos_oid_t* desired_new,
                                    uint64_t*          new_gen_out);

nomos_status_t
nomos_store_root_head(const nomos_store_t* s, nomos_root_cap_t root_cap, nomos_oid_t* head_out, uint64_t* gen_out);

/* Zero-copy read-only lookup strictly enforcing transitive reachability from `auth_root_cap` */
nomos_status_t nomos_store_get(nomos_store_t*     s,
                               uint32_t           caller_pid,
                               nomos_root_cap_t   auth_root_cap,
                               const nomos_oid_t* target_oid,
                               nomos_cap_t*       ro_arena_cap_out,
                               const void**       ro_arena_ptr_out);

/* Stratified Datalog query strictly scoped to objects reachable from `auth_roots` */
nomos_status_t nomos_store_query(const nomos_store_t*    s,
                                 const nomos_root_cap_t* auth_roots,
                                 uint32_t                auth_root_count,
                                 const nomos_dl_query_t* query,
                                 nomos_oid_t*            results_out,
                                 const void**            arena_ptrs_out,
                                 uint32_t                max_results,
                                 uint32_t*               match_count_out);

/* Declarative `^Package` sysroot verification & isolated process spawn */
nomos_status_t nomos_store_spawn_package(nomos_store_t*     s,
                                         uint32_t           launcher_pid,
                                         nomos_root_cap_t   pkg_root_cap,
                                         const nomos_oid_t* pkg_oid,
                                         uint32_t*          spawned_pid_out,
                                         uint32_t*          verified_dep_count_out);

/* Transactionally links `child_oid` into a `^Catalog` DAG rooted at `rw_root_cap` via CAS */
nomos_status_t nomos_store_attach_to_root(nomos_store_t*     s,
                                          uint32_t           caller_pid,
                                          nomos_root_cap_t   rw_root_cap,
                                          const nomos_oid_t* child_oid);

/* Milestone M11 — Crash-safe `BLAKE3-256` persistent block-device checkpoint & recovery */
#define NOMOS_DISK_CKPT_MAGIC 0x504B434EU /* "NCKP" */
#define NOMOS_DISK_OBJ_MAGIC 0x4A424F4EU  /* "NOBJ" */

typedef bool (*nomos_blk_read_fn_t)(void* ctx, uint64_t sector, void* dst_512b);
typedef bool (*nomos_blk_write_fn_t)(void* ctx, uint64_t sector, const void* src_512b);

typedef struct nomos_blk_io {
    void*                ctx;
    uint64_t             total_sectors;
    nomos_blk_read_fn_t  read_sector;
    nomos_blk_write_fn_t write_sector;
} nomos_blk_io_t;

nomos_status_t
nomos_store_save_block_device(const nomos_store_t* s, const nomos_blk_io_t* bio, uint32_t* sectors_written_out);

nomos_status_t nomos_store_load_block_device(nomos_store_t*        s,
                                             const nomos_blk_io_t* bio,
                                             const char*           primary_root_name,
                                             nomos_root_cap_t*     primary_rw_cap_out,
                                             uint32_t*             objs_loaded_out);

bool nomos_oid_equal(const nomos_oid_t* a, const nomos_oid_t* b);

#ifdef __cplusplus
}
#endif

#endif /* NOMOS_STORED_H */
