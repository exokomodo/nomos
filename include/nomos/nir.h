#ifndef NOMOS_NIR_H
#define NOMOS_NIR_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * NIR (Nomos Intermediate Representation) — LP64 Typed SSA Bytecode & Verifier.
 *
 * Enforces Option A isolation:
 *  - Manual memory management (PTR arithmetic, loads/stores) allowed freely inside
 *    each process's hardware MMU sandbox with zero GC overhead.
 *  - Capabilities (NIR_TY_CAP) are unforgeable SSA values: integer/pointer casts
 *    to CAP and raw memory loads/stores of CAP are statically rejected.
 *  - Privileged hardware driver operations (MMIO) require NIR_MOD_DRIVER capability
 *    declaration in the module header.
 */

#define NIR_MAGIC 0x4D52494EU /* "NIRM" in little-endian */
#define NIR_VERSION 1U

#define NIR_MAX_PARAMS 8U
#define NIR_MAX_LOCALS 8U
#define NIR_MAX_BLOCKS 32U
#define NIR_MAX_INSTS 256U
#define NIR_MAX_VALUES (NIR_MAX_PARAMS + NIR_MAX_INSTS)

#define NIR_MOD_DEFAULT 0U
#define NIR_MOD_DRIVER (1U << 0)

/* Verified capability syscall IDs (`nir.sys.*` -> `svc #0` / AOT syscall gate) */
#define NOMOS_SYS_ARENA_CREATE 10ULL
#define NOMOS_SYS_ARENA_MAP 11ULL
#define NOMOS_SYS_ARENA_SEAL 12ULL
#define NOMOS_SYS_CHAN_SEND 13ULL
#define NOMOS_SYS_CHAN_RECV 14ULL

typedef enum nir_type {
    NIR_TY_VOID = 0,
    NIR_TY_I64  = 1,
    NIR_TY_PTR  = 2,
    NIR_TY_CAP  = 3,
} nir_type_t;

typedef enum nir_op {
    NIR_OP_NOP       = 0,
    NIR_OP_CONST_I64 = 1,
    NIR_OP_ADD       = 2,
    NIR_OP_SUB       = 3,
    NIR_OP_MUL       = 4,
    NIR_OP_UDIV      = 5,
    NIR_OP_AND       = 6,
    NIR_OP_OR        = 7,
    NIR_OP_XOR       = 8,
    NIR_OP_SHL       = 9,
    NIR_OP_LSR       = 10,
    NIR_OP_CMP_EQ    = 11,
    NIR_OP_CMP_LT    = 12,
    NIR_OP_CMP_GT    = 13,
    NIR_OP_SELECT    = 14,

    /* Typed local register variables for zero-GC loops without complex phi tables */
    NIR_OP_LOCAL_GET = 15,
    NIR_OP_LOCAL_SET = 16,

    /* Process-interior manual memory & zero-parse DRON v2 relative-offset traversal */
    NIR_OP_PTR_OFFSET   = 17,
    NIR_OP_LOAD_I64     = 18,
    NIR_OP_LOAD_U32     = 19,
    NIR_OP_STORE_I64    = 20,
    NIR_OP_STORE_U32    = 21,
    NIR_OP_DRON_REL_PTR = 22, /* Resolves signed 32-bit rel_off at [slot + 8] relative to slot */

    /* Capability-safe boundary & CPU-portable driver MMIO intrinsics */
    NIR_OP_CAP_RIGHTS      = 23,
    NIR_OP_HW_MMIO_LOAD32  = 24,
    NIR_OP_HW_MMIO_STORE32 = 25,

    /* Basic-block terminators */
    NIR_OP_BR     = 26,
    NIR_OP_CONDBR = 27,
    NIR_OP_RET    = 28,

    /* Milestone M13: Verified capability syscall intrinsics (`nir.sys.*` -> `EL0` `svc #0`) */
    NIR_OP_SYS_ARENA_CREATE = 29, /* () -> CAP */
    NIR_OP_SYS_ARENA_MAP    = 30, /* (cap: CAP, writable: I64) -> PTR */
    NIR_OP_SYS_ARENA_SEAL   = 31, /* (cap: CAP) -> CAP */
    NIR_OP_SYS_CHAN_SEND    = 32, /* (ep: CAP, arena: CAP, mode: I64) -> I64 */
    NIR_OP_SYS_CHAN_RECV    = 33, /* (ep: CAP) -> CAP */
} nir_op_t;

typedef enum nir_status {
    NIR_OK                = 0,
    NIR_ERR_NULL          = -1,
    NIR_ERR_LIMIT         = -2,
    NIR_ERR_TYPE_MISMATCH = -3,
    NIR_ERR_CAP_FORGERY   = -4,
    NIR_ERR_DRIVER_PERM   = -5,
    NIR_ERR_SSA_UNDEF     = -6,
    NIR_ERR_BAD_CFG       = -7,
    NIR_ERR_WIRE_FORMAT   = -8,
} nir_status_t;

