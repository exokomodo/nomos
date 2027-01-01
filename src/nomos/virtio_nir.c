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

/* ---------------- VirtIO-GPU 2D Scanout Presenter ---------------- */

#define VIRTIO_GPU_CMD_RESOURCE_CREATE_2D 0x0101U
#define VIRTIO_GPU_CMD_SET_SCANOUT 0x0103U
#define VIRTIO_GPU_CMD_RESOURCE_FLUSH 0x0104U
#define VIRTIO_GPU_CMD_TRANSFER_TO_HOST_2D 0x0105U
#define VIRTIO_GPU_CMD_RESOURCE_ATTACH_BACKING 0x0106U
#define VIRTIO_GPU_RESP_OK_NODATA 0x1100U
#define VIRTIO_GPU_FORMAT_B8G8R8A8_UNORM 1U

typedef struct virtio_gpu_ctrl_hdr {
    uint32_t type;
    uint32_t flags;
    uint64_t fence_id;
    uint32_t ctx_id;
    uint8_t  ring_idx;
    uint8_t  padding[3];
} virtio_gpu_ctrl_hdr_t;

typedef struct virtio_gpu_rect {
    uint32_t x;
    uint32_t y;
    uint32_t width;
    uint32_t height;
} virtio_gpu_rect_t;

typedef struct virtio_gpu_res_create_2d {
    virtio_gpu_ctrl_hdr_t hdr;
    uint32_t              resource_id;
    uint32_t              format;
    uint32_t              width;
    uint32_t              height;
} virtio_gpu_res_create_2d_t;

typedef struct virtio_gpu_mem_entry {
    uint64_t addr;
    uint32_t length;
    uint32_t padding;
} virtio_gpu_mem_entry_t;

typedef struct virtio_gpu_attach_backing {
    virtio_gpu_ctrl_hdr_t  hdr;
    uint32_t               resource_id;
    uint32_t               nr_entries;
    virtio_gpu_mem_entry_t entry;
} virtio_gpu_attach_backing_t;

typedef struct virtio_gpu_set_scanout {
    virtio_gpu_ctrl_hdr_t hdr;
    virtio_gpu_rect_t     r;
    uint32_t              scanout_id;
    uint32_t              resource_id;
} virtio_gpu_set_scanout_t;

typedef struct virtio_gpu_transfer_2d {
    virtio_gpu_ctrl_hdr_t hdr;
    virtio_gpu_rect_t     r;
    uint64_t              offset;
    uint32_t              resource_id;
    uint32_t              padding;
} virtio_gpu_transfer_2d_t;

typedef struct virtio_gpu_res_flush {
    virtio_gpu_ctrl_hdr_t hdr;
    virtio_gpu_rect_t     r;
    uint32_t              resource_id;
    uint32_t              padding;
} virtio_gpu_res_flush_t;

static bool gpu_submit_cmd(uintptr_t                mmio_base,
                           virtq_desc_t*            desc,
                           virtq_avail_t*           avail,
                           volatile virtq_used_t*   used,
                           uint16_t*                avail_seq_inout,
                           const void*              cmd,
                           uint32_t                 cmd_len,
                           virtio_gpu_ctrl_hdr_t*   resp_buf,
                           nomos_virtio_notify_fn_t aot_notify_fn) {
    vio_zero(resp_buf, sizeof(*resp_buf));
    desc[0].addr  = (uint64_t)(uintptr_t)cmd;
    desc[0].len   = cmd_len;
    desc[0].flags = VIRTQ_DESC_F_NEXT;
    desc[0].next  = 1U;

    desc[1].addr  = (uint64_t)(uintptr_t)resp_buf;
    desc[1].len   = sizeof(*resp_buf);
    desc[1].flags = VIRTQ_DESC_F_WRITE;
    desc[1].next  = 0U;

    uint16_t slot                        = *avail_seq_inout;
    avail->ring[slot % NOMOS_VIRTQ_SIZE] = 0U;
#if defined(__aarch64__)
    __asm__ volatile("dsb ish" : : : "memory");
#endif
    (*avail_seq_inout)++;
    avail->idx = *avail_seq_inout;
#if defined(__aarch64__)
    __asm__ volatile("dsb ish" : : : "memory");
#endif

    (void)aot_notify_fn(mmio_base, 0);

    for (uint32_t spin = 0U; spin < 2000000U; ++spin) {
        if (used->idx >= *avail_seq_inout) {
#if defined(__aarch64__)
            __asm__ volatile("dsb ish" : : : "memory");
#endif
            uint32_t isr = vio_mmio_r32(mmio_base, VIRTIO_MMIO_INTERRUPT_STATUS);
            if (isr != 0U) {
                vio_mmio_w32(mmio_base, VIRTIO_MMIO_INTERRUPT_ACK, isr);
            }
            return resp_buf->type == VIRTIO_GPU_RESP_OK_NODATA;
        }
    }
    return false;
}

