#include <nomos/aot_arm64.h>

#ifndef NOMOS_FREESTANDING
#include <sys/mman.h>
#include <unistd.h>

#ifdef __APPLE__
#include <libkern/OSCacheControl.h>
#endif

static nomos_aot_syscall_fn_t g_host_syscall_fn  = NULL;
static void*                  g_host_syscall_ctx = NULL;

void nomos_aot_set_host_syscall_handler(nomos_aot_syscall_fn_t fn, void* ctx) {
    g_host_syscall_fn  = fn;
    g_host_syscall_ctx = ctx;
}

uint64_t nomos_aot_dispatch_host_syscall(uint64_t sysno, uint64_t arg0, uint64_t arg1, uint64_t arg2) {
    if (g_host_syscall_fn == NULL) {
        return UINT64_MAX;
    }
    return g_host_syscall_fn(g_host_syscall_ctx, sysno, arg0, arg1, arg2);
}
#endif /* !NOMOS_FREESTANDING */

/*
 * Register & Stack Frame Plan (AAPCS64 compliant):
 *  - Incoming params x0..x7 are spilled immediately into SSA slots [0..param_count-1].
 *  - Callee-saved registers x19..x26 hold NIR local variables 0..7 in hardware registers!
 *  - Scratch registers x9, x10, x11 evaluate each SSA instruction and write result to
 *    SSA stack slot [sp, #ssa_off(val_id)].
 *  - Frame layout:
 *      [x29, #0]       saved x29, x30 (16B)
 *      [x29, #16..80]  saved x19..x26 (64B)
 *      [sp, #0..N]     16B-aligned SSA value slots (8B * next_val_id, <= 2176B)
 */

typedef struct arm64_emit {
    uint32_t* words;
    size_t    max_words;
    size_t    count;
    bool      overflow;
} arm64_emit_t;

typedef struct branch_fixup {
    size_t   word_index;
    uint16_t target_block;
    bool     is_cbnz_x9;
} branch_fixup_t;

static void emit32(arm64_emit_t* e, uint32_t insn) {
    if (e->count >= e->max_words) {
        e->overflow = true;
        return;
    }
    e->words[e->count++] = insn;
}

/* STP Xt1, Xt2, [Xn, #imm7*8] (64-bit signed offset) */
static uint32_t enc_stp64(uint8_t rt1, uint8_t rt2, uint8_t rn, int32_t byte_off) {
    uint32_t imm7 = (uint32_t)((byte_off / 8) & 0x7F);
    return 0xA9000000U | (imm7 << 15U) | ((uint32_t)rt2 << 10U) | ((uint32_t)rn << 5U) | rt1;
}

/* LDP Xt1, Xt2, [Xn, #imm7*8] (64-bit signed offset) */
static uint32_t enc_ldp64(uint8_t rt1, uint8_t rt2, uint8_t rn, int32_t byte_off) {
    uint32_t imm7 = (uint32_t)((byte_off / 8) & 0x7F);
    return 0xA9400000U | (imm7 << 15U) | ((uint32_t)rt2 << 10U) | ((uint32_t)rn << 5U) | rt1;
}

/* ADD Xd, Xn, #imm12 */
static uint32_t enc_add_imm(uint8_t rd, uint8_t rn, uint16_t imm12) {
    return 0x91000000U | (((uint32_t)imm12 & 0xFFFU) << 10U) | ((uint32_t)rn << 5U) | rd;
}

/* SUB Xd, Xn, #imm12 */
static uint32_t enc_sub_imm(uint8_t rd, uint8_t rn, uint16_t imm12) {
    return 0xD1000000U | (((uint32_t)imm12 & 0xFFFU) << 10U) | ((uint32_t)rn << 5U) | rd;
}

/* STR Xt, [Xn, #uimm12*8] */
static uint32_t enc_str64_uoff(uint8_t rt, uint8_t rn, uint32_t byte_off) {
    uint32_t imm12 = (byte_off / 8U) & 0xFFFU;
    return 0xF9000000U | (imm12 << 10U) | ((uint32_t)rn << 5U) | rt;
}

/* LDR Xt, [Xn, #uimm12*8] */
static uint32_t enc_ldr64_uoff(uint8_t rt, uint8_t rn, uint32_t byte_off) {
    uint32_t imm12 = (byte_off / 8U) & 0xFFFU;
    return 0xF9400000U | (imm12 << 10U) | ((uint32_t)rn << 5U) | rt;
}

