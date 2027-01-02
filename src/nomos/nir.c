#include <nomos/nir.h>

static void nir_zero(void* dst, size_t n) {
    uint8_t* p = (uint8_t*)dst;
    for (size_t i = 0; i < n; ++i) {
        p[i] = 0;
    }
}

static void nir_copy(void* dst, const void* src, size_t n) {
    uint8_t*       d = (uint8_t*)dst;
    const uint8_t* s = (const uint8_t*)src;
    for (size_t i = 0; i < n; ++i) {
        d[i] = s[i];
    }
}

void nir_module_init(
    nir_module_t* m, uint32_t flags, nir_type_t ret_type, uint8_t param_count, const nir_type_t* param_types) {
    if (m == NULL) {
        return;
    }
    nir_zero(m, sizeof(*m));
    m->flags    = flags;
    m->ret_type = (uint8_t)ret_type;
    if (param_count > NIR_MAX_PARAMS) {
        param_count = NIR_MAX_PARAMS;
    }
    m->param_count = param_count;
    for (uint8_t i = 0; i < param_count; ++i) {
        m->param_types[i] = (uint8_t)(param_types != NULL ? param_types[i] : NIR_TY_I64);
    }
    m->next_val_id = param_count;
}

nir_status_t nir_decl_local(nir_module_t* m, nir_type_t type, uint16_t* local_id_out) {
    if (m == NULL || local_id_out == NULL) {
        return NIR_ERR_NULL;
    }
    if (type == NIR_TY_VOID) {
        return NIR_ERR_TYPE_MISMATCH;
    }
    if (m->local_count >= NIR_MAX_LOCALS) {
        return NIR_ERR_LIMIT;
    }
    uint16_t id        = m->local_count++;
    m->local_types[id] = (uint8_t)type;
    *local_id_out      = id;
    return NIR_OK;
}

nir_status_t nir_add_block(nir_module_t* m, uint16_t* block_id_out) {
    if (m == NULL || block_id_out == NULL) {
        return NIR_ERR_NULL;
    }
    if (m->block_count >= NIR_MAX_BLOCKS) {
        return NIR_ERR_LIMIT;
    }
    uint16_t id              = (uint16_t)m->block_count++;
    m->blocks[id].first_inst = m->inst_count;
    m->blocks[id].inst_count = 0U;
    m->current_block         = id;
    *block_id_out            = id;
    return NIR_OK;
}

nir_status_t nir_use_block(nir_module_t* m, uint16_t block_id) {
    if (m == NULL) {
        return NIR_ERR_NULL;
    }
    if (block_id >= m->block_count) {
        return NIR_ERR_BAD_CFG;
    }
    /* Blocks are emitted sequentially in linear SSA order */
    if (m->blocks[block_id].inst_count == 0U) {
        m->blocks[block_id].first_inst = m->inst_count;
    } else if (m->blocks[block_id].first_inst + m->blocks[block_id].inst_count != m->inst_count) {
        return NIR_ERR_BAD_CFG;
    }
    m->current_block = block_id;
    return NIR_OK;
}

static nir_status_t push_inst(nir_module_t* m, nir_inst_t inst, bool has_val, uint16_t* val_out) {
    if (m == NULL || (has_val && val_out == NULL)) {
        return NIR_ERR_NULL;
    }
    if (m->block_count == 0U) {
        return NIR_ERR_BAD_CFG;
    }
    nir_block_t* blk = &m->blocks[m->current_block];
    if (blk->inst_count > 0U && blk->first_inst + blk->inst_count != m->inst_count) {
        return NIR_ERR_BAD_CFG;
    }
    if (blk->inst_count == 0U) {
        blk->first_inst = m->inst_count;
    }
    if (m->inst_count >= NIR_MAX_INSTS || (has_val && m->next_val_id >= NIR_MAX_VALUES)) {
        return NIR_ERR_LIMIT;
    }
    if (has_val) {
        inst.dst = m->next_val_id++;
        *val_out = inst.dst;
    } else {
        inst.dst = 0xFFFFU;
    }
    m->insts[m->inst_count++] = inst;
    blk->inst_count++;
    return NIR_OK;
}

