#include <nomos/blake3.h>
#include <nomos/stored.h>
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

static uint8_t g_m3_slabs[24U * NDRON_ARENA_QUANTUM] __attribute__((aligned(NDRON_ARENA_QUANTUM)));

static nomos_oid_t put_dron_str(nomos_store_t* s, uint32_t pid, const char* dron_text) {
    nomos_cap_t cap = NOMOS_CAP_INVALID;
    void*       mem = NULL;
    CHECK(nomos_sys_arena_create(s->kernel, pid, &cap, &mem) == NOMOS_OK);
    CHECK(ndron_parse_text(dron_text, strlen(dron_text), mem, NDRON_ARENA_QUANTUM, NULL) == NDRON_OK);
    nomos_oid_t oid;
    CHECK(nomos_store_put(s, pid, &cap, &oid) == NOMOS_OK);
    (void)nomos_sys_cap_drop(s->kernel, pid, cap);
    return oid;
}

int main(void) {
    /* 1. Verify official BLAKE3-256 specification test vectors + multi-chunk streaming */
    uint8_t digest[32];
    char    hex[65];
    nomos_blake3_hash("", 0U, digest);
    nomos_blake3_hex(digest, hex);
    CHECK(strcmp(hex, "af1349b9f5f9a1a6a0404dea36dcc9499bcb25c9adc112b7cc9a93cae41f3262") == 0);

    const uint8_t zero_byte = 0x00U;
    nomos_blake3_hash(&zero_byte, 1U, digest);
    nomos_blake3_hex(digest, hex);
    CHECK(strcmp(hex, "2d3adedff11b61f14c886e35afa036736dcd87a74d27b5c1510225d0f592e213") == 0);

    nomos_blake3_hash("abc", 3U, digest);
    nomos_blake3_hex(digest, hex);
    CHECK(strcmp(hex, "6437b3ac38465133ffb63b75273a8db548c558465d79db03fd359c6cd5bd9d85") == 0);

    /* Multi-chunk Merkle tree streaming equivalence (2500 bytes > 2 x 1024B chunks) */
    uint8_t seq_in[2500];
    for (size_t i = 0U; i < sizeof(seq_in); ++i) {
        seq_in[i] = (uint8_t)(i % 251U);
    }
    uint8_t one_shot[32];
    uint8_t streamed[32];
    nomos_blake3_hash(seq_in, sizeof(seq_in), one_shot);
    nomos_blake3_hasher_t sh;
    nomos_blake3_init(&sh);
    for (size_t i = 0U; i < sizeof(seq_in); i += 17U) {
        size_t chunk = (sizeof(seq_in) - i) < 17U ? (sizeof(seq_in) - i) : 17U;
        nomos_blake3_update(&sh, seq_in + i, chunk);
    }
    nomos_blake3_finalize(&sh, streamed);
    CHECK(memcmp(one_shot, streamed, 32U) == 0);

    /* 2. Content-addressed deduplication, capability-scoped reachability & stratified Datalog */
    nomos_kernel_t k;
    uint32_t       init_pid = 0U;
    CHECK(nomos_kernel_init(&k, g_m3_slabs, 24U, &init_pid) == NOMOS_OK);

    uint32_t store_pid   = 0U;
    uint32_t alice_pid   = 0U;
    uint32_t mallory_pid = 0U;
    CHECK(nomos_sys_spawn(&k, init_pid, "stored", NOMOS_CAP_INVALID, NOMOS_XFER_MOVE, &store_pid, NULL, NULL) ==
          NOMOS_OK);
    CHECK(nomos_sys_spawn(&k, init_pid, "alice", NOMOS_CAP_INVALID, NOMOS_XFER_MOVE, &alice_pid, NULL, NULL) ==
          NOMOS_OK);
    CHECK(nomos_sys_spawn(&k, init_pid, "mallory", NOMOS_CAP_INVALID, NOMOS_XFER_MOVE, &mallory_pid, NULL, NULL) ==
          NOMOS_OK);

    nomos_store_t store;
    CHECK(nomos_store_init(&store, &k, store_pid) == NOMOS_OK);

    nomos_oid_t doc1 = put_dron_str(&store, alice_pid, "^Doc {:title \"Kernel Spec\" :status :draft :priority 10}");
    nomos_oid_t doc1_dup =
        put_dron_str(&store, alice_pid, "^Doc {:title \"Kernel Spec\" :status :draft :priority 10}");
    CHECK(nomos_oid_equal(&doc1, &doc1_dup));
    CHECK(store.obj_count == 1U); /* Deduplicated! */

    nomos_oid_t doc2 =
        put_dron_str(&store, alice_pid, "^Doc {:title \"Archived Notes\" :status :archived :priority 9}");
    nomos_oid_t secret = put_dron_str(&store, init_pid, "^Doc {:title \"Root Keys\" :status :draft :priority 99}");

    char h1[65];
    char h2[65];
    nomos_blake3_hex(doc1.bytes, h1);
    nomos_blake3_hex(doc2.bytes, h2);
    h1[16] = '\0';
    h2[16] = '\0';

    char ws_dron[256];
    snprintf(ws_dron, sizeof(ws_dron), "^Workspace {:docs (@blake3/%s @blake3/%s)}", h1, h2);
    nomos_oid_t ws_oid = put_dron_str(&store, alice_pid, ws_dron);

    nomos_root_cap_t alice_rw_root = 0ULL;
    CHECK(nomos_store_root_create(&store, alice_pid, "alice-ws", &ws_oid, &alice_rw_root) == NOMOS_OK);

    /* Alice can zero-copy read doc1 (reachable from alice-ws), CANNOT read `secret`! */
    const void* doc1_ptr = NULL;
    CHECK(nomos_store_get(&store, alice_pid, alice_rw_root, &doc1, NULL, &doc1_ptr) == NOMOS_OK);
    CHECK(doc1_ptr != NULL);
    CHECK(nomos_store_get(&store, alice_pid, alice_rw_root, &secret, NULL, &doc1_ptr) == NOMOS_ERR_CAP_RIGHTS);
    (void)mallory_pid;

    /* Stratified Datalog query: `^Doc` with `:priority > 5` AND `NOT :status == "archived"` */
    nomos_dl_query_t q;
    memset(&q, 0, sizeof(q));
    q.clause_count = 3U;
    q.clauses[0]   = (nomos_dl_clause_t){.op = NOMOS_DL_TAG_EQ, .negated = false, .str_val = "Doc"};
    q.clauses[1]   = (nomos_dl_clause_t){.op = NOMOS_DL_INT_GT, .negated = false, .key = ":priority", .int_val = 5};
    q.clauses[2] =
        (nomos_dl_clause_t){.op = NOMOS_DL_STR_EQ, .negated = true, .key = ":status", .str_val = "archived"};

    nomos_oid_t hits[8];
    uint32_t    hit_count = 0U;
    CHECK(nomos_store_query(&store, &alice_rw_root, 1U, &q, hits, NULL, 8U, &hit_count) == NOMOS_OK);
    /* Only `doc1` matches (`doc2` negated by `not :archived`; `secret` excluded by capability reachability!) */
    CHECK(hit_count == 1U && nomos_oid_equal(&hits[0], &doc1));

    /* Read-only derived Root cap cannot perform transactional CAS */
    nomos_root_cap_t alice_ro_root = 0ULL;
    CHECK(nomos_store_root_derive_ro(&store, alice_rw_root, &alice_ro_root) == NOMOS_OK);
    CHECK(nomos_store_root_cas(&store, alice_ro_root, &ws_oid, &doc1, NULL) == NOMOS_ERR_CAP_RIGHTS);

    /* 3. Declarative Nix-style `^Package` Sysroot Resolution & Spawn */
    nomos_oid_t dep_ui = put_dron_str(&store, init_pid, "^NirLib {:name \"nomos-ui\" :abi 2}");
    char        dep_hex[65];
    nomos_blake3_hex(dep_ui.bytes, dep_hex);
    dep_hex[16] = '\0';

    char pkg_dron[256];
    snprintf(
        pkg_dron, sizeof(pkg_dron), "^Package {:name \"bred\" :version \"0.2.0\" :deps {:ui @blake3/%s}}", dep_hex);
    nomos_oid_t pkg_oid = put_dron_str(&store, init_pid, pkg_dron);

    nomos_root_cap_t sys_pkgs_root = 0ULL;
    CHECK(nomos_store_root_create(&store, init_pid, "sys-pkgs", &pkg_oid, &sys_pkgs_root) == NOMOS_OK);

    uint32_t bred_pid      = 0U;
    uint32_t verified_deps = 0U;
    CHECK(nomos_store_spawn_package(&store, init_pid, sys_pkgs_root, &pkg_oid, &bred_pid, &verified_deps) == NOMOS_OK);
    CHECK(bred_pid > 1U && verified_deps == 1U);
    CHECK(strcmp(k.procs[bred_pid].name, "bred") == 0);

    printf("All M3 BLAKE3 content-addressed store, Datalog, and ^Package sysroot tests passed.\n");
    return 0;
}
