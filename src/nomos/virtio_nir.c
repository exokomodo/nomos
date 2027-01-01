#include <nomos/virtio_nir.h>

static void vio_zero(void* dst, size_t n) {
    uint8_t* p = (uint8_t*)dst;
    for (size_t i = 0U; i < n; ++i) {
        p[i] = 0U;
    }
}

static void vio_copy(void* dst, const void* src, size_t n) {
    uint8_t*       d = (uint8_t*)dst;
    const uint8_t* s = (const uint8_t*)src;
    for (size_t i = 0U; i < n; ++i) {
        d[i] = s[i];
    }
}

nir_status_t nomos_build_virtio_probe_nir(nir_module_t* out_mod) {
    if (out_mod == NULL) {
        return NIR_ERR_NULL;
    }
    nir_type_t params[1] = {NIR_TY_CAP};
    nir_module_init(out_mod, NIR_MOD_DRIVER, NIR_TY_I64, 1U, params);

    uint16_t b_entry     = 0U;
    uint16_t b_check_dev = 0U;
    uint16_t b_claim     = 0U;
    uint16_t b_absent    = 0U;
    if (nir_add_block(out_mod, &b_entry) != NIR_OK || nir_add_block(out_mod, &b_check_dev) != NIR_OK ||
        nir_add_block(out_mod, &b_claim) != NIR_OK || nir_add_block(out_mod, &b_absent) != NIR_OK) {
        return NIR_ERR_LIMIT;
    }

    /* b_entry: verify MAGIC_VALUE (0x000) == 0x74726976 ("virt") */
    nir_use_block(out_mod, b_entry);
    uint16_t off_magic = 0U;
    uint16_t magic_val = 0U;
    uint16_t exp_magic = 0U;
    uint16_t is_virt   = 0U;
    nir_emit_const_i64(out_mod, VIRTIO_MMIO_MAGIC_VALUE, &off_magic);
    nir_emit_hw_mmio_load32(out_mod, 0U, off_magic, &magic_val);
    nir_emit_const_i64(out_mod, VIRTIO_MAGIC_LE, &exp_magic);
    nir_emit_binop(out_mod, NIR_OP_CMP_EQ, magic_val, exp_magic, &is_virt);
    nir_emit_condbr(out_mod, is_virt, b_check_dev, b_absent);

    /* b_check_dev: read DEVICE_ID (0x008); 0 means empty QEMU MMIO slot */
    nir_use_block(out_mod, b_check_dev);
    uint16_t off_dev = 0U;
    uint16_t dev_id  = 0U;
    nir_emit_const_i64(out_mod, VIRTIO_MMIO_DEVICE_ID, &off_dev);
    nir_emit_hw_mmio_load32(out_mod, 0U, off_dev, &dev_id);
    nir_emit_condbr(out_mod, dev_id, b_claim, b_absent);

    /* b_claim: reset device (STATUS = 0), set ACKNOWLEDGE | DRIVER (3), return (ver << 16) | dev */
    nir_use_block(out_mod, b_claim);
    uint16_t off_status = 0U;
    uint16_t zero       = 0U;
    uint16_t ack_drv    = 0U;
    uint16_t off_ver    = 0U;
    uint16_t ver        = 0U;
    uint16_t sh16       = 0U;
    uint16_t ver_hi     = 0U;
    uint16_t off_dev2   = 0U;
    uint16_t dev_id2    = 0U;
    uint16_t packed     = 0U;
    nir_emit_const_i64(out_mod, VIRTIO_MMIO_STATUS, &off_status);
    nir_emit_const_i64(out_mod, 0, &zero);
    nir_emit_hw_mmio_store32(out_mod, 0U, off_status, zero);
    nir_emit_const_i64(out_mod, VIRTIO_STATUS_ACKNOWLEDGE | VIRTIO_STATUS_DRIVER, &ack_drv);
    nir_emit_hw_mmio_store32(out_mod, 0U, off_status, ack_drv);

    nir_emit_const_i64(out_mod, VIRTIO_MMIO_VERSION, &off_ver);
    nir_emit_hw_mmio_load32(out_mod, 0U, off_ver, &ver);
    nir_emit_const_i64(out_mod, 16, &sh16);
    nir_emit_binop(out_mod, NIR_OP_SHL, ver, sh16, &ver_hi);
    nir_emit_const_i64(out_mod, VIRTIO_MMIO_DEVICE_ID, &off_dev2);
    nir_emit_hw_mmio_load32(out_mod, 0U, off_dev2, &dev_id2);
    nir_emit_binop(out_mod, NIR_OP_OR, ver_hi, dev_id2, &packed);
    nir_emit_ret(out_mod, packed);

    /* b_absent: return 0 */
    nir_use_block(out_mod, b_absent);
    uint16_t ret0 = 0U;
    nir_emit_const_i64(out_mod, 0, &ret0);
    nir_emit_ret(out_mod, ret0);

    return nir_verify(out_mod, NULL);
}

