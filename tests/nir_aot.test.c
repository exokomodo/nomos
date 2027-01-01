#include <nomos/aot_arm64.h>
#include <nomos/cap.h>
#include <nomos/ndron.h>
#include <nomos/nir.h>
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

static void test_verifier_rejects_capability_forgery_and_unprivileged_mmio(void) {
    /* 1. Attempting to pass an I64 integer into NIR_OP_CAP_RIGHTS MUST fail as CAP_FORGERY */
    nir_module_t forge_mod;
    nir_type_t   ptypes[1] = {NIR_TY_I64};
    nir_module_init(&forge_mod, NIR_MOD_DEFAULT, NIR_TY_I64, 1U, ptypes);
    uint16_t b0 = 0U;
    CHECK(nir_add_block(&forge_mod, &b0) == NIR_OK);
    uint16_t forged_rights = 0U;
    CHECK(nir_emit_cap_rights(&forge_mod, 0U /* param 0 is I64, NOT CAP! */, &forged_rights) == NIR_OK);
    CHECK(nir_emit_ret(&forge_mod, forged_rights) == NIR_OK);

    uint32_t bad_idx = 999U;
    CHECK(nir_verify(&forge_mod, &bad_idx) == NIR_ERR_CAP_FORGERY);
    CHECK(bad_idx == 0U);

    /* 2. Attempting MMIO in a non-driver module MUST fail as DRIVER_PERM */
    nir_module_t mmio_mod;
    nir_type_t   dtypes[2] = {NIR_TY_CAP, NIR_TY_I64};
    nir_module_init(&mmio_mod, NIR_MOD_DEFAULT /* missing NIR_MOD_DRIVER! */, NIR_TY_I64, 2U, dtypes);
    CHECK(nir_add_block(&mmio_mod, &b0) == NIR_OK);
    uint16_t reg_val = 0U;
    CHECK(nir_emit_hw_mmio_load32(&mmio_mod, 0U, 1U, &reg_val) == NIR_OK);
    CHECK(nir_emit_ret(&mmio_mod, reg_val) == NIR_OK);
    CHECK(nir_verify(&mmio_mod, &bad_idx) == NIR_ERR_DRIVER_PERM);

    /* Granting NIR_MOD_DRIVER in package manifest passes verification */
    mmio_mod.flags = NIR_MOD_DRIVER;
    CHECK(nir_verify(&mmio_mod, NULL) == NIR_OK);
}