/* STR Wt, [Xn, #0] */
static uint32_t enc_str32_zero(uint8_t rt, uint8_t rn) { return 0xB9000000U | ((uint32_t)rn << 5U) | rt; }

/* LDR Wt, [Xn, #0] (zero-extends into Xt) */
static uint32_t enc_ldr32_zero(uint8_t rt, uint8_t rn) { return 0xB9400000U | ((uint32_t)rn << 5U) | rt; }

/* LDRSW Xt, [Xn, #uimm12*4] (sign-extends 32-bit int into 64-bit Xt) */
static uint32_t enc_ldrsw_uoff(uint8_t rt, uint8_t rn, uint32_t byte_off) {
    uint32_t imm12 = (byte_off / 4U) & 0xFFFU;
    return 0xB9800000U | (imm12 << 10U) | ((uint32_t)rn << 5U) | rt;
}

static void emit_mov_imm64(arm64_emit_t* e, uint8_t rd, uint64_t val) {
    /* MOVZ Xd, #imm16, LSL #0 */
    emit32(e, 0xD2800000U | ((uint32_t)(val & 0xFFFFULL) << 5U) | rd);
    for (uint32_t hw = 1U; hw < 4U; ++hw) {
        uint16_t chunk = (uint16_t)((val >> (hw * 16U)) & 0xFFFFULL);
        if (chunk != 0U) {
            /* MOVK Xd, #imm16, LSL #(hw*16) */
            emit32(e, 0xF2800000U | (hw << 21U) | ((uint32_t)chunk << 5U) | rd);
        }
    }
}

static void emit_load_ssa(arm64_emit_t* e, uint8_t dst_reg, uint16_t val_id) {
    emit32(e, enc_ldr64_uoff(dst_reg, 31U /* SP */, (uint32_t)val_id * 8U));
}

static void emit_store_ssa(arm64_emit_t* e, uint16_t val_id, uint8_t src_reg) {
    emit32(e, enc_str64_uoff(src_reg, 31U /* SP */, (uint32_t)val_id * 8U));
}

static void emit_epilogue_and_ret(arm64_emit_t* e, uint32_t ssa_bytes) {
    if (ssa_bytes > 0U) {
        emit32(e, enc_add_imm(31U, 31U, (uint16_t)ssa_bytes));
    }
    emit32(e, enc_ldp64(19U, 20U, 31U, 16));
    emit32(e, enc_ldp64(21U, 22U, 31U, 32));
    emit32(e, enc_ldp64(23U, 24U, 31U, 48));
    emit32(e, enc_ldp64(25U, 26U, 31U, 64));
    emit32(e, enc_ldp64(29U, 30U, 31U, 0));
    emit32(e, enc_add_imm(31U, 31U, 80U));
    emit32(e, 0xD65F03C0U); /* RET */
}

static void
emit_arm64_syscall(arm64_emit_t* e, bool emit_el0_svc, uint64_t sysno, uint8_t argc, const nir_inst_t* in) {
    if (emit_el0_svc) {
        if (argc >= 1U) {
            emit_load_ssa(e, 0U, in->src0);
        }
        if (argc >= 2U) {
            emit_load_ssa(e, 1U, in->src1);
        }
        if (argc >= 3U) {
            emit_load_ssa(e, 2U, in->src2);
        }
        emit_mov_imm64(e, 8U, sysno);
        emit32(e, 0xD4000001U); /* svc #0 */
        emit_store_ssa(e, in->dst, 0U);
        return;
    }
#ifndef NOMOS_FREESTANDING
    emit_mov_imm64(e, 0U, sysno);
    if (argc >= 1U) {
        emit_load_ssa(e, 1U, in->src0);
    } else {
        emit_mov_imm64(e, 1U, 0ULL);
    }
    if (argc >= 2U) {
        emit_load_ssa(e, 2U, in->src1);
    } else {
        emit_mov_imm64(e, 2U, 0ULL);
    }
    if (argc >= 3U) {
        emit_load_ssa(e, 3U, in->src2);
    } else {
        emit_mov_imm64(e, 3U, 0ULL);
    }
    typedef uint64_t (*host_gate_t)(uint64_t, uint64_t, uint64_t, uint64_t);
    host_gate_t    gate    = nomos_aot_dispatch_host_syscall;
    uintptr_t      fn_addr = 0U;
    const uint8_t* gbytes  = (const uint8_t*)(const void*)&gate;
    uint8_t*       abytes  = (uint8_t*)(void*)&fn_addr;
    for (size_t i = 0U; i < sizeof(fn_addr); ++i) {
        abytes[i] = gbytes[i];
    }
    emit_mov_imm64(e, 9U, (uint64_t)fn_addr);
    emit32(e, 0xD63F0120U); /* blr x9 */
    emit_store_ssa(e, in->dst, 0U);
#endif
}