bool nomos_virtio_gpu_present_2d(uintptr_t                mmio_base,
                                 uint32_t                 mmio_version,
                                 void*                    dma_arena_16k,
                                 const uint32_t*          fb_rgba,
                                 uint32_t                 width,
                                 uint32_t                 height,
                                 nomos_virtio_notify_fn_t aot_notify_fn) {
    if (dma_arena_16k == NULL || fb_rgba == NULL || aot_notify_fn == NULL ||
        ((uintptr_t)dma_arena_16k & 0xFFFUL) != 0UL) {
        return false;
    }

    vio_zero(dma_arena_16k, 16384U);
    uint8_t*               dma      = (uint8_t*)dma_arena_16k;
    virtq_desc_t*          desc     = (virtq_desc_t*)(void*)(dma + 0x0000U);
    virtq_avail_t*         avail    = (virtq_avail_t*)(void*)(dma + 0x0080U);
    volatile virtq_used_t* used     = (volatile virtq_used_t*)(void*)(dma + 0x1000U);
    uint8_t*               cmd_slot = dma + 0x2000U;
    virtio_gpu_ctrl_hdr_t* resp     = (virtio_gpu_ctrl_hdr_t*)(void*)(dma + 0x2200U);

    vio_mmio_w32(mmio_base, VIRTIO_MMIO_DRIVER_FEATURES, 0U);
    uint32_t st = VIRTIO_STATUS_ACKNOWLEDGE | VIRTIO_STATUS_DRIVER;
    if (mmio_version >= 2U) {
        st |= VIRTIO_STATUS_FEATURES_OK;
        vio_mmio_w32(mmio_base, VIRTIO_MMIO_STATUS, st);
    }

    vio_mmio_w32(mmio_base, VIRTIO_MMIO_QUEUE_SEL, 0U);
    if (vio_mmio_r32(mmio_base, VIRTIO_MMIO_QUEUE_NUM_MAX) < NOMOS_VIRTQ_SIZE) {
        return false;
    }
    vio_mmio_w32(mmio_base, VIRTIO_MMIO_QUEUE_NUM, NOMOS_VIRTQ_SIZE);

    if (mmio_version == 1U) {
        vio_mmio_w32(mmio_base, VIRTIO_MMIO_GUEST_PAGE_SIZE, 4096U);
        vio_mmio_w32(mmio_base, VIRTIO_MMIO_QUEUE_ALIGN, 4096U);
        vio_mmio_w32(mmio_base, VIRTIO_MMIO_QUEUE_PFN, (uint32_t)((uintptr_t)desc >> 12U));
    } else {
        uintptr_t dpa = (uintptr_t)desc;
        uintptr_t apa = (uintptr_t)avail;
        uintptr_t upa = (uintptr_t)used;
        vio_mmio_w32(mmio_base, VIRTIO_MMIO_QUEUE_DESC_LOW, (uint32_t)(dpa & 0xFFFFFFFFUL));
        vio_mmio_w32(mmio_base, VIRTIO_MMIO_QUEUE_DESC_HIGH, (uint32_t)((uint64_t)dpa >> 32U));
        vio_mmio_w32(mmio_base, VIRTIO_MMIO_QUEUE_AVAIL_LOW, (uint32_t)(apa & 0xFFFFFFFFUL));
        vio_mmio_w32(mmio_base, VIRTIO_MMIO_QUEUE_AVAIL_HIGH, (uint32_t)((uint64_t)apa >> 32U));
        vio_mmio_w32(mmio_base, VIRTIO_MMIO_QUEUE_USED_LOW, (uint32_t)(upa & 0xFFFFFFFFUL));
        vio_mmio_w32(mmio_base, VIRTIO_MMIO_QUEUE_USED_HIGH, (uint32_t)((uint64_t)upa >> 32U));
        vio_mmio_w32(mmio_base, VIRTIO_MMIO_QUEUE_READY, 1U);
    }
    vio_mmio_w32(mmio_base, VIRTIO_MMIO_STATUS, st | VIRTIO_STATUS_DRIVER_OK);

    uint16_t seq = 0U;

    /* 1. RESOURCE_CREATE_2D (res_id = 1) */
    virtio_gpu_res_create_2d_t* c_res = (virtio_gpu_res_create_2d_t*)(void*)cmd_slot;
    vio_zero(c_res, sizeof(*c_res));
    c_res->hdr.type    = VIRTIO_GPU_CMD_RESOURCE_CREATE_2D;
    c_res->resource_id = 1U;
    c_res->format      = VIRTIO_GPU_FORMAT_B8G8R8A8_UNORM;
    c_res->width       = width;
    c_res->height      = height;
    if (!gpu_submit_cmd(mmio_base, desc, avail, used, &seq, c_res, sizeof(*c_res), resp, aot_notify_fn)) {
        return false;
    }

    /* 2. RESOURCE_ATTACH_BACKING */
    virtio_gpu_attach_backing_t* c_att = (virtio_gpu_attach_backing_t*)(void*)cmd_slot;
    vio_zero(c_att, sizeof(*c_att));
    c_att->hdr.type     = VIRTIO_GPU_CMD_RESOURCE_ATTACH_BACKING;
    c_att->resource_id  = 1U;
    c_att->nr_entries   = 1U;
    c_att->entry.addr   = (uint64_t)(uintptr_t)fb_rgba;
    c_att->entry.length = width * height * 4U;
    if (!gpu_submit_cmd(mmio_base, desc, avail, used, &seq, c_att, sizeof(*c_att), resp, aot_notify_fn)) {
        return false;
    }

    /* 3. SET_SCANOUT (scanout 0 -> res_id 1) — note headless QEMU may report 0 active scanouts;
       TRANSFER_TO_HOST_2D validates resource backing either way */
    virtio_gpu_set_scanout_t* c_scan = (virtio_gpu_set_scanout_t*)(void*)cmd_slot;
    vio_zero(c_scan, sizeof(*c_scan));
    c_scan->hdr.type    = VIRTIO_GPU_CMD_SET_SCANOUT;
    c_scan->r           = (virtio_gpu_rect_t){0U, 0U, width, height};
    c_scan->scanout_id  = 0U;
    c_scan->resource_id = 1U;
    bool scanout_bound =
        gpu_submit_cmd(mmio_base, desc, avail, used, &seq, c_scan, sizeof(*c_scan), resp, aot_notify_fn);

    /* 4. TRANSFER_TO_HOST_2D */
    virtio_gpu_transfer_2d_t* c_xfer = (virtio_gpu_transfer_2d_t*)(void*)cmd_slot;
    vio_zero(c_xfer, sizeof(*c_xfer));
    c_xfer->hdr.type    = VIRTIO_GPU_CMD_TRANSFER_TO_HOST_2D;
    c_xfer->r           = (virtio_gpu_rect_t){0U, 0U, width, height};
    c_xfer->offset      = 0ULL;
    c_xfer->resource_id = 1U;
    if (!gpu_submit_cmd(mmio_base, desc, avail, used, &seq, c_xfer, sizeof(*c_xfer), resp, aot_notify_fn)) {
        return false;
    }

    /* 5. RESOURCE_FLUSH if scanout 0 is active */
    if (scanout_bound) {
        virtio_gpu_res_flush_t* c_fl = (virtio_gpu_res_flush_t*)(void*)cmd_slot;
        vio_zero(c_fl, sizeof(*c_fl));
        c_fl->hdr.type    = VIRTIO_GPU_CMD_RESOURCE_FLUSH;
        c_fl->r           = (virtio_gpu_rect_t){0U, 0U, width, height};
        c_fl->resource_id = 1U;
        (void)gpu_submit_cmd(mmio_base, desc, avail, used, &seq, c_fl, sizeof(*c_fl), resp, aot_notify_fn);
    }
    return true;
}