static void test_nir_wire_roundtrip_and_aot_loop_execution(void) {
    /* Build loop: sum_1_to_n(n: i64) -> i64 */
    nir_module_t m;
    nir_type_t   params[1] = {NIR_TY_I64};
    nir_module_init(&m, NIR_MOD_DEFAULT, NIR_TY_I64, 1U, params);

    uint16_t loc_acc = 0U;
    uint16_t loc_i   = 0U;
    CHECK(nir_decl_local(&m, NIR_TY_I64, &loc_acc) == NIR_OK);
    CHECK(nir_decl_local(&m, NIR_TY_I64, &loc_i) == NIR_OK);

    uint16_t b_entry = 0U;
    uint16_t b_cond  = 0U;
    uint16_t b_body  = 0U;
    uint16_t b_exit  = 0U;
    CHECK(nir_add_block(&m, &b_entry) == NIR_OK);
    CHECK(nir_add_block(&m, &b_cond) == NIR_OK);
    CHECK(nir_add_block(&m, &b_body) == NIR_OK);
    CHECK(nir_add_block(&m, &b_exit) == NIR_OK);

    /* b_entry: acc = 0; i = 1; br b_cond */
    CHECK(nir_use_block(&m, b_entry) == NIR_OK);
    uint16_t c0 = 0U;
    uint16_t c1 = 0U;
    CHECK(nir_emit_const_i64(&m, 0, &c0) == NIR_OK);
    CHECK(nir_emit_const_i64(&m, 1, &c1) == NIR_OK);
    CHECK(nir_emit_local_set(&m, loc_acc, c0) == NIR_OK);
    CHECK(nir_emit_local_set(&m, loc_i, c1) == NIR_OK);
    CHECK(nir_emit_br(&m, b_cond) == NIR_OK);

    /* b_cond: if (i > n) br b_exit else br b_body */
    CHECK(nir_use_block(&m, b_cond) == NIR_OK);
    uint16_t cur_i = 0U;
    uint16_t done  = 0U;
    CHECK(nir_emit_local_get(&m, NIR_TY_I64, loc_i, &cur_i) == NIR_OK);
    CHECK(nir_emit_binop(&m, NIR_OP_CMP_GT, cur_i, 0U /* param n */, &done) == NIR_OK);
    CHECK(nir_emit_condbr(&m, done, b_exit, b_body) == NIR_OK);

    /* b_body: acc = acc + i; i = i + 1; br b_cond */
    CHECK(nir_use_block(&m, b_body) == NIR_OK);
    uint16_t cur_acc  = 0U;
    uint16_t body_i   = 0U;
    uint16_t one      = 0U;
    uint16_t next_acc = 0U;
    uint16_t next_i   = 0U;
    CHECK(nir_emit_local_get(&m, NIR_TY_I64, loc_acc, &cur_acc) == NIR_OK);
    CHECK(nir_emit_local_get(&m, NIR_TY_I64, loc_i, &body_i) == NIR_OK);
    CHECK(nir_emit_binop(&m, NIR_OP_ADD, cur_acc, body_i, &next_acc) == NIR_OK);
    CHECK(nir_emit_local_set(&m, loc_acc, next_acc) == NIR_OK);
    CHECK(nir_emit_const_i64(&m, 1, &one) == NIR_OK);
    CHECK(nir_emit_binop(&m, NIR_OP_ADD, body_i, one, &next_i) == NIR_OK);
    CHECK(nir_emit_local_set(&m, loc_i, next_i) == NIR_OK);
    CHECK(nir_emit_br(&m, b_cond) == NIR_OK);

    /* b_exit: ret acc */
    CHECK(nir_use_block(&m, b_exit) == NIR_OK);
    uint16_t final_acc = 0U;
    CHECK(nir_emit_local_get(&m, NIR_TY_I64, loc_acc, &final_acc) == NIR_OK);
    CHECK(nir_emit_ret(&m, final_acc) == NIR_OK);

    /* Serialize to binary .nir wire bytes and deserialize */
    uint8_t wire[8192];
    size_t  wire_len = 0U;
    CHECK(nir_serialize(&m, wire, sizeof(wire), &wire_len) == NIR_OK);

    nir_module_t loaded;
    CHECK(nir_deserialize(wire, wire_len, &loaded) == NIR_OK);

#if defined(__aarch64__)
    nomos_code_arena_t code;
    CHECK(nomos_aot_mint_wx_arm64(&loaded, &code) == NOMOS_AOT_OK);
    typedef int64_t (*sum_fn_t)(int64_t);
    sum_fn_t fn = (sum_fn_t)code.rx_base;
    CHECK(fn(0) == 0);
    CHECK(fn(10) == 55);
    CHECK(fn(100) == 5050);
    CHECK(fn(1000) == 500500);
    nomos_aot_free_code_arena(&code);
#endif
}