static nomos_aot_status_t compile_arm64_internal(
    const nir_module_t* m, uint8_t* code_buf, size_t code_capacity, bool emit_el0_svc, size_t* code_bytes_out) {
    if (m == NULL || code_buf == NULL) {
        return NOMOS_AOT_ERR_NULL;
    }
    if (nir_verify(m, NULL) != NIR_OK) {
        return NOMOS_AOT_ERR_VERIFY;
    }

    arm64_emit_t e = {
        .words     = (uint32_t*)(void*)code_buf,
        .max_words = code_capacity / 4U,
        .count     = 0U,
        .overflow  = false,
    };

    uint32_t ssa_bytes = (((uint32_t)m->next_val_id * 8U) + 15U) & ~15U;
    if (ssa_bytes > 4080U) {
        return NOMOS_AOT_ERR_OFFSET_RANGE;
    }

    /* Function prologue: 80-byte save frame for FP/LR + x19..x26, then SSA spill region */
    emit32(&e, enc_sub_imm(31U, 31U, 80U));
    emit32(&e, enc_stp64(29U, 30U, 31U, 0));
    emit32(&e, enc_stp64(19U, 20U, 31U, 16));
    emit32(&e, enc_stp64(21U, 22U, 31U, 32));
    emit32(&e, enc_stp64(23U, 24U, 31U, 48));
    emit32(&e, enc_stp64(25U, 26U, 31U, 64));
    emit32(&e, enc_add_imm(29U, 31U, 0U)); /* mov x29, sp */
    if (ssa_bytes > 0U) {
        emit32(&e, enc_sub_imm(31U, 31U, (uint16_t)ssa_bytes));
    }

    /* Zero-initialize hardware local registers x19..x26 */
    for (uint8_t loc = 0; loc < m->local_count; ++loc) {
        emit_mov_imm64(&e, (uint8_t)(19U + loc), 0ULL);
    }

    /* Spill incoming AAPCS64 parameters x0..x7 into SSA slots 0..param_count-1 */
    for (uint8_t p = 0; p < m->param_count; ++p) {
        emit_store_ssa(&e, p, p);
    }

    size_t         block_word_starts[NIR_MAX_BLOCKS];
    branch_fixup_t fixups[NIR_MAX_INSTS * 2U];
    size_t         fixup_count = 0U;

    for (uint32_t b = 0; b < m->block_count; ++b) {
        block_word_starts[b]   = e.count;
        const nir_block_t* blk = &m->blocks[b];
        for (uint32_t idx = 0; idx < blk->inst_count; ++idx) {
            const nir_inst_t* in = &m->insts[blk->first_inst + idx];
            switch ((nir_op_t)in->op) {
            case NIR_OP_CONST_I64:
                emit_mov_imm64(&e, 9U, (uint64_t)in->imm);
                emit_store_ssa(&e, in->dst, 9U);
                break;

            case NIR_OP_ADD:
                emit_load_ssa(&e, 9U, in->src0);
                emit_load_ssa(&e, 10U, in->src1);
                emit32(&e, 0x8B0A0129U); /* ADD x9, x9, x10 */
                emit_store_ssa(&e, in->dst, 9U);
                break;

            case NIR_OP_SUB:
                emit_load_ssa(&e, 9U, in->src0);
                emit_load_ssa(&e, 10U, in->src1);
                emit32(&e, 0xCB0A0129U); /* SUB x9, x9, x10 */
                emit_store_ssa(&e, in->dst, 9U);
                break;

            case NIR_OP_MUL:
                emit_load_ssa(&e, 9U, in->src0);
                emit_load_ssa(&e, 10U, in->src1);
                emit32(&e, 0x9B0A7D29U); /* MUL x9, x9, x10 (MADD x9, x9, x10, xzr) */
                emit_store_ssa(&e, in->dst, 9U);
                break;

            case NIR_OP_UDIV:
                emit_load_ssa(&e, 9U, in->src0);
                emit_load_ssa(&e, 10U, in->src1);
                emit32(&e, 0x9ACA0929U); /* UDIV x9, x9, x10 (returns 0 on div-by-0 in ARM64!) */
                emit_store_ssa(&e, in->dst, 9U);
                break;

            case NIR_OP_AND:
                emit_load_ssa(&e, 9U, in->src0);
                emit_load_ssa(&e, 10U, in->src1);
                emit32(&e, 0x8A0A0129U); /* AND x9, x9, x10 */
                emit_store_ssa(&e, in->dst, 9U);
                break;

            case NIR_OP_OR:
                emit_load_ssa(&e, 9U, in->src0);
                emit_load_ssa(&e, 10U, in->src1);
                emit32(&e, 0xAA0A0129U); /* ORR x9, x9, x10 */
                emit_store_ssa(&e, in->dst, 9U);
                break;

            case NIR_OP_XOR:
                emit_load_ssa(&e, 9U, in->src0);
                emit_load_ssa(&e, 10U, in->src1);
                emit32(&e, 0xCA0A0129U); /* EOR x9, x9, x10 */
                emit_store_ssa(&e, in->dst, 9U);
                break;

            case NIR_OP_SHL:
                emit_load_ssa(&e, 9U, in->src0);
                emit_load_ssa(&e, 10U, in->src1);
                emit32(&e, 0x9ACA2129U); /* LSLV x9, x9, x10 */
                emit_store_ssa(&e, in->dst, 9U);
                break;

            case NIR_OP_LSR:
                emit_load_ssa(&e, 9U, in->src0);
                emit_load_ssa(&e, 10U, in->src1);
                emit32(&e, 0x9ACA2529U); /* LSRV x9, x9, x10 */
                emit_store_ssa(&e, in->dst, 9U);
                break;

            case NIR_OP_CMP_EQ:
                emit_load_ssa(&e, 9U, in->src0);
                emit_load_ssa(&e, 10U, in->src1);
                emit32(&e, 0xEB0A013FU); /* CMP x9, x10 */
                emit32(&e, 0x9A9F17E9U); /* CSET x9, EQ */
                emit_store_ssa(&e, in->dst, 9U);
                break;

            case NIR_OP_CMP_LT:
                emit_load_ssa(&e, 9U, in->src0);
                emit_load_ssa(&e, 10U, in->src1);
                emit32(&e, 0xEB0A013FU); /* CMP x9, x10 */
                emit32(&e, 0x9A9FA7E9U); /* CSET x9, LT (signed) */
                emit_store_ssa(&e, in->dst, 9U);
                break;

            case NIR_OP_CMP_GT:
                emit_load_ssa(&e, 9U, in->src0);
                emit_load_ssa(&e, 10U, in->src1);
                emit32(&e, 0xEB0A013FU); /* CMP x9, x10 */
                emit32(&e, 0x9A9FD7E9U); /* CSET x9, GT (signed) */
                emit_store_ssa(&e, in->dst, 9U);
                break;

            case NIR_OP_SELECT:
                emit_load_ssa(&e, 9U, in->src0);
                emit_load_ssa(&e, 10U, in->src1);
                emit_load_ssa(&e, 11U, in->src2);
                emit32(&e, 0xF100013FU); /* CMP x9, #0 */
                emit32(&e, 0x9A8B1149U); /* CSEL x9, x10, x11, NE */
                emit_store_ssa(&e, in->dst, 9U);
                break;

            case NIR_OP_LOCAL_GET:
                emit_store_ssa(&e, in->dst, (uint8_t)(19U + in->aux));
                break;

            case NIR_OP_LOCAL_SET:
                emit_load_ssa(&e, (uint8_t)(19U + in->aux), in->src0);
                break;

            case NIR_OP_PTR_OFFSET:
                emit_load_ssa(&e, 9U, in->src0);
                emit_load_ssa(&e, 10U, in->src1);
                emit32(&e, 0x8B0A0129U); /* ADD x9, x9, x10 */
                emit_store_ssa(&e, in->dst, 9U);
                break;

            case NIR_OP_LOAD_I64:
            case NIR_OP_LOAD_U32:
                emit_load_ssa(&e, 9U, in->src0);
                if (in->imm != 0) {
                    emit_mov_imm64(&e, 10U, (uint64_t)in->imm);
                    emit32(&e, 0x8B0A0129U); /* ADD x9, x9, x10 */
                }
                if (in->op == (uint8_t)NIR_OP_LOAD_I64) {
                    emit32(&e, enc_ldr64_uoff(9U, 9U, 0U));
                } else {
                    emit32(&e, enc_ldr32_zero(9U, 9U));
                }
                emit_store_ssa(&e, in->dst, 9U);
                break;

            case NIR_OP_STORE_I64:
            case NIR_OP_STORE_U32:
                emit_load_ssa(&e, 9U, in->src0);
                emit_load_ssa(&e, 11U, in->src1);
                if (in->imm != 0) {
                    emit_mov_imm64(&e, 10U, (uint64_t)in->imm);
                    emit32(&e, 0x8B0A0129U); /* ADD x9, x9, x10 */
                }
                if (in->op == (uint8_t)NIR_OP_STORE_I64) {
                    emit32(&e, enc_str64_uoff(11U, 9U, 0U));
                } else {
                    emit32(&e, enc_str32_zero(11U, 9U));
                }
                break;

            case NIR_OP_DRON_REL_PTR:
                /* ndron_val_t.as.ref.rel_off sits at byte offset +8 from slot address */
                emit_load_ssa(&e, 9U, in->src0);
                emit32(&e, enc_ldrsw_uoff(10U, 9U, 8U)); /* LDRSW x10, [x9, #8] */
                emit32(&e, 0x8B0A0129U);                 /* ADD x9, x9, x10 */
                emit_store_ssa(&e, in->dst, 9U);
                break;

            case NIR_OP_CAP_RIGHTS:
                /* Extract low 16-bit rights mask from 64-bit capability handle: AND x9, x9, #0xffff */
                emit_load_ssa(&e, 9U, in->src0);
                emit32(&e, 0x92403D29U); /* UBFM / AND x9, x9, #0xffff */
                emit_store_ssa(&e, in->dst, 9U);
                break;

            case NIR_OP_HW_MMIO_LOAD32:
                /* Verified driver MMIO capability: in host/emulated mode cap carries mapped MMIO base */
                emit_load_ssa(&e, 9U, in->src0);
                emit_load_ssa(&e, 10U, in->src1);
                emit32(&e, 0x8B0A0129U);
                emit32(&e, 0xD5033BBFU); /* DMB ISH hardware barrier */
                emit32(&e, enc_ldr32_zero(9U, 9U));
                emit_store_ssa(&e, in->dst, 9U);
                break;

            case NIR_OP_HW_MMIO_STORE32:
                emit_load_ssa(&e, 9U, in->src0);
                emit_load_ssa(&e, 10U, in->src1);
                emit_load_ssa(&e, 11U, in->src2);
                emit32(&e, 0x8B0A0129U);
                emit32(&e, enc_str32_zero(11U, 9U));
                emit32(&e, 0xD5033BBFU); /* DMB ISH hardware barrier */
                break;

            case NIR_OP_SYS_ARENA_CREATE:
                emit_arm64_syscall(&e, emit_el0_svc, NOMOS_SYS_ARENA_CREATE, 0U, in);
                break;

            case NIR_OP_SYS_ARENA_MAP:
                emit_arm64_syscall(&e, emit_el0_svc, NOMOS_SYS_ARENA_MAP, 2U, in);
                break;

            case NIR_OP_SYS_ARENA_SEAL:
                emit_arm64_syscall(&e, emit_el0_svc, NOMOS_SYS_ARENA_SEAL, 1U, in);
                break;

            case NIR_OP_SYS_CHAN_SEND:
                emit_arm64_syscall(&e, emit_el0_svc, NOMOS_SYS_CHAN_SEND, 3U, in);
                break;

            case NIR_OP_SYS_CHAN_RECV:
                emit_arm64_syscall(&e, emit_el0_svc, NOMOS_SYS_CHAN_RECV, 1U, in);
                break;

            case NIR_OP_BR:
                fixups[fixup_count++] =
                    (branch_fixup_t){.word_index = e.count, .target_block = in->aux, .is_cbnz_x9 = false};
                emit32(&e, 0x14000000U); /* B placeholder */
                break;

            case NIR_OP_CONDBR:
                emit_load_ssa(&e, 9U, in->src0);
                fixups[fixup_count++] =
                    (branch_fixup_t){.word_index = e.count, .target_block = in->src1, .is_cbnz_x9 = true};
                emit32(&e, 0xB5000009U); /* CBNZ x9, placeholder */
                fixups[fixup_count++] =
                    (branch_fixup_t){.word_index = e.count, .target_block = in->src2, .is_cbnz_x9 = false};
                emit32(&e, 0x14000000U); /* B placeholder */
                break;

            case NIR_OP_RET:
                if (in->aux != 0U) {
                    emit_load_ssa(&e, 0U /* x0 return */, in->src0);
                }
                emit_epilogue_and_ret(&e, ssa_bytes);
                break;

            default:
                return NOMOS_AOT_ERR_VERIFY;
            }
        }
    }

    if (e.overflow) {
        return NOMOS_AOT_ERR_BUFFER;
    }

    /* Resolve PC-relative basic block branch displacements */
    for (size_t f = 0; f < fixup_count; ++f) {
        int64_t delta_words = (int64_t)block_word_starts[fixups[f].target_block] - (int64_t)fixups[f].word_index;
        if (fixups[f].is_cbnz_x9) {
            if (delta_words < -(1 << 18) || delta_words >= (1 << 18)) {
                return NOMOS_AOT_ERR_OFFSET_RANGE;
            }
            uint32_t imm19                = (uint32_t)(delta_words & 0x7FFFF);
            e.words[fixups[f].word_index] = 0xB5000009U | (imm19 << 5U);
        } else {
            if (delta_words < -(1 << 25) || delta_words >= (1 << 25)) {
                return NOMOS_AOT_ERR_OFFSET_RANGE;
            }
            uint32_t imm26                = (uint32_t)(delta_words & 0x3FFFFFF);
            e.words[fixups[f].word_index] = 0x14000000U | imm26;
        }
    }

    if (code_bytes_out != NULL) {
        *code_bytes_out = e.count * 4U;
    }
    return NOMOS_AOT_OK;
}

