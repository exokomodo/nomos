#include <nomos/aot_x86_64.h>

#ifndef NOMOS_FREESTANDING
#include <sys/mman.h>
#include <unistd.h>
#endif

typedef struct x64_emit {
    uint8_t* buf;
    size_t   cap;
    size_t   len;
    bool     overflow;
} x64_emit_t;

typedef struct x64_fixup {
    size_t   disp32_offset;
    uint16_t target_block;
} x64_fixup_t;

static void x64_b1(x64_emit_t* e, uint8_t b0) {
    if (e->len >= e->cap) {
        e->overflow = true;
        return;
    }
    e->buf[e->len++] = b0;
}

static void x64_b2(x64_emit_t* e, uint8_t b0, uint8_t b1) {
    x64_b1(e, b0);
    x64_b1(e, b1);
}

static void x64_b3(x64_emit_t* e, uint8_t b0, uint8_t b1, uint8_t b2) {
    x64_b1(e, b0);
    x64_b1(e, b1);
    x64_b1(e, b2);
}

static void x64_b4(x64_emit_t* e, uint8_t b0, uint8_t b1, uint8_t b2, uint8_t b3) {
    x64_b2(e, b0, b1);
    x64_b2(e, b2, b3);
}

static void x64_u32(x64_emit_t* e, uint32_t v) {
    x64_b1(e, (uint8_t)(v & 0xFFU));
    x64_b1(e, (uint8_t)((v >> 8U) & 0xFFU));
    x64_b1(e, (uint8_t)((v >> 16U) & 0xFFU));
    x64_b1(e, (uint8_t)((v >> 24U) & 0xFFU));
}

static void x64_u64(x64_emit_t* e, uint64_t v) {
    x64_u32(e, (uint32_t)(v & 0xFFFFFFFFULL));
    x64_u32(e, (uint32_t)(v >> 32U));
}

static void emit_load_rsp_rax(x64_emit_t* e, uint32_t byte_off) {
    x64_b4(e, 0x48U, 0x8BU, 0x84U, 0x24U);
    x64_u32(e, byte_off);
}

static void emit_load_rsp_rcx(x64_emit_t* e, uint32_t byte_off) {
    x64_b4(e, 0x48U, 0x8BU, 0x8CU, 0x24U);
    x64_u32(e, byte_off);
}

static void emit_load_rsp_rdx(x64_emit_t* e, uint32_t byte_off) {
    x64_b4(e, 0x48U, 0x8BU, 0x94U, 0x24U);
    x64_u32(e, byte_off);
}

static void emit_store_rsp_rax(x64_emit_t* e, uint32_t byte_off) {
    x64_b4(e, 0x48U, 0x89U, 0x84U, 0x24U);
    x64_u32(e, byte_off);
}