nir_status_t nir_emit_const_i64(nir_module_t* m, int64_t imm, uint16_t* val_out) {
    nir_inst_t inst = {.op = (uint8_t)NIR_OP_CONST_I64, .type = (uint8_t)NIR_TY_I64, .imm = imm};
    return push_inst(m, inst, true, val_out);
}

nir_status_t nir_emit_binop(nir_module_t* m, nir_op_t op, uint16_t lhs, uint16_t rhs, uint16_t* val_out) {
    nir_inst_t inst = {.op = (uint8_t)op, .type = (uint8_t)NIR_TY_I64, .src0 = lhs, .src1 = rhs};
    return push_inst(m, inst, true, val_out);
}

nir_status_t nir_emit_select(
    nir_module_t* m, nir_type_t type, uint16_t cond, uint16_t v_true, uint16_t v_false, uint16_t* val_out) {
    nir_inst_t inst = {
        .op   = (uint8_t)NIR_OP_SELECT,
        .type = (uint8_t)type,
        .src0 = cond,
        .src1 = v_true,
        .src2 = v_false,
    };
    return push_inst(m, inst, true, val_out);
}

nir_status_t nir_emit_local_get(nir_module_t* m, nir_type_t type, uint16_t local_id, uint16_t* val_out) {
    nir_inst_t inst = {.op = (uint8_t)NIR_OP_LOCAL_GET, .type = (uint8_t)type, .aux = local_id};
    return push_inst(m, inst, true, val_out);
}

nir_status_t nir_emit_local_set(nir_module_t* m, uint16_t local_id, uint16_t src_val) {
    nir_inst_t inst = {
        .op   = (uint8_t)NIR_OP_LOCAL_SET,
        .type = (uint8_t)NIR_TY_VOID,
        .src0 = src_val,
        .aux  = local_id,
    };
    return push_inst(m, inst, false, NULL);
}

nir_status_t nir_emit_ptr_offset(nir_module_t* m, uint16_t base_ptr, uint16_t byte_off_i64, uint16_t* ptr_out) {
    nir_inst_t inst = {
        .op   = (uint8_t)NIR_OP_PTR_OFFSET,
        .type = (uint8_t)NIR_TY_PTR,
        .src0 = base_ptr,
        .src1 = byte_off_i64,
    };
    return push_inst(m, inst, true, ptr_out);
}

nir_status_t
nir_emit_load(nir_module_t* m, nir_op_t load_op, uint16_t ptr_val, int32_t imm_offset, uint16_t* val_out) {
    nir_inst_t inst = {
        .op   = (uint8_t)load_op,
        .type = (uint8_t)NIR_TY_I64,
        .src0 = ptr_val,
        .imm  = imm_offset,
    };
    return push_inst(m, inst, true, val_out);
}

nir_status_t
nir_emit_store(nir_module_t* m, nir_op_t store_op, uint16_t ptr_val, uint16_t src_val, int32_t imm_offset) {
    nir_inst_t inst = {
        .op   = (uint8_t)store_op,
        .type = (uint8_t)NIR_TY_VOID,
        .src0 = ptr_val,
        .src1 = src_val,
        .imm  = imm_offset,
    };
    return push_inst(m, inst, false, NULL);
}

nir_status_t nir_emit_dron_rel_ptr(nir_module_t* m, uint16_t slot_ptr, uint16_t* ptr_out) {
    nir_inst_t inst = {
        .op   = (uint8_t)NIR_OP_DRON_REL_PTR,
        .type = (uint8_t)NIR_TY_PTR,
        .src0 = slot_ptr,
    };
    return push_inst(m, inst, true, ptr_out);
}

nir_status_t nir_emit_cap_rights(nir_module_t* m, uint16_t cap_val, uint16_t* rights_out) {
    nir_inst_t inst = {
        .op   = (uint8_t)NIR_OP_CAP_RIGHTS,
        .type = (uint8_t)NIR_TY_I64,
        .src0 = cap_val,
    };
    return push_inst(m, inst, true, rights_out);
}

nir_status_t nir_emit_hw_mmio_load32(nir_module_t* m, uint16_t hw_cap_val, uint16_t reg_off_val, uint16_t* val_out) {
    nir_inst_t inst = {
        .op   = (uint8_t)NIR_OP_HW_MMIO_LOAD32,
        .type = (uint8_t)NIR_TY_I64,
        .src0 = hw_cap_val,
        .src1 = reg_off_val,
    };
    return push_inst(m, inst, true, val_out);
}