nir_status_t nomos_build_virtio_notify_nir(nir_module_t* out_mod) {
    if (out_mod == NULL) {
        return NIR_ERR_NULL;
    }
    nir_type_t params[2] = {NIR_TY_CAP, NIR_TY_I64};
    nir_module_init(out_mod, NIR_MOD_DRIVER, NIR_TY_I64, 2U, params);

    uint16_t b0 = 0U;
    if (nir_add_block(out_mod, &b0) != NIR_OK) {
        return NIR_ERR_LIMIT;
    }
    uint16_t off_notify = 0U;
    uint16_t off_isr    = 0U;
    uint16_t isr_val    = 0U;
    nir_emit_const_i64(out_mod, VIRTIO_MMIO_QUEUE_NOTIFY, &off_notify);
    nir_emit_hw_mmio_store32(out_mod, 0U, off_notify, 1U /* param 1: queue_idx */);
    nir_emit_const_i64(out_mod, VIRTIO_MMIO_INTERRUPT_STATUS, &off_isr);
    nir_emit_hw_mmio_load32(out_mod, 0U, off_isr, &isr_val);
    nir_emit_ret(out_mod, isr_val);
    return nir_verify(out_mod, NULL);
}

inline static void vio_mmio_w32(uintptr_t base, uint32_t off, uint32_t val) {
    *(volatile uint32_t*)(base + off) = val;
}

inline static uint32_t vio_mmio_r32(uintptr_t base, uint32_t off) { return *(volatile uint32_t*)(base + off); }