static void emit_x64_syscall(x64_emit_t* e, uint64_t sysno, uint8_t argc, const nir_inst_t* in) {
#ifdef NOMOS_FREESTANDING
    if (argc >= 1U) {
        x64_b4(e, 0x48U, 0x8BU, 0xBCU, 0x24U); /* mov rdi, [rsp + src0*8] */
        x64_u32(e, (uint32_t)in->src0 * 8U);
    }
    if (argc >= 2U) {
        x64_b4(e, 0x48U, 0x8BU, 0xB4U, 0x24U); /* mov rsi, [rsp + src1*8] */
        x64_u32(e, (uint32_t)in->src1 * 8U);
    }
    if (argc >= 3U) {
        emit_load_rsp_rdx(e, (uint32_t)in->src2 * 8U);
    }
    x64_b1(e, 0xB8U); /* mov eax, imm32 */
    x64_u32(e, (uint32_t)sysno);
    x64_b2(e, 0x0FU, 0x05U); /* syscall */
    emit_store_rsp_rax(e, (uint32_t)in->dst * 8U);
#else
    x64_b2(e, 0x48U, 0xBFU); /* movabs rdi, sysno */
    x64_u64(e, sysno);
    if (argc >= 1U) {
        x64_b4(e, 0x48U, 0x8BU, 0xB4U, 0x24U); /* mov rsi, [rsp + src0*8] */
        x64_u32(e, (uint32_t)in->src0 * 8U);
    } else {
        x64_b2(e, 0x31U, 0xF6U); /* xor esi, esi */
    }
    if (argc >= 2U) {
        emit_load_rsp_rdx(e, (uint32_t)in->src1 * 8U);
    } else {
        x64_b2(e, 0x31U, 0xD2U); /* xor edx, edx */
    }
    if (argc >= 3U) {
        emit_load_rsp_rcx(e, (uint32_t)in->src2 * 8U);
    } else {
        x64_b2(e, 0x31U, 0xC9U); /* xor ecx, ecx */
    }
    typedef uint64_t (*host_gate_t)(uint64_t, uint64_t, uint64_t, uint64_t);
    host_gate_t    gate    = nomos_aot_dispatch_host_syscall;
    uintptr_t      fn_addr = 0U;
    const uint8_t* gbytes  = (const uint8_t*)(const void*)&gate;
    uint8_t*       abytes  = (uint8_t*)(void*)&fn_addr;
    for (size_t i = 0U; i < sizeof(fn_addr); ++i) {
        abytes[i] = gbytes[i];
    }
    x64_b2(e, 0x48U, 0xB8U); /* movabs rax, fn_addr */
    x64_u64(e, (uint64_t)fn_addr);
    x64_b2(e, 0xFFU, 0xD0U); /* call rax */
    emit_store_rsp_rax(e, (uint32_t)in->dst * 8U);
#endif
}

static void emit_epilogue_ret(x64_emit_t* e, uint32_t frame_bytes) {
    /* add rsp, frame_bytes */
    x64_b3(e, 0x48U, 0x81U, 0xC4U);
    x64_u32(e, frame_bytes);
    x64_b1(e, 0x5DU); /* pop rbp */
    x64_b1(e, 0xC3U); /* ret */
}