nir_status_t nir_emit_hw_mmio_store32(nir_module_t* m, uint16_t hw_cap_val, uint16_t reg_off_val, uint16_t val) {
    nir_inst_t inst = {
        .op   = (uint8_t)NIR_OP_HW_MMIO_STORE32,
        .type = (uint8_t)NIR_TY_VOID,
        .src0 = hw_cap_val,
        .src1 = reg_off_val,
        .src2 = val,
    };
    return push_inst(m, inst, false, NULL);
}

nir_status_t nir_emit_sys_arena_create(nir_module_t* m, uint16_t* cap_out) {
    nir_inst_t inst = {.op = (uint8_t)NIR_OP_SYS_ARENA_CREATE, .type = (uint8_t)NIR_TY_CAP};
    return push_inst(m, inst, true, cap_out);
}

nir_status_t nir_emit_sys_arena_map(nir_module_t* m, uint16_t arena_cap, uint16_t writable_i64, uint16_t* ptr_out) {
    nir_inst_t inst = {
        .op   = (uint8_t)NIR_OP_SYS_ARENA_MAP,
        .type = (uint8_t)NIR_TY_PTR,
        .src0 = arena_cap,
        .src1 = writable_i64,
    };
    return push_inst(m, inst, true, ptr_out);
}

nir_status_t nir_emit_sys_arena_seal(nir_module_t* m, uint16_t arena_cap, uint16_t* ro_cap_out) {
    nir_inst_t inst = {
        .op   = (uint8_t)NIR_OP_SYS_ARENA_SEAL,
        .type = (uint8_t)NIR_TY_CAP,
        .src0 = arena_cap,
    };
    return push_inst(m, inst, true, ro_cap_out);
}

nir_status_t nir_emit_sys_chan_send(
    nir_module_t* m, uint16_t ep_cap, uint16_t arena_cap, uint16_t xfer_mode_i64, uint16_t* status_out) {
    nir_inst_t inst = {
        .op   = (uint8_t)NIR_OP_SYS_CHAN_SEND,
        .type = (uint8_t)NIR_TY_I64,
        .src0 = ep_cap,
        .src1 = arena_cap,
        .src2 = xfer_mode_i64,
    };
    return push_inst(m, inst, true, status_out);
}

nir_status_t nir_emit_sys_chan_recv(nir_module_t* m, uint16_t ep_cap, uint16_t* arena_cap_out) {
    nir_inst_t inst = {
        .op   = (uint8_t)NIR_OP_SYS_CHAN_RECV,
        .type = (uint8_t)NIR_TY_CAP,
        .src0 = ep_cap,
    };
    return push_inst(m, inst, true, arena_cap_out);
}

nir_status_t nir_emit_br(nir_module_t* m, uint16_t target_block) {
    nir_inst_t inst = {.op = (uint8_t)NIR_OP_BR, .type = (uint8_t)NIR_TY_VOID, .aux = target_block};
    return push_inst(m, inst, false, NULL);
}

nir_status_t nir_emit_condbr(nir_module_t* m, uint16_t cond_val, uint16_t true_block, uint16_t false_block) {
    nir_inst_t inst = {
        .op   = (uint8_t)NIR_OP_CONDBR,
        .type = (uint8_t)NIR_TY_VOID,
        .src0 = cond_val,
        .src1 = true_block,
        .src2 = false_block,
    };
    return push_inst(m, inst, false, NULL);
}

nir_status_t nir_emit_ret(nir_module_t* m, uint16_t ret_val) {
    nir_inst_t inst = {.op = (uint8_t)NIR_OP_RET, .type = (uint8_t)NIR_TY_VOID, .src0 = ret_val, .aux = 1U};
    return push_inst(m, inst, false, NULL);
}

nir_status_t nir_emit_ret_void(nir_module_t* m) {
    nir_inst_t inst = {.op = (uint8_t)NIR_OP_RET, .type = (uint8_t)NIR_TY_VOID, .aux = 0U};
    return push_inst(m, inst, false, NULL);
}