typedef struct nir_inst {
    uint8_t  op;
    uint8_t  type;
    uint16_t dst;
    uint16_t src0;
    uint16_t src1;
    uint16_t src2;
    uint16_t aux;
    int64_t  imm;
} nir_inst_t;

typedef struct nir_block {
    uint32_t first_inst;
    uint32_t inst_count;
} nir_block_t;

typedef struct nir_module {
    uint32_t    flags;
    uint8_t     ret_type;
    uint8_t     param_count;
    uint8_t     local_count;
    uint8_t     param_types[NIR_MAX_PARAMS];
    uint8_t     local_types[NIR_MAX_LOCALS];
    uint32_t    block_count;
    uint32_t    inst_count;
    uint16_t    next_val_id;
    uint16_t    current_block;
    nir_block_t blocks[NIR_MAX_BLOCKS];
    nir_inst_t  insts[NIR_MAX_INSTS];
} nir_module_t;

/* Module builder API */
void nir_module_init(
    nir_module_t* m, uint32_t flags, nir_type_t ret_type, uint8_t param_count, const nir_type_t* param_types);

nir_status_t nir_decl_local(nir_module_t* m, nir_type_t type, uint16_t* local_id_out);
nir_status_t nir_add_block(nir_module_t* m, uint16_t* block_id_out);
nir_status_t nir_use_block(nir_module_t* m, uint16_t block_id);

/* Instruction emitters (return NIR_OK and write SSA value ID to *val_out when applicable) */
nir_status_t nir_emit_const_i64(nir_module_t* m, int64_t imm, uint16_t* val_out);
nir_status_t nir_emit_binop(nir_module_t* m, nir_op_t op, uint16_t lhs, uint16_t rhs, uint16_t* val_out);
nir_status_t
nir_emit_select(nir_module_t* m, nir_type_t type, uint16_t cond, uint16_t v_true, uint16_t v_false, uint16_t* val_out);
nir_status_t nir_emit_local_get(nir_module_t* m, nir_type_t type, uint16_t local_id, uint16_t* val_out);
nir_status_t nir_emit_local_set(nir_module_t* m, uint16_t local_id, uint16_t src_val);
nir_status_t nir_emit_ptr_offset(nir_module_t* m, uint16_t base_ptr, uint16_t byte_off_i64, uint16_t* ptr_out);
nir_status_t nir_emit_load(nir_module_t* m, nir_op_t load_op, uint16_t ptr_val, int32_t imm_offset, uint16_t* val_out);
nir_status_t
nir_emit_store(nir_module_t* m, nir_op_t store_op, uint16_t ptr_val, uint16_t src_val, int32_t imm_offset);
nir_status_t nir_emit_dron_rel_ptr(nir_module_t* m, uint16_t slot_ptr, uint16_t* ptr_out);
nir_status_t nir_emit_cap_rights(nir_module_t* m, uint16_t cap_val, uint16_t* rights_out);
nir_status_t nir_emit_hw_mmio_load32(nir_module_t* m, uint16_t hw_cap_val, uint16_t reg_off_val, uint16_t* val_out);
nir_status_t nir_emit_hw_mmio_store32(nir_module_t* m, uint16_t hw_cap_val, uint16_t reg_off_val, uint16_t val);

nir_status_t nir_emit_sys_arena_create(nir_module_t* m, uint16_t* cap_out);
nir_status_t nir_emit_sys_arena_map(nir_module_t* m, uint16_t arena_cap, uint16_t writable_i64, uint16_t* ptr_out);
nir_status_t nir_emit_sys_arena_seal(nir_module_t* m, uint16_t arena_cap, uint16_t* ro_cap_out);
nir_status_t nir_emit_sys_chan_send(
    nir_module_t* m, uint16_t ep_cap, uint16_t arena_cap, uint16_t xfer_mode_i64, uint16_t* status_out);
nir_status_t nir_emit_sys_chan_recv(nir_module_t* m, uint16_t ep_cap, uint16_t* arena_cap_out);

nir_status_t nir_emit_br(nir_module_t* m, uint16_t target_block);
nir_status_t nir_emit_condbr(nir_module_t* m, uint16_t cond_val, uint16_t true_block, uint16_t false_block);
nir_status_t nir_emit_ret(nir_module_t* m, uint16_t ret_val);
nir_status_t nir_emit_ret_void(nir_module_t* m);

/* Static safety, SSA, CFG, and capability-unforgeability verifier */
nir_status_t nir_verify(const nir_module_t* m, uint32_t* bad_inst_index_out);

/* Compact binary wire serializer / deserializer (".nir") */
nir_status_t nir_serialize(const nir_module_t* m, uint8_t* out_buf, size_t out_capacity, size_t* written_out);

nir_status_t nir_deserialize(const uint8_t* buf, size_t len, nir_module_t* out_m);

#ifdef __cplusplus
}
#endif

#endif /* NOMOS_NIR_H */
