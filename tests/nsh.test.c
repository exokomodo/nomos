#include <nomos/nsh.h>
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

static uint8_t g_m4_slabs[32U * NDRON_ARENA_QUANTUM] __attribute__((aligned(NDRON_ARENA_QUANTUM)));

int main(void) {
    nomos_kernel_t k;
    uint32_t       init_pid = 0U;
    CHECK(nomos_kernel_init(&k, g_m4_slabs, 32U, &init_pid) == NOMOS_OK);

    uint32_t store_pid = 0U;
    uint32_t comp_pid  = 0U;
    uint32_t nsh_pid   = 0U;
    CHECK(nomos_sys_spawn(&k, init_pid, "stored", NOMOS_CAP_INVALID, NOMOS_XFER_MOVE, &store_pid, NULL, NULL) ==
          NOMOS_OK);
    CHECK(nomos_sys_spawn(&k, init_pid, "compositor", NOMOS_CAP_INVALID, NOMOS_XFER_MOVE, &comp_pid, NULL, NULL) ==
          NOMOS_OK);
    CHECK(nomos_sys_spawn(&k, init_pid, "nsh", NOMOS_CAP_INVALID, NOMOS_XFER_MOVE, &nsh_pid, NULL, NULL) == NOMOS_OK);

    nomos_store_t store;
    CHECK(nomos_store_init(&store, &k, store_pid) == NOMOS_OK);

    nomos_cap_t doc_cap = NOMOS_CAP_INVALID;
    void*       doc_mem = NULL;
    CHECK(nomos_sys_arena_create(&k, nsh_pid, &doc_cap, &doc_mem) == NOMOS_OK);
    const char* doc_txt = "^Note {:title \"Nomos Shell\" :views 7}";
    CHECK(ndron_parse_text(doc_txt, strlen(doc_txt), doc_mem, NDRON_ARENA_QUANTUM, NULL) == NDRON_OK);
    nomos_oid_t doc_oid;
    CHECK(nomos_store_put(&store, nsh_pid, &doc_cap, &doc_oid) == NOMOS_OK);

    nomos_root_cap_t nsh_root = 0ULL;
    CHECK(nomos_store_root_create(&store, nsh_pid, "nsh-ws", &doc_oid, &nsh_root) == NOMOS_OK);

    nomos_nsh_t sh;
    nomos_nsh_init(&sh, &k, &store, nsh_pid, nsh_root);

    /* 1. Optional outer parens + nested parens equivalence */
    nsh_ref_t r1 = 0U;
    nsh_ref_t r2 = 0U;
    CHECK(nomos_nsh_eval_line(&sh, "add 10 (mul 3 4)", &r1) == NSH_OK);
    CHECK(nomos_nsh_eval_line(&sh, "(add 10 (mul 3 4))", &r2) == NSH_OK);
    CHECK(nomos_nsh_as_int(&sh, r1) == 22 && nomos_nsh_as_int(&sh, r2) == 22);

    /* 2. Single Lisp-1 namespace: bare variable returns value; bare 0-arg callable invokes! */
    nsh_ref_t rv = 0U;
    CHECK(nomos_nsh_eval_line(&sh, "def answer 42", &rv) == NSH_OK);
    CHECK(nomos_nsh_eval_line(&sh, "answer", &rv) == NSH_OK);
    CHECK(nomos_nsh_kind(&sh, rv) == NSH_VAL_INT && nomos_nsh_as_int(&sh, rv) == 42);

    /* Bare `ps` auto-invokes `(ps)` because `ps` is a 0-arg callable! */
    CHECK(nomos_nsh_eval_line(&sh, "ps", &rv) == NSH_OK);
    CHECK(nomos_nsh_kind(&sh, rv) == NSH_VAL_CONS);

    /* `(values ps)` inspects the procedure object itself without calling it; `'ps` quotes symbol */
    CHECK(nomos_nsh_eval_line(&sh, "(values ps)", &rv) == NSH_OK);
    CHECK(nomos_nsh_kind(&sh, rv) == NSH_VAL_BUILTIN);
    CHECK(nomos_nsh_eval_line(&sh, "(quote ps)", &rv) == NSH_OK);
    CHECK(nomos_nsh_kind(&sh, rv) == NSH_VAL_SYM);

    /* 3. Higher-order functions & typed `|` DRON pipelines */
    CHECK(nomos_nsh_eval_line(&sh, "def double (fn (x) (mul x 2))", &rv) == NSH_OK);
    CHECK(nomos_nsh_eval_line(&sh, "list 3 5 7 | map double", &rv) == NSH_OK);
    char out[256];
    CHECK(nomos_nsh_format(&sh, rv, out, sizeof(out), NULL) == NSH_OK);
    CHECK(strcmp(out, "(6 10 14)") == 0);

    /* Live OS process pipeline: init(1), stored(2), compositor(3), nsh(4) -> 3 procs with pid > 1 */
    CHECK(nomos_nsh_eval_line(&sh, "ps | filter (fn (p) (> (:pid p) 1)) | map (fn (p) (:name p))", &rv) == NSH_OK);
    CHECK(nomos_nsh_format(&sh, rv, out, sizeof(out), NULL) == NSH_OK);
    CHECK(strcmp(out, "(\"stored\" \"compositor\" \"nsh\")") == 0);

    /* Spawn new isolated process from shell and verify `ps | count` increments to 5 */
    CHECK(nomos_nsh_eval_line(&sh, "spawn 'bred-worker", &rv) == NSH_OK);
    CHECK(nomos_nsh_eval_line(&sh, "ps | count", &rv) == NSH_OK);
    CHECK(nomos_nsh_as_int(&sh, rv) == 5);

    /* 4. Live Datalog query piped into map projection */
    CHECK(nomos_nsh_eval_line(&sh, "query-tag 'Note | first | :title", &rv) == NSH_OK);
    CHECK(nomos_nsh_format(&sh, rv, out, sizeof(out), NULL) == NSH_OK);
    CHECK(strcmp(out, "\"Nomos Shell\"") == 0);

    /* 5. M9: Compile C23 & R7RS Scheme into `.nir` `^Package`s in `stored` and execute + pipe! */
    CHECK(nomos_nsh_eval_line(&sh,
                              "compile-c 'fib-c23 \"long fib(long n) { long a = 0; long b = 1; "
                              "for (long i = 0; i < n; i++) { long t = a + b; a = b; b = t; } return a; }\"",
                              &rv) == NSH_OK);
    CHECK(nomos_nsh_eval_line(&sh, "run-el0 'fib-c23 12 | add 6", &rv) == NSH_OK);
    CHECK(nomos_nsh_as_int(&sh, rv) == 150);

    /* Manual-memory C23 package indexing its 16 KB process scratch Arena (`long* mem`) */
    CHECK(nomos_nsh_eval_line(&sh,
                              "compile-c 'sum-sq \"long sum_sq(long* mem, long n) { "
                              "for (long i = 0; i < n; i++) { mem[i] = (i + 1) * (i + 1); } "
                              "long s = 0; for (long i = 0; i < n; i++) { s += mem[i]; } return s; }\"",
                              &rv) == NSH_OK);
    CHECK(nomos_nsh_eval_line(&sh, "run-el0 'sum-sq 10", &rv) == NSH_OK);
    CHECK(nomos_nsh_as_int(&sh, rv) == 385);

    /* R7RS Scheme named-let zero-GC tail loop compiled to `.nir` and piped! */
    CHECK(nomos_nsh_eval_line(&sh,
                              "compile-scm 'tri-scm \"(define (tri n) (let loop ((i 1) (acc 0)) "
                              "(if (> i n) acc (loop (+ i 1) (+ acc i)))))\"",
                              &rv) == NSH_OK);
    CHECK(nomos_nsh_eval_line(&sh, "100 | run-el0 'tri-scm", &rv) == NSH_OK);
    CHECK(nomos_nsh_as_int(&sh, rv) == 5050);

    /* Verify compiled `^Package`s are Datalog-indexed in `stored` under `active_root_cap` */
    CHECK(nomos_nsh_eval_line(&sh, "query-tag 'Package | count", &rv) == NSH_OK);
    CHECK(nomos_nsh_as_int(&sh, rv) == 3);

    /* 6. M12: Compiled `^Package`s are ALSO auto-bound directly as Lisp-1 commands in `nsh`! */
    CHECK(nomos_nsh_eval_line(&sh, "fib-c23 12 | add 6", &rv) == NSH_OK);
    CHECK(nomos_nsh_as_int(&sh, rv) == 150);
    CHECK(nomos_nsh_eval_line(&sh, "sum-sq 10", &rv) == NSH_OK);
    CHECK(nomos_nsh_as_int(&sh, rv) == 385);
    CHECK(nomos_nsh_eval_line(&sh, "100 | tri-scm", &rv) == NSH_OK);
    CHECK(nomos_nsh_as_int(&sh, rv) == 5050);

    /* Re-initializing a fresh `nsh` instance over `stored` auto-syncs all persisted packages! */
    nomos_nsh_t sh_reboot;
    nomos_nsh_init(&sh_reboot, &k, &store, nsh_pid, nsh_root);
    CHECK(nomos_nsh_eval_line(&sh_reboot, "fib-c23 13", &rv) == NSH_OK);
    CHECK(nomos_nsh_as_int(&sh_reboot, rv) == 233);

    printf("All M4/M9/M12 nsh Lisp-1 shell, C23/Scheme -> NIR compiler, and pipeline tests passed.\n");
    return 0;
}