nomos_aot_status_t
nomos_aot_compile_x86_64(const nir_module_t* m, uint8_t* code_buf, size_t code_capacity, size_t* code_bytes_out) {
    if (m == NULL || code_buf == NULL) {
        return NOMOS_AOT_ERR_NULL;
    }
    if (nir_verify(m, NULL) != NIR_OK) {
        return NOMOS_AOT_ERR_VERIFY;
    }
    if (m->param_count > 6U) {
        return NOMOS_AOT_ERR_OFFSET_RANGE;
    }

    x64_emit_t e = {.buf = code_buf, .cap = code_capacity, .len = 0U, .overflow = false};

    uint32_t ssa_bytes   = (uint32_t)m->next_val_id * 8U;
    uint32_t locals_base = ssa_bytes;
    uint32_t raw_bytes   = ssa_bytes + ((uint32_t)m->local_count * 8U);
    /* After `push rbp`, rsp is 16-byte aligned; keep `frame_bytes` a multiple of 16 */
    uint32_t frame_bytes = (raw_bytes + 15U) & ~15U;
    if (frame_bytes == 0U) {
        frame_bytes = 16U;
    }

    /* Prologue: push rbp; mov rbp, rsp; sub rsp, frame_bytes */
    x64_b1(&e, 0x55U);
    x64_b3(&e, 0x48U, 0x89U, 0xE5U);
    x64_b3(&e, 0x48U, 0x81U, 0xECU);
    x64_u32(&e, frame_bytes);

    /* Zero-initialize NIR local slots */
    if (m->local_count > 0U) {
        x64_b2(&e, 0x31U, 0xC0U); /* xor eax, eax */
        for (uint8_t loc = 0U; loc < m->local_count; ++loc) {
            emit_store_rsp_rax(&e, locals_base + (uint32_t)loc * 8U);
        }
    }

    /* Spill System V AMD64 incoming register args (rdi, rsi, rdx, rcx, r8, r9) to SSA 0..5 */
    static const uint8_t PARAM_REX[6]   = {0x48U, 0x48U, 0x48U, 0x48U, 0x4CU, 0x4CU};
    static const uint8_t PARAM_MODRM[6] = {0xBCU, 0xB4U, 0x94U, 0x8CU, 0x84U, 0x8CU};
    for (uint8_t p = 0U; p < m->param_count; ++p) {
        x64_b4(&e, PARAM_REX[p], 0x89U, PARAM_MODRM[p], 0x24U);
        x64_u32(&e, (uint32_t)p * 8U);
    }

    size_t      block_starts[NIR_MAX_BLOCKS];
    x64_fixup_t fixups[NIR_MAX_INSTS * 2U];
    size_t      fixup_count = 0U;

    for (uint32_t b = 0U; b < m->block_count; ++b) {
        block_starts[b]        = e.len;
        const nir_block_t* blk = &m->blocks[b];
        for (uint32_t idx = 0U; idx < blk->inst_count; ++idx) {
            const nir_inst_t* in = &m->insts[blk->first_inst + idx];
            switch ((nir_op_t)in->op) {
            case NIR_OP_CONST_I64:
                x64_b2(&e, 0x48U, 0xB8U); /* movabs rax, imm64 */
                x64_u64(&e, (uint64_t)in->imm);
                emit_store_rsp_rax(&e, (uint32_t)in->dst * 8U);
                break;

            case NIR_OP_ADD:
                emit_load_rsp_rax(&e, (uint32_t)in->src0 * 8U);
                emit_load_rsp_rcx(&e, (uint32_t)in->src1 * 8U);
                x64_b3(&e, 0x48U, 0x01U, 0xC8U); /* add rax, rcx */
                emit_store_rsp_rax(&e, (uint32_t)in->dst * 8U);
                break;

            case NIR_OP_SUB:
                emit_load_rsp_rax(&e, (uint32_t)in->src0 * 8U);
                emit_load_rsp_rcx(&e, (uint32_t)in->src1 * 8U);
                x64_b3(&e, 0x48U, 0x29U, 0xC8U); /* sub rax, rcx */
                emit_store_rsp_rax(&e, (uint32_t)in->dst * 8U);
                break;

            case NIR_OP_MUL:
                emit_load_rsp_rax(&e, (uint32_t)in->src0 * 8U);
                emit_load_rsp_rcx(&e, (uint32_t)in->src1 * 8U);
                x64_b4(&e, 0x48U, 0x0FU, 0xAFU, 0xC1U); /* imul rax, rcx */
                emit_store_rsp_rax(&e, (uint32_t)in->dst * 8U);
                break;

            case NIR_OP_UDIV:
                emit_load_rsp_rax(&e, (uint32_t)in->src0 * 8U);
                emit_load_rsp_rcx(&e, (uint32_t)in->src1 * 8U);
                x64_b3(&e, 0x48U, 0x85U, 0xC9U); /* test rcx, rcx */
                x64_b2(&e, 0x74U, 0x07U);        /* jz +7 (div-by-zero safe -> 0) */
                x64_b2(&e, 0x31U, 0xD2U);        /* xor edx, edx */
                x64_b3(&e, 0x48U, 0xF7U, 0xF1U); /* div rcx */
                x64_b2(&e, 0xEBU, 0x02U);        /* jmp +2 */
                x64_b2(&e, 0x31U, 0xC0U);        /* xor eax, eax */
                emit_store_rsp_rax(&e, (uint32_t)in->dst * 8U);
                break;

            case NIR_OP_AND:
                emit_load_rsp_rax(&e, (uint32_t)in->src0 * 8U);
                emit_load_rsp_rcx(&e, (uint32_t)in->src1 * 8U);
                x64_b3(&e, 0x48U, 0x21U, 0xC8U);
                emit_store_rsp_rax(&e, (uint32_t)in->dst * 8U);
                break;

            case NIR_OP_OR:
                emit_load_rsp_rax(&e, (uint32_t)in->src0 * 8U);
                emit_load_rsp_rcx(&e, (uint32_t)in->src1 * 8U);
                x64_b3(&e, 0x48U, 0x09U, 0xC8U);
                emit_store_rsp_rax(&e, (uint32_t)in->dst * 8U);
                break;

            case NIR_OP_XOR:
                emit_load_rsp_rax(&e, (uint32_t)in->src0 * 8U);
                emit_load_rsp_rcx(&e, (uint32_t)in->src1 * 8U);
                x64_b3(&e, 0x48U, 0x31U, 0xC8U);
                emit_store_rsp_rax(&e, (uint32_t)in->dst * 8U);
                break;

            case NIR_OP_SHL:
                emit_load_rsp_rax(&e, (uint32_t)in->src0 * 8U);
                emit_load_rsp_rcx(&e, (uint32_t)in->src1 * 8U);
                x64_b3(&e, 0x48U, 0xD3U, 0xE0U); /* shl rax, cl */
                emit_store_rsp_rax(&e, (uint32_t)in->dst * 8U);
                break;

            case NIR_OP_LSR:
                emit_load_rsp_rax(&e, (uint32_t)in->src0 * 8U);
                emit_load_rsp_rcx(&e, (uint32_t)in->src1 * 8U);
                x64_b3(&e, 0x48U, 0xD3U, 0xE8U); /* shr rax, cl */
                emit_store_rsp_rax(&e, (uint32_t)in->dst * 8U);
                break;

            case NIR_OP_CMP_EQ:
            case NIR_OP_CMP_LT:
            case NIR_OP_CMP_GT: {
                uint8_t setcc =
                    (in->op == (uint8_t)NIR_OP_CMP_EQ) ? 0x94U : ((in->op == (uint8_t)NIR_OP_CMP_LT) ? 0x9CU : 0x9FU);
                emit_load_rsp_rax(&e, (uint32_t)in->src0 * 8U);
                emit_load_rsp_rcx(&e, (uint32_t)in->src1 * 8U);
                x64_b2(&e, 0x31U, 0xD2U);        /* xor edx, edx */
                x64_b3(&e, 0x48U, 0x39U, 0xC8U); /* cmp rax, rcx */
                x64_b3(&e, 0x0FU, setcc, 0xC2U); /* setcc dl */
                x64_b3(&e, 0x48U, 0x89U, 0xD0U); /* mov rax, rdx */
                emit_store_rsp_rax(&e, (uint32_t)in->dst * 8U);
                break;
            }

            case NIR_OP_SELECT:
                emit_load_rsp_rdx(&e, (uint32_t)in->src0 * 8U);
                emit_load_rsp_rcx(&e, (uint32_t)in->src1 * 8U);
                emit_load_rsp_rax(&e, (uint32_t)in->src2 * 8U);
                x64_b3(&e, 0x48U, 0x85U, 0xD2U);        /* test rdx, rdx */
                x64_b4(&e, 0x48U, 0x0FU, 0x45U, 0xC1U); /* cmovne rax, rcx */
                emit_store_rsp_rax(&e, (uint32_t)in->dst * 8U);
                break;

            case NIR_OP_LOCAL_GET:
                emit_load_rsp_rax(&e, locals_base + (uint32_t)in->aux * 8U);
                emit_store_rsp_rax(&e, (uint32_t)in->dst * 8U);
                break;

            case NIR_OP_LOCAL_SET:
                emit_load_rsp_rax(&e, (uint32_t)in->src0 * 8U);
                emit_store_rsp_rax(&e, locals_base + (uint32_t)in->aux * 8U);
                break;

            case NIR_OP_PTR_OFFSET:
                emit_load_rsp_rax(&e, (uint32_t)in->src0 * 8U);
                emit_load_rsp_rcx(&e, (uint32_t)in->src1 * 8U);
                x64_b3(&e, 0x48U, 0x01U, 0xC8U);
                emit_store_rsp_rax(&e, (uint32_t)in->dst * 8U);
                break;

            case NIR_OP_LOAD_I64:
            case NIR_OP_LOAD_U32:
                emit_load_rsp_rax(&e, (uint32_t)in->src0 * 8U);
                if (in->imm != 0) {
                    x64_b2(&e, 0x48U, 0xBAU); /* movabs rdx, imm */
                    x64_u64(&e, (uint64_t)in->imm);
                    x64_b3(&e, 0x48U, 0x01U, 0xD0U); /* add rax, rdx */
                }
                if (in->op == (uint8_t)NIR_OP_LOAD_I64) {
                    x64_b3(&e, 0x48U, 0x8BU, 0x00U); /* mov rax, [rax] */
                } else {
                    x64_b2(&e, 0x8BU, 0x00U); /* mov eax, [rax] */
                }
                emit_store_rsp_rax(&e, (uint32_t)in->dst * 8U);
                break;

            case NIR_OP_STORE_I64:
            case NIR_OP_STORE_U32:
                emit_load_rsp_rax(&e, (uint32_t)in->src0 * 8U);
                emit_load_rsp_rcx(&e, (uint32_t)in->src1 * 8U);
                if (in->imm != 0) {
                    x64_b2(&e, 0x48U, 0xBAU);
                    x64_u64(&e, (uint64_t)in->imm);
                    x64_b3(&e, 0x48U, 0x01U, 0xD0U);
                }
                if (in->op == (uint8_t)NIR_OP_STORE_I64) {
                    x64_b3(&e, 0x48U, 0x89U, 0x08U); /* mov [rax], rcx */
                } else {
                    x64_b2(&e, 0x89U, 0x08U); /* mov [rax], ecx */
                }
                break;

            case NIR_OP_DRON_REL_PTR:
                /* 2-instruction x86_64 zero-parse DRON v2 slot-relative offset resolution! */
                emit_load_rsp_rax(&e, (uint32_t)in->src0 * 8U);
                x64_b4(&e, 0x48U, 0x63U, 0x48U, 0x08U); /* movsxd rcx, dword ptr [rax + 8] */
                x64_b3(&e, 0x48U, 0x01U, 0xC8U);        /* add rax, rcx */
                emit_store_rsp_rax(&e, (uint32_t)in->dst * 8U);
                break;

            case NIR_OP_CAP_RIGHTS:
                emit_load_rsp_rax(&e, (uint32_t)in->src0 * 8U);
                x64_b3(&e, 0x0FU, 0xB7U, 0xC0U); /* movzx eax, ax */
                emit_store_rsp_rax(&e, (uint32_t)in->dst * 8U);
                break;

            case NIR_OP_HW_MMIO_LOAD32:
                emit_load_rsp_rax(&e, (uint32_t)in->src0 * 8U);
                emit_load_rsp_rcx(&e, (uint32_t)in->src1 * 8U);
                x64_b3(&e, 0x48U, 0x01U, 0xC8U); /* add rax, rcx */
                x64_b3(&e, 0x0FU, 0xAEU, 0xF0U); /* mfence */
                x64_b2(&e, 0x8BU, 0x00U);        /* mov eax, [rax] */
                emit_store_rsp_rax(&e, (uint32_t)in->dst * 8U);
                break;

            case NIR_OP_HW_MMIO_STORE32:
                emit_load_rsp_rax(&e, (uint32_t)in->src0 * 8U);
                emit_load_rsp_rcx(&e, (uint32_t)in->src1 * 8U);
                emit_load_rsp_rdx(&e, (uint32_t)in->src2 * 8U);
                x64_b3(&e, 0x48U, 0x01U, 0xC8U); /* add rax, rcx */
                x64_b2(&e, 0x89U, 0x10U);        /* mov [rax], edx */
                x64_b3(&e, 0x0FU, 0xAEU, 0xF0U); /* mfence */
                break;

            case NIR_OP_SYS_ARENA_CREATE:
                emit_x64_syscall(&e, NOMOS_SYS_ARENA_CREATE, 0U, in);
                break;

            case NIR_OP_SYS_ARENA_MAP:
                emit_x64_syscall(&e, NOMOS_SYS_ARENA_MAP, 2U, in);
                break;

            case NIR_OP_SYS_ARENA_SEAL:
                emit_x64_syscall(&e, NOMOS_SYS_ARENA_SEAL, 1U, in);
                break;

            case NIR_OP_SYS_CHAN_SEND:
                emit_x64_syscall(&e, NOMOS_SYS_CHAN_SEND, 3U, in);
                break;

            case NIR_OP_SYS_CHAN_RECV:
                emit_x64_syscall(&e, NOMOS_SYS_CHAN_RECV, 1U, in);
                break;

            case NIR_OP_BR:
                x64_b1(&e, 0xE9U); /* jmp rel32 */
                fixups[fixup_count++] = (x64_fixup_t){.disp32_offset = e.len, .target_block = in->aux};
                x64_u32(&e, 0U);
                break;

            case NIR_OP_CONDBR:
                emit_load_rsp_rax(&e, (uint32_t)in->src0 * 8U);
                x64_b3(&e, 0x48U, 0x85U, 0xC0U); /* test rax, rax */
                x64_b2(&e, 0x0FU, 0x85U);        /* jnz rel32 */
                fixups[fixup_count++] = (x64_fixup_t){.disp32_offset = e.len, .target_block = in->src1};
                x64_u32(&e, 0U);
                x64_b1(&e, 0xE9U); /* jmp rel32 */
                fixups[fixup_count++] = (x64_fixup_t){.disp32_offset = e.len, .target_block = in->src2};
                x64_u32(&e, 0U);
                break;

            case NIR_OP_RET:
                if (in->aux != 0U) {
                    emit_load_rsp_rax(&e, (uint32_t)in->src0 * 8U);
                }
                emit_epilogue_ret(&e, frame_bytes);
                break;

            default:
                return NOMOS_AOT_ERR_VERIFY;
            }
        }
    }

    if (e.overflow) {
        return NOMOS_AOT_ERR_BUFFER;
    }

    for (size_t f = 0U; f < fixup_count; ++f) {
        size_t   patch_off    = fixups[f].disp32_offset;
        int64_t  rel          = (int64_t)block_starts[fixups[f].target_block] - (int64_t)(patch_off + 4U);
        uint32_t u            = (uint32_t)rel;
        e.buf[patch_off + 0U] = (uint8_t)(u & 0xFFU);
        e.buf[patch_off + 1U] = (uint8_t)((u >> 8U) & 0xFFU);
        e.buf[patch_off + 2U] = (uint8_t)((u >> 16U) & 0xFFU);
        e.buf[patch_off + 3U] = (uint8_t)((u >> 24U) & 0xFFU);
    }

    if (code_bytes_out != NULL) {
        *code_bytes_out = e.len;
    }
    return NOMOS_AOT_OK;
}

