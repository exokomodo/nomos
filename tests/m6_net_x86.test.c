#include <nomos/aot_x86_64.h>
#include <nomos/ndron.h>
#include <nomos/net_cap.h>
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

static void test_capability_scoped_networking(void) {
    nomos_netd_t netd;
    nomos_netd_init(&netd);

    /* Root org capability: 10.0.0.0/8, ports 80..8443, TCP|TLS13|HTTPS, *.exokomodo.com */
    nomos_net_cap_t org_net = 0ULL;
    CHECK(nomos_netd_mint_root(&netd,
                               nomos_ipv4_pack(10, 0, 0, 0),
                               8U,
                               80U,
                               8443U,
                               NOMOS_PROTO_TCP | NOMOS_PROTO_TLS13 | NOMOS_PROTO_HTTPS,
                               "exokomodo.com",
                               &org_net) == NOMOS_OK);

    /* Attenuate to 10.42.0.0/16, port 443..443, HTTPS-only, api.exokomodo.com */
    nomos_net_cap_t app_https = 0ULL;
    CHECK(nomos_netd_attenuate(&netd,
                               org_net,
                               nomos_ipv4_pack(10, 42, 0, 0),
                               16U,
                               443U,
                               443U,
                               NOMOS_PROTO_HTTPS,
                               "api.exokomodo.com",
                               &app_https) == NOMOS_OK);

    /* Attempting to widen CIDR (/16 -> /8), port (443 -> 80), or spoof suffix MUST fail! */
    nomos_net_cap_t bad = 0ULL;
    CHECK(nomos_netd_attenuate(&netd,
                               app_https,
                               nomos_ipv4_pack(10, 0, 0, 0),
                               8U,
                               443U,
                               443U,
                               NOMOS_PROTO_HTTPS,
                               "api.exokomodo.com",
                               &bad) == NOMOS_ERR_CAP_RIGHTS);
    CHECK(nomos_netd_attenuate(&netd,
                               app_https,
                               nomos_ipv4_pack(10, 42, 0, 0),
                               16U,
                               80U,
                               443U,
                               NOMOS_PROTO_HTTPS,
                               "api.exokomodo.com",
                               &bad) == NOMOS_ERR_CAP_RIGHTS);
    CHECK(nomos_netd_attenuate(&netd,
                               org_net,
                               nomos_ipv4_pack(10, 42, 0, 0),
                               16U,
                               443U,
                               443U,
                               NOMOS_PROTO_HTTPS,
                               "evil-exokomodo.com",
                               &bad) == NOMOS_ERR_CAP_RIGHTS);

    uint8_t     req_arena[NDRON_ARENA_QUANTUM] __attribute__((aligned(16)));
    const char* ok_req = "^NetConnect {:host \"v1.api.exokomodo.com\" :ip (10 42 9 12) :port 443 :proto :https}";
    CHECK(ndron_parse_text(ok_req, strlen(ok_req), req_arena, sizeof(req_arena), NULL) == NDRON_OK);
    CHECK(nomos_netd_authorize_dron(&netd, app_https, req_arena) == NOMOS_OK);

    /* Plain TCP or out-of-subnet IP is denied */
    const char* bad_proto = "^NetConnect {:host \"v1.api.exokomodo.com\" :ip (10 42 9 12) :port 443 :proto :tcp}";
    CHECK(ndron_parse_text(bad_proto, strlen(bad_proto), req_arena, sizeof(req_arena), NULL) == NDRON_OK);
    CHECK(nomos_netd_authorize_dron(&netd, app_https, req_arena) == NOMOS_ERR_CAP_RIGHTS);
}