static bool is_terminator(uint8_t op) {
    return op == (uint8_t)NIR_OP_BR || op == (uint8_t)NIR_OP_CONDBR || op == (uint8_t)NIR_OP_RET;
}

nir_status_t nir_verify(const nir_module_t* m, uint32_t* bad_inst_index_out) {
    if (m == NULL) {
        return NIR_ERR_NULL;
    }
    if (m->block_count == 0U || m->block_count > NIR_MAX_BLOCKS || m->inst_count == 0U ||
        m->inst_count > NIR_MAX_INSTS || m->param_count > NIR_MAX_PARAMS || m->local_count > NIR_MAX_LOCALS) {
        return NIR_ERR_BAD_CFG;
    }

    uint8_t val_types[NIR_MAX_VALUES];
    bool    val_defined[NIR_MAX_VALUES];
    nir_zero(val_types, sizeof(val_types));
    nir_zero(val_defined, sizeof(val_defined));

    for (uint8_t i = 0; i < m->param_count; ++i) {
        if (m->param_types[i] == (uint8_t)NIR_TY_VOID || m->param_types[i] > (uint8_t)NIR_TY_CAP) {
            return NIR_ERR_TYPE_MISMATCH;
        }
        val_types[i]   = m->param_types[i];
        val_defined[i] = true;
    }
    for (uint8_t i = 0; i < m->local_count; ++i) {
        if (m->local_types[i] == (uint8_t)NIR_TY_VOID || m->local_types[i] > (uint8_t)NIR_TY_CAP) {
            return NIR_ERR_TYPE_MISMATCH;
        }
    }

    /* Validate basic block partition and terminator placement */
    uint32_t cursor = 0U;
    for (uint32_t b = 0; b < m->block_count; ++b) {
        const nir_block_t* blk = &m->blocks[b];
        if (blk->first_inst != cursor || blk->inst_count == 0U || blk->first_inst + blk->inst_count > m->inst_count) {
            return NIR_ERR_BAD_CFG;
        }
        for (uint32_t j = 0; j + 1U < blk->inst_count; ++j) {
            if (is_terminator(m->insts[blk->first_inst + j].op)) {
                if (bad_inst_index_out != NULL) {
                    *bad_inst_index_out = blk->first_inst + j;
                }
                return NIR_ERR_BAD_CFG;
            }
        }
        if (!is_terminator(m->insts[blk->first_inst + blk->inst_count - 1U].op)) {
            if (bad_inst_index_out != NULL) {
                *bad_inst_index_out = blk->first_inst + blk->inst_count - 1U;
            }
            return NIR_ERR_BAD_CFG;
        }
        cursor += blk->inst_count;
    }
    if (cursor != m->inst_count) {
        return NIR_ERR_BAD_CFG;
    }

    uint16_t expected_dst = m->param_count;
    for (uint32_t i = 0; i < m->inst_count; ++i) {
        const nir_inst_t* in  = &m->insts[i];
        nir_status_t      err = NIR_OK;

#define FAIL(code)                      \
    do {                                \
        if (bad_inst_index_out != NULL) \
            *bad_inst_index_out = i;    \
        return (code);                  \
    } while (0)

#define REQUIRE_VAL(v, expected_ty)                                          \
    do {                                                                     \
        if ((v) >= NIR_MAX_VALUES || !val_defined[(v)])                      \
            FAIL(NIR_ERR_SSA_UNDEF);                                         \
        if (val_types[(v)] != (uint8_t)(expected_ty)) {                      \
            if ((expected_ty) == NIR_TY_CAP || val_types[(v)] == NIR_TY_CAP) \
                FAIL(NIR_ERR_CAP_FORGERY);                                   \
            FAIL(NIR_ERR_TYPE_MISMATCH);                                     \
        }                                                                    \
    } while (0)

        switch ((nir_op_t)in->op) {
        case NIR_OP_CONST_I64:
            if (in->type == (uint8_t)NIR_TY_CAP) {
                FAIL(NIR_ERR_CAP_FORGERY);
            }
            if (in->type != (uint8_t)NIR_TY_I64) {
                FAIL(NIR_ERR_TYPE_MISMATCH);
            }
            break;

        case NIR_OP_ADD:
        case NIR_OP_SUB:
        case NIR_OP_MUL:
        case NIR_OP_UDIV:
        case NIR_OP_AND:
        case NIR_OP_OR:
        case NIR_OP_XOR:
        case NIR_OP_SHL:
        case NIR_OP_LSR:
        case NIR_OP_CMP_EQ:
        case NIR_OP_CMP_LT:
        case NIR_OP_CMP_GT:
            if (in->type == (uint8_t)NIR_TY_CAP) {
                FAIL(NIR_ERR_CAP_FORGERY);
            }
            if (in->type != (uint8_t)NIR_TY_I64) {
                FAIL(NIR_ERR_TYPE_MISMATCH);
            }
            REQUIRE_VAL(in->src0, NIR_TY_I64);
            REQUIRE_VAL(in->src1, NIR_TY_I64);
            break;

        case NIR_OP_SELECT:
            if (in->type == (uint8_t)NIR_TY_VOID || in->type > (uint8_t)NIR_TY_CAP) {
                FAIL(NIR_ERR_TYPE_MISMATCH);
            }
            REQUIRE_VAL(in->src0, NIR_TY_I64);
            REQUIRE_VAL(in->src1, (nir_type_t)in->type);
            REQUIRE_VAL(in->src2, (nir_type_t)in->type);
            break;

        case NIR_OP_LOCAL_GET:
            if (in->aux >= m->local_count) {
                FAIL(NIR_ERR_LIMIT);
            }
            if (in->type != m->local_types[in->aux]) {
                if (in->type == (uint8_t)NIR_TY_CAP || m->local_types[in->aux] == (uint8_t)NIR_TY_CAP) {
                    FAIL(NIR_ERR_CAP_FORGERY);
                }
                FAIL(NIR_ERR_TYPE_MISMATCH);
            }
            break;

        case NIR_OP_LOCAL_SET:
            if (in->type != (uint8_t)NIR_TY_VOID) {
                FAIL(NIR_ERR_TYPE_MISMATCH);
            }
            if (in->aux >= m->local_count) {
                FAIL(NIR_ERR_LIMIT);
            }
            REQUIRE_VAL(in->src0, (nir_type_t)m->local_types[in->aux]);
            break;

        case NIR_OP_PTR_OFFSET:
            if (in->type != (uint8_t)NIR_TY_PTR) {
                FAIL(NIR_ERR_TYPE_MISMATCH);
            }
            REQUIRE_VAL(in->src0, NIR_TY_PTR);
            REQUIRE_VAL(in->src1, NIR_TY_I64);
            break;

        case NIR_OP_LOAD_I64:
        case NIR_OP_LOAD_U32:
            if (in->type == (uint8_t)NIR_TY_CAP) {
                FAIL(NIR_ERR_CAP_FORGERY);
            }
            if (in->type != (uint8_t)NIR_TY_I64) {
                FAIL(NIR_ERR_TYPE_MISMATCH);
            }
            REQUIRE_VAL(in->src0, NIR_TY_PTR);
            break;

        case NIR_OP_STORE_I64:
        case NIR_OP_STORE_U32:
            if (in->type != (uint8_t)NIR_TY_VOID) {
                FAIL(NIR_ERR_TYPE_MISMATCH);
            }
            REQUIRE_VAL(in->src0, NIR_TY_PTR);
            REQUIRE_VAL(in->src1, NIR_TY_I64);
            break;

        case NIR_OP_DRON_REL_PTR:
            if (in->type != (uint8_t)NIR_TY_PTR) {
                FAIL(NIR_ERR_TYPE_MISMATCH);
            }
            REQUIRE_VAL(in->src0, NIR_TY_PTR);
            break;

        case NIR_OP_CAP_RIGHTS:
            if (in->type != (uint8_t)NIR_TY_I64) {
                FAIL(NIR_ERR_TYPE_MISMATCH);
            }
            REQUIRE_VAL(in->src0, NIR_TY_CAP);
            break;

        case NIR_OP_HW_MMIO_LOAD32:
            if ((m->flags & NIR_MOD_DRIVER) == 0U) {
                FAIL(NIR_ERR_DRIVER_PERM);
            }
            if (in->type != (uint8_t)NIR_TY_I64) {
                FAIL(NIR_ERR_TYPE_MISMATCH);
            }
            REQUIRE_VAL(in->src0, NIR_TY_CAP);
            REQUIRE_VAL(in->src1, NIR_TY_I64);
            break;

        case NIR_OP_HW_MMIO_STORE32:
            if ((m->flags & NIR_MOD_DRIVER) == 0U) {
                FAIL(NIR_ERR_DRIVER_PERM);
            }
            if (in->type != (uint8_t)NIR_TY_VOID) {
                FAIL(NIR_ERR_TYPE_MISMATCH);
            }
            REQUIRE_VAL(in->src0, NIR_TY_CAP);
            REQUIRE_VAL(in->src1, NIR_TY_I64);
            REQUIRE_VAL(in->src2, NIR_TY_I64);
            break;

        case NIR_OP_SYS_ARENA_CREATE:
            if (in->type != (uint8_t)NIR_TY_CAP) {
                FAIL(NIR_ERR_TYPE_MISMATCH);
            }
            break;

        case NIR_OP_SYS_ARENA_MAP:
            if (in->type != (uint8_t)NIR_TY_PTR) {
                FAIL(NIR_ERR_TYPE_MISMATCH);
            }
            REQUIRE_VAL(in->src0, NIR_TY_CAP);
            REQUIRE_VAL(in->src1, NIR_TY_I64);
            break;

        case NIR_OP_SYS_ARENA_SEAL:
        case NIR_OP_SYS_CHAN_RECV:
            if (in->type != (uint8_t)NIR_TY_CAP) {
                FAIL(NIR_ERR_TYPE_MISMATCH);
            }
            REQUIRE_VAL(in->src0, NIR_TY_CAP);
            break;

        case NIR_OP_SYS_CHAN_SEND:
            if (in->type != (uint8_t)NIR_TY_I64) {
                FAIL(NIR_ERR_TYPE_MISMATCH);
            }
            REQUIRE_VAL(in->src0, NIR_TY_CAP);
            REQUIRE_VAL(in->src1, NIR_TY_CAP);
            REQUIRE_VAL(in->src2, NIR_TY_I64);
            break;

        case NIR_OP_BR:
            if (in->type != (uint8_t)NIR_TY_VOID || in->aux >= m->block_count) {
                FAIL(NIR_ERR_BAD_CFG);
            }
            break;

        case NIR_OP_CONDBR:
            if (in->type != (uint8_t)NIR_TY_VOID || in->src1 >= m->block_count || in->src2 >= m->block_count) {
                FAIL(NIR_ERR_BAD_CFG);
            }
            REQUIRE_VAL(in->src0, NIR_TY_I64);
            break;

        case NIR_OP_RET:
            if (in->type != (uint8_t)NIR_TY_VOID) {
                FAIL(NIR_ERR_TYPE_MISMATCH);
            }
            if (m->ret_type == (uint8_t)NIR_TY_VOID) {
                if (in->aux != 0U) {
                    FAIL(NIR_ERR_TYPE_MISMATCH);
                }
            } else {
                if (in->aux == 0U) {
                    FAIL(NIR_ERR_TYPE_MISMATCH);
                }
                REQUIRE_VAL(in->src0, (nir_type_t)m->ret_type);
            }
            break;

        default:
            FAIL(NIR_ERR_WIRE_FORMAT);
        }

        if (in->type != (uint8_t)NIR_TY_VOID) {
            if (in->dst != expected_dst || in->dst >= NIR_MAX_VALUES) {
                FAIL(NIR_ERR_SSA_UNDEF);
            }
            val_types[in->dst]   = in->type;
            val_defined[in->dst] = true;
            expected_dst++;
        } else if (in->dst != 0xFFFFU) {
            FAIL(NIR_ERR_TYPE_MISMATCH);
        }

        (void)err;
#undef REQUIRE_VAL
#undef FAIL
    }

    return NIR_OK;
}