#ifndef NOMOS_FREESTANDING
nomos_aot_status_t nomos_aot_mint_wx_x86_64(const nir_module_t* m, nomos_code_arena_t* arena_out) {
    if (m == NULL || arena_out == NULL) {
        return NOMOS_AOT_ERR_NULL;
    }
    long   page_sz  = sysconf(_SC_PAGESIZE);
    size_t alloc_sz = (page_sz > 0 && (size_t)page_sz > 16384U) ? (size_t)page_sz : 16384U;

    void* mem = mmap(NULL, alloc_sz, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0);
    if (mem == MAP_FAILED) {
        return NOMOS_AOT_ERR_MMAP;
    }

    size_t             code_bytes = 0U;
    nomos_aot_status_t st         = nomos_aot_compile_x86_64(m, (uint8_t*)mem, alloc_sz, &code_bytes);
    if (st != NOMOS_AOT_OK) {
        munmap(mem, alloc_sz);
        return st;
    }

    if (mprotect(mem, alloc_sz, PROT_READ | PROT_EXEC) != 0) {
        munmap(mem, alloc_sz);
        return NOMOS_AOT_ERR_MMAP;
    }

    arena_out->rx_base      = mem;
    arena_out->mapped_bytes = alloc_sz;
    arena_out->code_bytes   = code_bytes;
    return NOMOS_AOT_OK;
}

nomos_aot_status_t nomos_aot_mint_wx_host(const nir_module_t* m, nomos_code_arena_t* arena_out) {
#if defined(__aarch64__)
    return nomos_aot_mint_wx_arm64(m, arena_out);
#elif defined(__x86_64__)
    return nomos_aot_mint_wx_x86_64(m, arena_out);
#else
    (void)m;
    (void)arena_out;
    return NOMOS_AOT_ERR_MMAP;
#endif
}
#endif /* !NOMOS_FREESTANDING */
