#include <nomos/aot_arm64.h>
#include <nomos/aot_x86_64.h>
#include <nomos/lang_nir.h>
#include <nomos/virtio_nir.h>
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

typedef int64_t (*fn1_i64_t)(int64_t);
typedef int64_t (*fn2_ptr_i64_t)(int64_t*, int64_t);
typedef int64_t (*fn1_dron_t)(const void*);
typedef int64_t (*fn1_mmio_t)(uintptr_t);
typedef int64_t (*fn2_cap_i64_t)(nomos_cap_t, int64_t);
typedef int64_t (*fn1_cap_t)(nomos_cap_t);

static uint8_t g_m13_slabs[16U * NDRON_ARENA_QUANTUM] __attribute__((aligned(NDRON_ARENA_QUANTUM)));

typedef struct host_sys_ctx {
    nomos_kernel_t* kernel;
    uint32_t        active_pid;
} host_sys_ctx_t;

static uint64_t host_nir_syscall_bridge(void* ctx, uint64_t sysno, uint64_t a0, uint64_t a1, uint64_t a2) {
    host_sys_ctx_t* h   = (host_sys_ctx_t*)ctx;
    uint32_t        pid = h->active_pid;
    switch (sysno) {
    case NOMOS_SYS_ARENA_CREATE: {
        nomos_cap_t cap = NOMOS_CAP_INVALID;
        void*       pa  = NULL;
        return (nomos_sys_arena_create(h->kernel, pid, &cap, &pa) == NOMOS_OK) ? cap : NOMOS_CAP_INVALID;
    }
    case NOMOS_SYS_ARENA_MAP: {
        void* pa = NULL;
        return (nomos_sys_arena_map(h->kernel, pid, (nomos_cap_t)a0, a1 != 0ULL, &pa) == NOMOS_OK)
                   ? (uint64_t)(uintptr_t)pa
                   : 0ULL;
    }
    case NOMOS_SYS_ARENA_SEAL: {
        nomos_cap_t cap = (nomos_cap_t)a0;
        return (nomos_sys_arena_seal(h->kernel, pid, &cap) == NOMOS_OK) ? cap : NOMOS_CAP_INVALID;
    }
    case NOMOS_SYS_CHAN_SEND:
        return (uint64_t)(int64_t)nomos_sys_chan_send(
            h->kernel, pid, (nomos_cap_t)a0, (nomos_cap_t)a1, (nomos_xfer_mode_t)a2, NULL, 0U);
    case NOMOS_SYS_CHAN_RECV: {
        nomos_ipc_msg_t msg;
        return (nomos_sys_chan_recv(h->kernel, pid, (nomos_cap_t)a0, &msg) == NOMOS_OK) ? msg.arena_cap
                                                                                        : NOMOS_CAP_INVALID;
    }
    default:
        return UINT64_MAX;
    }
}