bool nomos_virtio_blk_read_sector(uintptr_t                mmio_base,
                                  uint32_t                 mmio_version,
                                  void*                    dma_arena_16k,
                                  uint64_t                 sector,
                                  void*                    dst_512b,
                                  nomos_virtio_notify_fn_t aot_notify_fn) {
    if (dma_arena_16k == NULL || dst_512b == NULL || aot_notify_fn == NULL) {
        return false;
    }
    if (((uintptr_t)dma_arena_16k & 0xFFFUL) != 0UL) {
        return false;
    }

    /*
     * 16 KB DMA Arena Layout (satisfies BOTH Legacy v1 4KB QueueAlign and Modern v2 split rings):
     *   +0x0000 : virtq_desc[8]   (128 B)
     *   +0x0080 : virtq_avail     ( 22 B)
     *   +0x1000 : virtq_used      ( 70 B, 4 KB aligned!)
     *   +0x2000 : virtio_blk_req_hdr_t (16 B)
     *   +0x2200 : 512-byte DMA sector buffer
     *   +0x2400 : 1-byte VirtIO block status trailer
     */
    vio_zero(dma_arena_16k, 16384U);
    uint8_t*               dma        = (uint8_t*)dma_arena_16k;
    virtq_desc_t*          desc       = (virtq_desc_t*)(void*)(dma + 0x0000U);
    virtq_avail_t*         avail      = (virtq_avail_t*)(void*)(dma + 0x0080U);
    volatile virtq_used_t* used       = (volatile virtq_used_t*)(void*)(dma + 0x1000U);
    virtio_blk_req_hdr_t*  req        = (virtio_blk_req_hdr_t*)(void*)(dma + 0x2000U);
    uint8_t*               sector_buf = dma + 0x2200U;
    volatile uint8_t*      req_status = dma + 0x2400U;
    *req_status                       = 0xFFU;

    /* Feature negotiation */
    vio_mmio_w32(mmio_base, VIRTIO_MMIO_DRIVER_FEATURES, 0U);
    uint32_t st = VIRTIO_STATUS_ACKNOWLEDGE | VIRTIO_STATUS_DRIVER;
    if (mmio_version >= 2U) {
        st |= VIRTIO_STATUS_FEATURES_OK;
        vio_mmio_w32(mmio_base, VIRTIO_MMIO_STATUS, st);
    }

    vio_mmio_w32(mmio_base, VIRTIO_MMIO_QUEUE_SEL, 0U);
    uint32_t qmax = vio_mmio_r32(mmio_base, VIRTIO_MMIO_QUEUE_NUM_MAX);
    if (qmax < NOMOS_VIRTQ_SIZE) {
        return false;
    }
    vio_mmio_w32(mmio_base, VIRTIO_MMIO_QUEUE_NUM, NOMOS_VIRTQ_SIZE);

    uintptr_t desc_pa  = (uintptr_t)desc;
    uintptr_t avail_pa = (uintptr_t)avail;
    uintptr_t used_pa  = (uintptr_t)used;

    if (mmio_version == 1U) {
        vio_mmio_w32(mmio_base, VIRTIO_MMIO_GUEST_PAGE_SIZE, 4096U);
        vio_mmio_w32(mmio_base, VIRTIO_MMIO_QUEUE_ALIGN, 4096U);
        vio_mmio_w32(mmio_base, VIRTIO_MMIO_QUEUE_PFN, (uint32_t)(desc_pa >> 12U));
    } else {
        vio_mmio_w32(mmio_base, VIRTIO_MMIO_QUEUE_DESC_LOW, (uint32_t)(desc_pa & 0xFFFFFFFFUL));
        vio_mmio_w32(mmio_base, VIRTIO_MMIO_QUEUE_DESC_HIGH, (uint32_t)((uint64_t)desc_pa >> 32U));
        vio_mmio_w32(mmio_base, VIRTIO_MMIO_QUEUE_AVAIL_LOW, (uint32_t)(avail_pa & 0xFFFFFFFFUL));
        vio_mmio_w32(mmio_base, VIRTIO_MMIO_QUEUE_AVAIL_HIGH, (uint32_t)((uint64_t)avail_pa >> 32U));
        vio_mmio_w32(mmio_base, VIRTIO_MMIO_QUEUE_USED_LOW, (uint32_t)(used_pa & 0xFFFFFFFFUL));
        vio_mmio_w32(mmio_base, VIRTIO_MMIO_QUEUE_USED_HIGH, (uint32_t)((uint64_t)used_pa >> 32U));
        vio_mmio_w32(mmio_base, VIRTIO_MMIO_QUEUE_READY, 1U);
    }

    vio_mmio_w32(mmio_base, VIRTIO_MMIO_STATUS, st | VIRTIO_STATUS_DRIVER_OK);

    /* Build 3-descriptor VIRTIO_BLK_T_IN chain */
    req->type     = 0U; /* VIRTIO_BLK_T_IN */
    req->reserved = 0U;
    req->sector   = sector;

    desc[0].addr  = (uint64_t)(uintptr_t)req;
    desc[0].len   = sizeof(virtio_blk_req_hdr_t);
    desc[0].flags = VIRTQ_DESC_F_NEXT;
    desc[0].next  = 1U;

    desc[1].addr  = (uint64_t)(uintptr_t)sector_buf;
    desc[1].len   = 512U;
    desc[1].flags = VIRTQ_DESC_F_WRITE | VIRTQ_DESC_F_NEXT;
    desc[1].next  = 2U;

    desc[2].addr  = (uint64_t)(uintptr_t)req_status;
    desc[2].len   = 1U;
    desc[2].flags = VIRTQ_DESC_F_WRITE;
    desc[2].next  = 0U;

    avail->ring[0] = 0U;
#if defined(__aarch64__)
    __asm__ volatile("dsb ish" : : : "memory");
#endif
    avail->idx = 1U;
#if defined(__aarch64__)
    __asm__ volatile("dsb ish" : : : "memory");
#endif

    /* Ring hardware doorbell using the AOT-compiled .nir driver function! */
    (void)aot_notify_fn(mmio_base, 0);

    for (uint32_t spin = 0U; spin < 2000000U; ++spin) {
        if (used->idx >= 1U) {
#if defined(__aarch64__)
            __asm__ volatile("dsb ish" : : : "memory");
#endif
            uint32_t isr = vio_mmio_r32(mmio_base, VIRTIO_MMIO_INTERRUPT_STATUS);
            if (isr != 0U) {
                vio_mmio_w32(mmio_base, VIRTIO_MMIO_INTERRUPT_ACK, isr);
            }
            if (*req_status != 0U) {
                return false;
            }
            vio_copy(dst_512b, sector_buf, 512U);
            return true;
        }
    }
    return false;
}