static void test_cross_isa_nir_x86_64_and_host_execution(void) {
    /*
     * Compile the EXACT SAME portable `.nir` modules (`virtio_probe.nir`, zero-parse
     * DRON v2 `^Vec2` traversal, and multi-block arithmetic loop) to BOTH `aarch64`
     * and `x86_64`, AND execute natively on whichever ISA (`arm64` or `x86_64`) runs the test!
     */
    nir_module_t probe_nir;
    CHECK(nomos_build_virtio_probe_nir(&probe_nir) == NIR_OK);

    uint8_t arm64_buf[4096];
    uint8_t x64_buf[4096];
    size_t  arm64_len = 0U;
    size_t  x64_len   = 0U;
    CHECK(nomos_aot_compile_arm64(&probe_nir, arm64_buf, sizeof(arm64_buf), &arm64_len) == NOMOS_AOT_OK);
    CHECK(nomos_aot_compile_x86_64(&probe_nir, x64_buf, sizeof(x64_buf), &x64_len) == NOMOS_AOT_OK);
    CHECK(arm64_len > 0U && x64_len > 0U);
    /* Verify x86_64 prologue starts with `push rbp; mov rbp, rsp` (55 48 89 E5) */
    CHECK(x64_buf[0] == 0x55U && x64_buf[1] == 0x48U && x64_buf[2] == 0x89U && x64_buf[3] == 0xE5U);

#if defined(__aarch64__) || defined(__x86_64__)
    /* 1. Execute `virtio_probe.nir` natively on host CPU (ARM64 Mac locally, x86_64 Xeon/EPYC in CI!) */
    nomos_code_arena_t probe_code;
    CHECK(nomos_aot_mint_wx_host(&probe_nir, &probe_code) == NOMOS_AOT_OK);
    nomos_virtio_probe_fn_t probe_fn = NULL;
    memcpy(&probe_fn, &probe_code.rx_base, sizeof(probe_fn));

    uint32_t mmio[64];
    memset(mmio, 0, sizeof(mmio));
    mmio[VIRTIO_MMIO_MAGIC_VALUE / 4U] = VIRTIO_MAGIC_LE;
    mmio[VIRTIO_MMIO_VERSION / 4U]     = 2U;
    mmio[VIRTIO_MMIO_DEVICE_ID / 4U]   = VIRTIO_DEV_GPU;
    CHECK(probe_fn((uintptr_t)mmio) == ((2LL << 16) | VIRTIO_DEV_GPU));
    CHECK(mmio[VIRTIO_MMIO_STATUS / 4U] == (VIRTIO_STATUS_ACKNOWLEDGE | VIRTIO_STATUS_DRIVER));
    nomos_aot_free_code_arena(&probe_code);

    /* 2. Execute zero-parse DRON v2 `NIR_OP_DRON_REL_PTR` + arithmetic loop natively on host CPU! */
    uint8_t     arena[NDRON_ARENA_QUANTUM] __attribute__((aligned(16)));
    const char* vec_src = "^Vec2 (1337 2027)";
    CHECK(ndron_parse_text(vec_src, strlen(vec_src), arena, sizeof(arena), NULL) == NDRON_OK);

    nir_module_t dm;
    nir_type_t   dparams[1] = {NIR_TY_PTR};
    nir_module_init(&dm, NIR_MOD_DEFAULT, NIR_TY_I64, 1U, dparams);
    uint16_t b0 = 0U;
    CHECK(nir_add_block(&dm, &b0) == NIR_OK);
    uint16_t list_ptr  = 0U;
    uint16_t elems_ptr = 0U;
    uint16_t vx        = 0U;
    uint16_t vy        = 0U;
    uint16_t vsum      = 0U;
    CHECK(nir_emit_dron_rel_ptr(&dm, 0U, &list_ptr) == NIR_OK);
    CHECK(nir_emit_dron_rel_ptr(&dm, list_ptr, &elems_ptr) == NIR_OK);
    CHECK(nir_emit_load(&dm, NIR_OP_LOAD_I64, elems_ptr, 8, &vx) == NIR_OK);
    CHECK(nir_emit_load(&dm, NIR_OP_LOAD_I64, elems_ptr, 24, &vy) == NIR_OK);
    CHECK(nir_emit_binop(&dm, NIR_OP_ADD, vx, vy, &vsum) == NIR_OK);
    CHECK(nir_emit_ret(&dm, vsum) == NIR_OK);

    nomos_code_arena_t dron_code;
    CHECK(nomos_aot_mint_wx_host(&dm, &dron_code) == NOMOS_AOT_OK);
    typedef int64_t (*vec_fn_t)(const ndron_val_t*);
    vec_fn_t vec_fn = NULL;
    memcpy(&vec_fn, &dron_code.rx_base, sizeof(vec_fn));
    CHECK(vec_fn(ndron_root(arena)) == (1337 + 2027));
    nomos_aot_free_code_arena(&dron_code);
#endif
}

int main(void) {
    test_capability_scoped_networking();
    test_cross_isa_nir_x86_64_and_host_execution();
    printf("All M6 capability-scoped networking and cross-ISA NIR->x86_64 AOT tests passed.\n");
    return 0;
}