int main(void) {
    /* 1. Compile C23 iterative Fibonacci (`while` + locals + mutated param) -> .nir -> AOT arm64 & x86_64! */
    static const char C23_FIB[] = "/* Iterative C23 Fibonacci compiled directly to verified NIR */\n"
                                  "long fib_c23(long n) {\n"
                                  "    if (n <= 0) return 0;\n"
                                  "    long a = 0;\n"
                                  "    long b = 1;\n"
                                  "    while (n > 0) {\n"
                                  "        long next = a + b;\n"
                                  "        a = b;\n"
                                  "        b = next;\n"
                                  "        n -= 1;\n"
                                  "    }\n"
                                  "    return a;\n"
                                  "}\n";

    nir_module_t      fib_mod;
    char              fn_name[32] = {0};
    nomos_lang_diag_t diag;
    CHECK(nomos_c2nir_compile(C23_FIB, strlen(C23_FIB), &fib_mod, fn_name, sizeof(fn_name), &diag) == NOMOS_LANG_OK);
    CHECK(strcmp(fn_name, "fib_c23") == 0);

    uint8_t a64_buf[4096];
    uint8_t x64_buf[4096];
    size_t  a64_len = 0U;
    size_t  x64_len = 0U;
    CHECK(nomos_aot_compile_arm64(&fib_mod, a64_buf, sizeof(a64_buf), &a64_len) == NOMOS_AOT_OK && a64_len > 0U);
    CHECK(nomos_aot_compile_x86_64(&fib_mod, x64_buf, sizeof(x64_buf), &x64_len) == NOMOS_AOT_OK && x64_len > 0U);

    /* Round-trip through 16 KB `^Package` DRON v2 Arena bundle */
    uint8_t pkg_arena[NDRON_ARENA_QUANTUM] __attribute__((aligned(64)));
    CHECK(nomos_package_build_nir(pkg_arena, "fib-c23", "c23", &fib_mod, NULL) == NOMOS_OK);

    nir_module_t extracted_fib;
    char         pkg_name[32] = {0};
    CHECK(nomos_package_extract_nir(pkg_arena, sizeof(pkg_arena), &extracted_fib, pkg_name, sizeof(pkg_name)) ==
          NOMOS_OK);
    CHECK(strcmp(pkg_name, "fib-c23") == 0);

    nomos_code_arena_t fib_code;
    CHECK(nomos_aot_mint_wx_host(&extracted_fib, &fib_code) == NOMOS_AOT_OK);
    fn1_i64_t fib_fn = NULL;
    memcpy(&fib_fn, &fib_code.rx_base, sizeof(fib_fn));
    CHECK(fib_fn(0) == 0);
    CHECK(fib_fn(1) == 1);
    CHECK(fib_fn(12) == 144);
    CHECK(fib_fn(20) == 6765);
    nomos_aot_free_code_arena(&fib_code);

    /* 2. Compile C23 manual pointer array mutation (`for` loop + `arr[i]` load/store) -> native speed, zero GC! */
    static const char C23_VEC[] = "long scale_and_sum(long* arr, long len) {\n"
                                  "    long sum = 0;\n"
                                  "    for (long i = 0; i < len; i++) {\n"
                                  "        arr[i] = arr[i] * 3 + 1;\n"
                                  "        sum += arr[i];\n"
                                  "    }\n"
                                  "    return sum;\n"
                                  "}\n";
    nir_module_t      vec_mod;
    CHECK(nomos_c2nir_compile(C23_VEC, strlen(C23_VEC), &vec_mod, NULL, 0U, &diag) == NOMOS_LANG_OK);
    nomos_code_arena_t vec_code;
    CHECK(nomos_aot_mint_wx_host(&vec_mod, &vec_code) == NOMOS_AOT_OK);
    fn2_ptr_i64_t vec_fn = NULL;
    memcpy(&vec_fn, &vec_code.rx_base, sizeof(vec_fn));
    int64_t nums[4] = {2, 4, 6, 8};
    CHECK(vec_fn(nums, 4) == (7 + 13 + 19 + 25));
    CHECK(nums[0] == 7 && nums[3] == 25);
    nomos_aot_free_code_arena(&vec_code);

    /* 3. Compile C23 capability-forgery attempt -> statically rejected! */
    static const char C23_FORGE[] = "long bad(long raw) { cap_t c = (cap_t)raw; return cap_rights(c); }";
    nir_module_t      bad_mod;
    CHECK(nomos_c2nir_compile(C23_FORGE, strlen(C23_FORGE), &bad_mod, NULL, 0U, &diag) == NOMOS_LANG_ERR_VERIFY);

    /* 4. Compile R7RS Scheme named-`let` tail-recursive loop + `dron-rel-ptr` zero-parse traversal! */
    static const char SCM_TRI[] = "; Named-let tail loop compiled to zero-GC register loop\n"
                                  "(define (tri-sum n)\n"
                                  "  (let loop ((i 1) (acc 0))\n"
                                  "    (if (<= i n)\n"
                                  "        (loop (+ i 1) (+ acc i))\n"
                                  "        acc)))\n";
    nir_module_t      scm_mod;
    CHECK(nomos_scm2nir_compile(SCM_TRI, strlen(SCM_TRI), &scm_mod, fn_name, sizeof(fn_name), &diag) == NOMOS_LANG_OK);
    CHECK(strcmp(fn_name, "tri-sum") == 0);

    nomos_code_arena_t scm_code;
    CHECK(nomos_aot_mint_wx_host(&scm_mod, &scm_code) == NOMOS_AOT_OK);
    fn1_i64_t tri_fn = NULL;
    memcpy(&tri_fn, &scm_code.rx_base, sizeof(tri_fn));
    CHECK(tri_fn(10) == 55);
    CHECK(tri_fn(100) == 5050);
    nomos_aot_free_code_arena(&scm_code);

    /* 5. Compile R7RS Scheme zero-parse DRON v2 `dron-rel-ptr` reader & driver MMIO probe! */
    uint8_t dron_buf[1024] __attribute__((aligned(64)));
    CHECK(ndron_parse_text("^Sensor {:reading 9876}", 23U, dron_buf, sizeof(dron_buf), NULL) == NDRON_OK);

    static const char SCM_DRON[] = "(define (read-sensor (arena :ptr))\n"
                                   "  (let* ((root (ptr+ arena 64))\n"
                                   "         (inner-map (dron-rel-ptr root))\n"
                                   "         (kv0 (dron-rel-ptr inner-map)))\n"
                                   "    (load-i64 kv0 24)))\n";
    nir_module_t      dron_mod;
    CHECK(nomos_scm2nir_compile(SCM_DRON, strlen(SCM_DRON), &dron_mod, NULL, 0U, &diag) == NOMOS_LANG_OK);
    nomos_code_arena_t dron_code;
    CHECK(nomos_aot_mint_wx_host(&dron_mod, &dron_code) == NOMOS_AOT_OK);
    fn1_dron_t dron_fn = NULL;
    memcpy(&dron_fn, &dron_code.rx_base, sizeof(dron_fn));
    CHECK(dron_fn(dron_buf) == 9876);
    nomos_aot_free_code_arena(&dron_code);

    /* Scheme `(define-driver ...)` compiles a portable `.nir` VirtIO-MMIO probe! */
    static const char SCM_DRV[] = "(define-driver (vio-magic-ok (mmio :cap))\n"
                                  "  (if (= (mmio-load32 mmio 0) #x74726976) 1 0))\n";
    nir_module_t      drv_mod;
    CHECK(nomos_scm2nir_compile(SCM_DRV, strlen(SCM_DRV), &drv_mod, NULL, 0U, &diag) == NOMOS_LANG_OK);
    nomos_code_arena_t drv_code;
    CHECK(nomos_aot_mint_wx_host(&drv_mod, &drv_code) == NOMOS_AOT_OK);
    fn1_mmio_t drv_fn = NULL;
    memcpy(&drv_fn, &drv_code.rx_base, sizeof(drv_fn));
    uint32_t fake_mmio[4] = {VIRTIO_MAGIC_LE, 0, 0, 0};
    CHECK(drv_fn((uintptr_t)fake_mmio) == 1);
    fake_mmio[0] = 0U;
    CHECK(drv_fn((uintptr_t)fake_mmio) == 0);
    nomos_aot_free_code_arena(&drv_code);

    /* 6. M13: C23 Producer -> Scheme Consumer Zero-Copy Arena `move` via Verified `nir.sys.*` Syscalls! */
    static const char C23_IPC_TX[] = "long ipc_tx(cap_t tx_ep, long seed) {\n"
                                     "    cap_t a = sys_arena_create();\n"
                                     "    long* p = sys_arena_map(a, 1);\n"
                                     "    p[0] = seed * 100;\n"
                                     "    p[1] = seed + 9;\n"
                                     "    return sys_chan_send(tx_ep, a, 1);\n"
                                     "}\n";
    static const char SCM_IPC_RX[] = "(define (ipc-rx (rx-ep :cap))\n"
                                     "  (let* ((a (sys-chan-recv rx-ep))\n"
                                     "         (p (sys-arena-map a 0)))\n"
                                     "    (+ (load-i64 p 0) (load-i64 p 8))))\n";

    /* Forging an integer into `sys_chan_send` is statically rejected! */
    static const char C23_BAD_SEND[] = "long bad_tx(cap_t ep) { return sys_chan_send(ep, 99, 1); }";
    CHECK(nomos_c2nir_compile(C23_BAD_SEND, strlen(C23_BAD_SEND), &bad_mod, NULL, 0U, &diag) != NOMOS_LANG_OK);

    nir_module_t tx_mod;
    nir_module_t rx_mod;
    CHECK(nomos_c2nir_compile(C23_IPC_TX, strlen(C23_IPC_TX), &tx_mod, NULL, 0U, &diag) == NOMOS_LANG_OK);
    CHECK(nomos_scm2nir_compile(SCM_IPC_RX, strlen(SCM_IPC_RX), &rx_mod, NULL, 0U, &diag) == NOMOS_LANG_OK);

    /* Verify bare-metal `nomos_aot_compile_arm64_el0` emits literal `svc #0` (`0xD4000001U`) traps! */
    CHECK(nomos_aot_compile_arm64_el0(&tx_mod, a64_buf, sizeof(a64_buf), &a64_len) == NOMOS_AOT_OK);
    CHECK(nomos_aot_compile_x86_64(&tx_mod, x64_buf, sizeof(x64_buf), &x64_len) == NOMOS_AOT_OK);
    uint32_t        svc_cnt = 0U;
    const uint32_t* a64_wds = (const uint32_t*)(const void*)a64_buf;
    for (size_t w = 0U; w < a64_len / 4U; ++w) {
        if (a64_wds[w] == 0xD4000001U) {
            svc_cnt++;
        }
    }
    CHECK(svc_cnt == 3U); /* sys_arena_create + sys_arena_map + sys_chan_send */

    /* Execute both AOT-compiled `W^X` modules across two isolated kernel CSpaces! */
    nomos_kernel_t k;
    uint32_t       init_pid = 0U, tx_pid = 0U, rx_pid = 0U;
    CHECK(nomos_kernel_init(&k, g_m13_slabs, 16U, &init_pid) == NOMOS_OK);
    CHECK(nomos_sys_spawn(&k, init_pid, "tx", NOMOS_CAP_INVALID, NOMOS_XFER_MOVE, &tx_pid, NULL, NULL) == NOMOS_OK);
    CHECK(nomos_sys_spawn(&k, init_pid, "rx", NOMOS_CAP_INVALID, NOMOS_XFER_MOVE, &rx_pid, NULL, NULL) == NOMOS_OK);
    nomos_cap_t tx_ep = 0, ch_b = 0, rx_ep = 0;
    CHECK(nomos_sys_chan_create(&k, tx_pid, 4U, &tx_ep, &ch_b) == NOMOS_OK);
    CHECK(nomos_sys_chan_grant_ep(&k, tx_pid, ch_b, rx_pid, &rx_ep) == NOMOS_OK);

    host_sys_ctx_t hctx = {.kernel = &k, .active_pid = tx_pid};
    nomos_aot_set_host_syscall_handler(host_nir_syscall_bridge, &hctx);

    nomos_code_arena_t tx_code, rx_code;
    CHECK(nomos_aot_mint_wx_host(&tx_mod, &tx_code) == NOMOS_AOT_OK);
    CHECK(nomos_aot_mint_wx_host(&rx_mod, &rx_code) == NOMOS_AOT_OK);
    fn2_cap_i64_t tx_fn = NULL;
    fn1_cap_t     rx_fn = NULL;
    memcpy(&tx_fn, &tx_code.rx_base, sizeof(tx_fn));
    memcpy(&rx_fn, &rx_code.rx_base, sizeof(rx_fn));

    CHECK(tx_fn(tx_ep, 7) == 0);
    hctx.active_pid = rx_pid;
    CHECK(rx_fn(rx_ep) == (700 + 16));

    nomos_aot_free_code_arena(&tx_code);
    nomos_aot_free_code_arena(&rx_code);
    nomos_aot_set_host_syscall_handler(NULL, NULL);

    printf("All M9/M13 C23 & R7RS Scheme -> NIR compiler, ^Package, and nir.sys.* capability IPC tests passed.\n");
    return 0;
}