typedef struct nir_wire_hdr {
    uint32_t magic;
    uint16_t version;
    uint16_t reserved;
    uint32_t flags;
    uint8_t  ret_type;
    uint8_t  param_count;
    uint8_t  local_count;
    uint8_t  pad;
    uint8_t  param_types[NIR_MAX_PARAMS];
    uint8_t  local_types[NIR_MAX_LOCALS];
    uint32_t block_count;
    uint32_t inst_count;
} nir_wire_hdr_t;

nir_status_t nir_serialize(const nir_module_t* m, uint8_t* out_buf, size_t out_capacity, size_t* written_out) {
    if (m == NULL || out_buf == NULL) {
        return NIR_ERR_NULL;
    }
    nir_status_t vst = nir_verify(m, NULL);
    if (vst != NIR_OK) {
        return vst;
    }
    size_t blocks_bytes = (size_t)m->block_count * sizeof(nir_block_t);
    size_t insts_bytes  = (size_t)m->inst_count * sizeof(nir_inst_t);
    size_t total        = sizeof(nir_wire_hdr_t) + blocks_bytes + insts_bytes;
    if (total > out_capacity) {
        return NIR_ERR_LIMIT;
    }
    nir_wire_hdr_t hdr;
    nir_zero(&hdr, sizeof(hdr));
    hdr.magic       = NIR_MAGIC;
    hdr.version     = NIR_VERSION;
    hdr.flags       = m->flags;
    hdr.ret_type    = m->ret_type;
    hdr.param_count = m->param_count;
    hdr.local_count = m->local_count;
    nir_copy(hdr.param_types, m->param_types, NIR_MAX_PARAMS);
    nir_copy(hdr.local_types, m->local_types, NIR_MAX_LOCALS);
    hdr.block_count = m->block_count;
    hdr.inst_count  = m->inst_count;

    nir_copy(out_buf, &hdr, sizeof(hdr));
    nir_copy(out_buf + sizeof(hdr), m->blocks, blocks_bytes);
    nir_copy(out_buf + sizeof(hdr) + blocks_bytes, m->insts, insts_bytes);
    if (written_out != NULL) {
        *written_out = total;
    }
    return NIR_OK;
}