nomos_aot_status_t
nomos_aot_compile_arm64_el0(const nir_module_t* m, uint8_t* code_buf, size_t code_capacity, size_t* code_bytes_out) {
    return compile_arm64_internal(m, code_buf, code_capacity, true, code_bytes_out);
}

nomos_aot_status_t
nomos_aot_compile_arm64(const nir_module_t* m, uint8_t* code_buf, size_t code_capacity, size_t* code_bytes_out) {
#ifdef NOMOS_FREESTANDING
    return compile_arm64_internal(m, code_buf, code_capacity, true, code_bytes_out);
#else
    return compile_arm64_internal(m, code_buf, code_capacity, false, code_bytes_out);
#endif
}

#ifndef NOMOS_FREESTANDING
nomos_aot_status_t nomos_aot_mint_wx_arm64(const nir_module_t* m, nomos_code_arena_t* arena_out) {
    if (m == NULL || arena_out == NULL) {
        return NOMOS_AOT_ERR_NULL;
    }
    long   page_sz  = sysconf(_SC_PAGESIZE);
    size_t alloc_sz = (page_sz > 0 && (size_t)page_sz > 16384U) ? (size_t)page_sz : 16384U;

    /* Step 1: Allocate RW- (never RWX!) */
    void* mem = mmap(NULL, alloc_sz, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
    if (mem == MAP_FAILED) {
        return NOMOS_AOT_ERR_MMAP;
    }

    size_t             code_bytes = 0U;
    nomos_aot_status_t st         = nomos_aot_compile_arm64(m, (uint8_t*)mem, alloc_sz, &code_bytes);
    if (st != NOMOS_AOT_OK) {
        munmap(mem, alloc_sz);
        return st;
    }

    /* Step 2: Transition RW- -> R-X (strict W^X enforcement) and flush icache */
    if (mprotect(mem, alloc_sz, PROT_READ | PROT_EXEC) != 0) {
        munmap(mem, alloc_sz);
        return NOMOS_AOT_ERR_MMAP;
    }
#ifdef __APPLE__
    sys_icache_invalidate(mem, code_bytes);
#else
    __builtin___clear_cache((char*)mem, (char*)mem + code_bytes);
#endif

    arena_out->rx_base      = mem;
    arena_out->mapped_bytes = alloc_sz;
    arena_out->code_bytes   = code_bytes;
    return NOMOS_AOT_OK;
}

void nomos_aot_free_code_arena(nomos_code_arena_t* arena) {
    if (arena != NULL && arena->rx_base != NULL && arena->mapped_bytes > 0U) {
        munmap(arena->rx_base, arena->mapped_bytes);
        arena->rx_base      = NULL;
        arena->mapped_bytes = 0U;
        arena->code_bytes   = 0U;
    }
}
#endif /* !NOMOS_FREESTANDING */