static void test_aot_zero_parse_dron_traversal_and_driver_mmio(void) {
    /*
     * 1. Build a DRON v2 arena holding `^Vec2 (420 999)` and compile a NIR function
     *    that traverses ^Tagged -> List -> elem[0] + elem[1] directly via NIR_OP_DRON_REL_PTR!
     */
    uint8_t     arena[NDRON_ARENA_QUANTUM] __attribute__((aligned(16)));
    const char* dron_src = "^Vec2 (420 999)";
    CHECK(ndron_parse_text(dron_src, strlen(dron_src), arena, sizeof(arena), NULL) == NDRON_OK);

    nir_module_t dm;
    nir_type_t   dparams[1] = {NIR_TY_PTR}; /* param 0 = root ndron_val_t* */
    nir_module_init(&dm, NIR_MOD_DEFAULT, NIR_TY_I64, 1U, dparams);
    uint16_t blk = 0U;
    CHECK(nir_add_block(&dm, &blk) == NIR_OK);

    uint16_t list_slot_ptr = 0U;
    uint16_t elems_ptr     = 0U;
    uint16_t x_val         = 0U;
    uint16_t y_val         = 0U;
    uint16_t sum_val       = 0U;
    CHECK(nir_emit_dron_rel_ptr(&dm, 0U, &list_slot_ptr) == NIR_OK);
    CHECK(nir_emit_dron_rel_ptr(&dm, list_slot_ptr, &elems_ptr) == NIR_OK);
    /* ndron_val_t is 16 bytes; payload.i64 sits at byte offset +8 */
    CHECK(nir_emit_load(&dm, NIR_OP_LOAD_I64, elems_ptr, 8, &x_val) == NIR_OK);
    CHECK(nir_emit_load(&dm, NIR_OP_LOAD_I64, elems_ptr, 16 + 8, &y_val) == NIR_OK);
    CHECK(nir_emit_binop(&dm, NIR_OP_ADD, x_val, y_val, &sum_val) == NIR_OK);
    CHECK(nir_emit_ret(&dm, sum_val) == NIR_OK);

    /*
     * 2. Portable bytecode driver module: writes & reads back 32-bit MMIO register
     */
    nir_module_t drvm;
    nir_type_t   drv_params[3] = {NIR_TY_CAP, NIR_TY_I64, NIR_TY_I64};
    nir_module_init(&drvm, NIR_MOD_DRIVER, NIR_TY_I64, 3U, drv_params);
    CHECK(nir_add_block(&drvm, &blk) == NIR_OK);
    CHECK(nir_emit_hw_mmio_store32(&drvm, 0U, 1U, 2U) == NIR_OK);
    uint16_t readback = 0U;
    CHECK(nir_emit_hw_mmio_load32(&drvm, 0U, 1U, &readback) == NIR_OK);
    CHECK(nir_emit_ret(&drvm, readback) == NIR_OK);

#if defined(__aarch64__)
    nomos_code_arena_t dron_code;
    CHECK(nomos_aot_mint_wx_arm64(&dm, &dron_code) == NOMOS_AOT_OK);
    typedef int64_t (*dron_vec_sum_fn_t)(const ndron_val_t*);
    dron_vec_sum_fn_t vec_sum = (dron_vec_sum_fn_t)dron_code.rx_base;
    CHECK(vec_sum(ndron_root(arena)) == 1419);
    nomos_aot_free_code_arena(&dron_code);

    nomos_code_arena_t drv_code;
    CHECK(nomos_aot_mint_wx_arm64(&drvm, &drv_code) == NOMOS_AOT_OK);
    uint32_t fake_mmio_regs[8] = {0};
    typedef int64_t (*drv_io_fn_t)(uintptr_t, int64_t, int64_t);
    drv_io_fn_t drv_io = (drv_io_fn_t)drv_code.rx_base;
    CHECK(drv_io((uintptr_t)fake_mmio_regs, 16, 0x74726976 /* "virt" */) == 0x74726976);
    CHECK(fake_mmio_regs[4] == 0x74726976U);
    nomos_aot_free_code_arena(&drv_code);
#endif
}

int main(void) {
    test_verifier_rejects_capability_forgery_and_unprivileged_mmio();
    test_nir_wire_roundtrip_and_aot_loop_execution();
    test_aot_zero_parse_dron_traversal_and_driver_mmio();
    printf("All NIR bytecode verifier and ARM64 W^X AOT tests passed.\n");
    return 0;
}