nir_status_t nir_deserialize(const uint8_t* buf, size_t len, nir_module_t* out_m) {
    if (buf == NULL || out_m == NULL) {
        return NIR_ERR_NULL;
    }
    if (len < sizeof(nir_wire_hdr_t)) {
        return NIR_ERR_WIRE_FORMAT;
    }
    nir_wire_hdr_t hdr;
    nir_copy(&hdr, buf, sizeof(hdr));
    if (hdr.magic != NIR_MAGIC || hdr.version != NIR_VERSION || hdr.param_count > NIR_MAX_PARAMS ||
        hdr.local_count > NIR_MAX_LOCALS || hdr.block_count == 0U || hdr.block_count > NIR_MAX_BLOCKS ||
        hdr.inst_count == 0U || hdr.inst_count > NIR_MAX_INSTS) {
        return NIR_ERR_WIRE_FORMAT;
    }
    size_t blocks_bytes = (size_t)hdr.block_count * sizeof(nir_block_t);
    size_t insts_bytes  = (size_t)hdr.inst_count * sizeof(nir_inst_t);
    if (len != sizeof(nir_wire_hdr_t) + blocks_bytes + insts_bytes) {
        return NIR_ERR_WIRE_FORMAT;
    }
    nir_zero(out_m, sizeof(*out_m));
    out_m->flags       = hdr.flags;
    out_m->ret_type    = hdr.ret_type;
    out_m->param_count = hdr.param_count;
    out_m->local_count = hdr.local_count;
    nir_copy(out_m->param_types, hdr.param_types, NIR_MAX_PARAMS);
    nir_copy(out_m->local_types, hdr.local_types, NIR_MAX_LOCALS);
    out_m->block_count = hdr.block_count;
    out_m->inst_count  = hdr.inst_count;
    nir_copy(out_m->blocks, buf + sizeof(hdr), blocks_bytes);
    nir_copy(out_m->insts, buf + sizeof(hdr) + blocks_bytes, insts_bytes);

    uint16_t max_dst = hdr.param_count;
    for (uint32_t i = 0; i < out_m->inst_count; ++i) {
        if (out_m->insts[i].type != (uint8_t)NIR_TY_VOID) {
            max_dst++;
        }
    }
    out_m->next_val_id = max_dst;
    return nir_verify(out_m, NULL);
}
