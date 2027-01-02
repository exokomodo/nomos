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

inline static void vio_dsb(void) {
#if defined(__aarch64__)
    __asm__ volatile("dsb ish" : : : "memory");
#elif defined(__x86_64__)
    __asm__ volatile("" : : : "memory");
#endif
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

static bool vio_setup_queue0(
    uintptr_t mmio_base, uint32_t mmio_version, uint32_t qsize, uintptr_t dpa, uintptr_t apa, uintptr_t upa) {
    /* Reset VirtIO device first so `last_avail_idx` resets cleanly across multi-sector I/O */
    vio_mmio_w32(mmio_base, VIRTIO_MMIO_STATUS, 0U);
    vio_dsb();
    uint32_t st = VIRTIO_STATUS_ACKNOWLEDGE | VIRTIO_STATUS_DRIVER;
    vio_mmio_w32(mmio_base, VIRTIO_MMIO_STATUS, st);
    vio_mmio_w32(mmio_base, VIRTIO_MMIO_DRIVER_FEATURES, 0U);
    if (mmio_version >= 2U) {
        st |= VIRTIO_STATUS_FEATURES_OK;
        vio_mmio_w32(mmio_base, VIRTIO_MMIO_STATUS, st);
    }

    vio_mmio_w32(mmio_base, VIRTIO_MMIO_QUEUE_SEL, 0U);
    if (vio_mmio_r32(mmio_base, VIRTIO_MMIO_QUEUE_NUM_MAX) < qsize) {
        return false;
    }
    vio_mmio_w32(mmio_base, VIRTIO_MMIO_QUEUE_NUM, qsize);

    if (mmio_version == 1U) {
        vio_mmio_w32(mmio_base, VIRTIO_MMIO_GUEST_PAGE_SIZE, 4096U);
        vio_mmio_w32(mmio_base, VIRTIO_MMIO_QUEUE_ALIGN, 4096U);
        vio_mmio_w32(mmio_base, VIRTIO_MMIO_QUEUE_PFN, (uint32_t)(dpa >> 12U));
    } else {
        vio_mmio_w32(mmio_base, VIRTIO_MMIO_QUEUE_DESC_LOW, (uint32_t)(dpa & 0xFFFFFFFFUL));
        vio_mmio_w32(mmio_base, VIRTIO_MMIO_QUEUE_DESC_HIGH, (uint32_t)((uint64_t)dpa >> 32U));
        vio_mmio_w32(mmio_base, VIRTIO_MMIO_QUEUE_AVAIL_LOW, (uint32_t)(apa & 0xFFFFFFFFUL));
        vio_mmio_w32(mmio_base, VIRTIO_MMIO_QUEUE_AVAIL_HIGH, (uint32_t)((uint64_t)apa >> 32U));
        vio_mmio_w32(mmio_base, VIRTIO_MMIO_QUEUE_USED_LOW, (uint32_t)(upa & 0xFFFFFFFFUL));
        vio_mmio_w32(mmio_base, VIRTIO_MMIO_QUEUE_USED_HIGH, (uint32_t)((uint64_t)upa >> 32U));
        vio_mmio_w32(mmio_base, VIRTIO_MMIO_QUEUE_READY, 1U);
    }
    vio_mmio_w32(mmio_base, VIRTIO_MMIO_STATUS, st | VIRTIO_STATUS_DRIVER_OK);
    return true;
}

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

    vio_zero(dma_arena_16k, 16384U);
    uint8_t*               dma        = (uint8_t*)dma_arena_16k;
    virtq_desc_t*          desc       = (virtq_desc_t*)(void*)(dma + 0x0000U);
    virtq_avail_t*         avail      = (virtq_avail_t*)(void*)(dma + 0x0080U);
    volatile virtq_used_t* used       = (volatile virtq_used_t*)(void*)(dma + 0x1000U);
    virtio_blk_req_hdr_t*  req        = (virtio_blk_req_hdr_t*)(void*)(dma + 0x2000U);
    uint8_t*               sector_buf = dma + 0x2200U;
    volatile uint8_t*      req_status = dma + 0x2400U;
    *req_status                       = 0xFFU;

    if (!vio_setup_queue0(
            mmio_base, mmio_version, NOMOS_VIRTQ_SIZE, (uintptr_t)desc, (uintptr_t)avail, (uintptr_t)used)) {
        return false;
    }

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
    vio_dsb();
    avail->idx = 1U;
    vio_dsb();

    (void)aot_notify_fn(mmio_base, 0);

    for (uint32_t spin = 0U; spin < 200000000U; ++spin) {
        if (used->idx >= 1U) {
            vio_dsb();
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

bool nomos_virtio_blk_write_sector(uintptr_t                mmio_base,
                                   uint32_t                 mmio_version,
                                   void*                    dma_arena_16k,
                                   uint64_t                 sector,
                                   const void*              src_512b,
                                   nomos_virtio_notify_fn_t aot_notify_fn) {
    if (dma_arena_16k == NULL || src_512b == NULL || aot_notify_fn == NULL) {
        return false;
    }
    if (((uintptr_t)dma_arena_16k & 0xFFFUL) != 0UL) {
        return false;
    }

    vio_zero(dma_arena_16k, 16384U);
    uint8_t*               dma        = (uint8_t*)dma_arena_16k;
    virtq_desc_t*          desc       = (virtq_desc_t*)(void*)(dma + 0x0000U);
    virtq_avail_t*         avail      = (virtq_avail_t*)(void*)(dma + 0x0080U);
    volatile virtq_used_t* used       = (volatile virtq_used_t*)(void*)(dma + 0x1000U);
    virtio_blk_req_hdr_t*  req        = (virtio_blk_req_hdr_t*)(void*)(dma + 0x2000U);
    uint8_t*               sector_buf = dma + 0x2200U;
    volatile uint8_t*      req_status = dma + 0x2400U;
    *req_status                       = 0xFFU;
    vio_copy(sector_buf, src_512b, 512U);

    if (!vio_setup_queue0(
            mmio_base, mmio_version, NOMOS_VIRTQ_SIZE, (uintptr_t)desc, (uintptr_t)avail, (uintptr_t)used)) {
        return false;
    }

    req->type     = VIRTIO_BLK_T_OUT;
    req->reserved = 0U;
    req->sector   = sector;

    desc[0].addr  = (uint64_t)(uintptr_t)req;
    desc[0].len   = sizeof(virtio_blk_req_hdr_t);
    desc[0].flags = VIRTQ_DESC_F_NEXT;
    desc[0].next  = 1U;

    desc[1].addr  = (uint64_t)(uintptr_t)sector_buf;
    desc[1].len   = 512U;
    desc[1].flags = VIRTQ_DESC_F_NEXT; /* Device-readable payload! */
    desc[1].next  = 2U;

    desc[2].addr  = (uint64_t)(uintptr_t)req_status;
    desc[2].len   = 1U;
    desc[2].flags = VIRTQ_DESC_F_WRITE;
    desc[2].next  = 0U;

    avail->ring[0] = 0U;
    vio_dsb();
    avail->idx = 1U;
    vio_dsb();

    (void)aot_notify_fn(mmio_base, 0);

    for (uint32_t spin = 0U; spin < 200000000U; ++spin) {
        if (used->idx >= 1U) {
            vio_dsb();
            uint32_t isr = vio_mmio_r32(mmio_base, VIRTIO_MMIO_INTERRUPT_STATUS);
            if (isr != 0U) {
                vio_mmio_w32(mmio_base, VIRTIO_MMIO_INTERRUPT_ACK, isr);
            }
            return (*req_status == 0U);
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
#define VIRTIO_GPU_FORMAT_B8G8R8X8_UNORM 2U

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
    vio_dsb();
    (*avail_seq_inout)++;
    avail->idx = *avail_seq_inout;
    vio_dsb();

    (void)aot_notify_fn(mmio_base, 0);

    for (uint32_t spin = 0U; spin < 200000000U; ++spin) {
        if (used->idx >= *avail_seq_inout) {
            vio_dsb();
            uint32_t isr = vio_mmio_r32(mmio_base, VIRTIO_MMIO_INTERRUPT_STATUS);
            if (isr != 0U) {
                vio_mmio_w32(mmio_base, VIRTIO_MMIO_INTERRUPT_ACK, isr);
            }
            return resp_buf->type == VIRTIO_GPU_RESP_OK_NODATA;
        }
#if defined(__aarch64__)
        __asm__ volatile("yield");
#endif
    }
    return false;
}

bool nomos_virtio_gpu_init(nomos_virtio_gpu_dev_t*  gpu,
                           uintptr_t                mmio_base,
                           uint32_t                 mmio_version,
                           void*                    dma_arena_16k,
                           const uint32_t*          fb_rgba,
                           uint32_t                 width,
                           uint32_t                 height,
                           nomos_virtio_notify_fn_t aot_notify_fn) {
    if (gpu == NULL || dma_arena_16k == NULL || fb_rgba == NULL || aot_notify_fn == NULL ||
        ((uintptr_t)dma_arena_16k & 0xFFFUL) != 0UL) {
        return false;
    }

    vio_zero(gpu, sizeof(*gpu));
    vio_zero(dma_arena_16k, 16384U);
    uint8_t*               dma      = (uint8_t*)dma_arena_16k;
    virtq_desc_t*          desc     = (virtq_desc_t*)(void*)(dma + 0x0000U);
    virtq_avail_t*         avail    = (virtq_avail_t*)(void*)(dma + 0x0080U);
    volatile virtq_used_t* used     = (volatile virtq_used_t*)(void*)(dma + 0x1000U);
    uint8_t*               cmd_slot = dma + 0x2000U;
    virtio_gpu_ctrl_hdr_t* resp     = (virtio_gpu_ctrl_hdr_t*)(void*)(dma + 0x2200U);

    if (!vio_setup_queue0(
            mmio_base, mmio_version, NOMOS_VIRTQ_SIZE, (uintptr_t)desc, (uintptr_t)avail, (uintptr_t)used)) {
        return false;
    }

    gpu->mmio_base     = mmio_base;
    gpu->width         = width;
    gpu->height        = height;
    gpu->avail_seq     = 0U;
    gpu->dma_base      = dma;
    gpu->aot_notify_fn = aot_notify_fn;

    /* 1. RESOURCE_CREATE_2D (res_id = 1) */
    virtio_gpu_res_create_2d_t* c_res = (virtio_gpu_res_create_2d_t*)(void*)cmd_slot;
    vio_zero(c_res, sizeof(*c_res));
    c_res->hdr.type    = VIRTIO_GPU_CMD_RESOURCE_CREATE_2D;
    c_res->resource_id = 1U;
    c_res->format      = VIRTIO_GPU_FORMAT_B8G8R8X8_UNORM;
    c_res->width       = width;
    c_res->height      = height;
    if (!gpu_submit_cmd(mmio_base, desc, avail, used, &gpu->avail_seq, c_res, sizeof(*c_res), resp, aot_notify_fn)) {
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
    if (!gpu_submit_cmd(mmio_base, desc, avail, used, &gpu->avail_seq, c_att, sizeof(*c_att), resp, aot_notify_fn)) {
        return false;
    }

    /* 3. SET_SCANOUT (scanout 0 -> res_id 1) */
    virtio_gpu_set_scanout_t* c_scan = (virtio_gpu_set_scanout_t*)(void*)cmd_slot;
    vio_zero(c_scan, sizeof(*c_scan));
    c_scan->hdr.type    = VIRTIO_GPU_CMD_SET_SCANOUT;
    c_scan->r           = (virtio_gpu_rect_t){0U, 0U, width, height};
    c_scan->scanout_id  = 0U;
    c_scan->resource_id = 1U;
    gpu->scanout_bound =
        gpu_submit_cmd(mmio_base, desc, avail, used, &gpu->avail_seq, c_scan, sizeof(*c_scan), resp, aot_notify_fn);

    gpu->initialized = true;
    return nomos_virtio_gpu_flush(gpu, 0U, 0U, width, height);
}

bool nomos_virtio_gpu_flush(nomos_virtio_gpu_dev_t* gpu, uint32_t x, uint32_t y, uint32_t width, uint32_t height) {
    if (gpu == NULL || !gpu->initialized || width == 0U || height == 0U) {
        return false;
    }
    virtq_desc_t*          desc     = (virtq_desc_t*)(void*)(gpu->dma_base + 0x0000U);
    virtq_avail_t*         avail    = (virtq_avail_t*)(void*)(gpu->dma_base + 0x0080U);
    volatile virtq_used_t* used     = (volatile virtq_used_t*)(void*)(gpu->dma_base + 0x1000U);
    uint8_t*               cmd_slot = gpu->dma_base + 0x2000U;
    virtio_gpu_ctrl_hdr_t* resp     = (virtio_gpu_ctrl_hdr_t*)(void*)(gpu->dma_base + 0x2200U);

    vio_dsb();
    virtio_gpu_transfer_2d_t* c_xfer = (virtio_gpu_transfer_2d_t*)(void*)cmd_slot;
    vio_zero(c_xfer, sizeof(*c_xfer));
    c_xfer->hdr.type    = VIRTIO_GPU_CMD_TRANSFER_TO_HOST_2D;
    c_xfer->r           = (virtio_gpu_rect_t){x, y, width, height};
    c_xfer->offset      = ((uint64_t)y * (uint64_t)gpu->width + (uint64_t)x) * 4ULL;
    c_xfer->resource_id = 1U;
    if (!gpu_submit_cmd(
            gpu->mmio_base, desc, avail, used, &gpu->avail_seq, c_xfer, sizeof(*c_xfer), resp, gpu->aot_notify_fn)) {
        return false;
    }

    if (gpu->scanout_bound) {
        virtio_gpu_res_flush_t* c_fl = (virtio_gpu_res_flush_t*)(void*)cmd_slot;
        vio_zero(c_fl, sizeof(*c_fl));
        c_fl->hdr.type    = VIRTIO_GPU_CMD_RESOURCE_FLUSH;
        c_fl->r           = (virtio_gpu_rect_t){x, y, width, height};
        c_fl->resource_id = 1U;
        (void)gpu_submit_cmd(
            gpu->mmio_base, desc, avail, used, &gpu->avail_seq, c_fl, sizeof(*c_fl), resp, gpu->aot_notify_fn);
    }
    return true;
}

bool nomos_virtio_gpu_present_2d(uintptr_t                mmio_base,
                                 uint32_t                 mmio_version,
                                 void*                    dma_arena_16k,
                                 const uint32_t*          fb_rgba,
                                 uint32_t                 width,
                                 uint32_t                 height,
                                 nomos_virtio_notify_fn_t aot_notify_fn) {
    nomos_virtio_gpu_dev_t gpu;
    return nomos_virtio_gpu_init(&gpu, mmio_base, mmio_version, dma_arena_16k, fb_rgba, width, height, aot_notify_fn);
}

/* ---------------- VirtIO-Input (Keyboard + Tablet + Mouse) Driver ---------------- */

typedef struct virtq_input_avail {
    uint16_t flags;
    uint16_t idx;
    uint16_t ring[NOMOS_INPUT_VIRTQ_MAX];
    uint16_t used_event;
} virtq_input_avail_t;

typedef struct virtq_input_used {
    uint16_t          flags;
    uint16_t          idx;
    virtq_used_elem_t ring[NOMOS_INPUT_VIRTQ_MAX];
    uint16_t          avail_event;
} virtq_input_used_t;

bool nomos_virtio_input_init(nomos_virtio_input_dev_t* dev,
                             uintptr_t                 mmio_base,
                             uint32_t                  mmio_version,
                             void*                     dma_arena_16k,
                             nomos_virtio_notify_fn_t  aot_notify_fn) {
    if (dev == NULL || dma_arena_16k == NULL || aot_notify_fn == NULL || ((uintptr_t)dma_arena_16k & 0xFFFUL) != 0UL) {
        return false;
    }

    vio_zero(dev, sizeof(*dev));
    vio_zero(dma_arena_16k, 16384U);

    vio_mmio_w32(mmio_base, VIRTIO_MMIO_QUEUE_SEL, 0U);
    uint32_t qmax  = vio_mmio_r32(mmio_base, VIRTIO_MMIO_QUEUE_NUM_MAX);
    uint32_t qsize = NOMOS_INPUT_VIRTQ_MAX;
    while (qsize > qmax && qsize > 8U) {
        qsize >>= 1U;
    }
    if (qmax < qsize || qsize == 0U) {
        return false;
    }

    /*
     * Dual VirtIO v1 (Legacy QueueAlign=4096) & v2 (Modern) ring placement:
     *   +0x0000           : virtq_desc[qsize]
     *   +(qsize * 16)     : virtq_avail (immediately after desc for v1 legacy compatibility!)
     *   +0x1000           : virtq_used  (4 KB aligned!)
     *   +0x2000           : virtio_input_event_t[qsize] (8B each)
     */
    uint8_t*                     dma    = (uint8_t*)dma_arena_16k;
    virtq_desc_t*                desc   = (virtq_desc_t*)(void*)(dma + 0x0000U);
    virtq_input_avail_t*         avail  = (virtq_input_avail_t*)(void*)(dma + qsize * 16U);
    volatile virtq_input_used_t* used   = (volatile virtq_input_used_t*)(void*)(dma + 0x1000U);
    virtio_input_event_t*        events = (virtio_input_event_t*)(void*)(dma + 0x2000U);

    if (!vio_setup_queue0(mmio_base, mmio_version, qsize, (uintptr_t)desc, (uintptr_t)avail, (uintptr_t)used)) {
        return false;
    }

    for (uint16_t i = 0U; i < (uint16_t)qsize; ++i) {
        desc[i].addr   = (uint64_t)(uintptr_t)&events[i];
        desc[i].len    = sizeof(virtio_input_event_t);
        desc[i].flags  = VIRTQ_DESC_F_WRITE;
        desc[i].next   = 0U;
        avail->ring[i] = i;
    }
    vio_dsb();
    avail->idx = (uint16_t)qsize;
    vio_dsb();

    dev->initialized   = true;
    dev->mmio_base     = mmio_base;
    dev->qsize         = (uint16_t)qsize;
    dev->last_used_idx = 0U;
    dev->avail_idx     = (uint16_t)qsize;
    dev->dma_base      = dma;
    dev->aot_notify_fn = aot_notify_fn;

    (void)aot_notify_fn(mmio_base, 0);
    return true;
}

bool nomos_virtio_input_poll(nomos_virtio_input_dev_t* dev, virtio_input_event_t* ev_out) {
    if (dev == NULL || !dev->initialized || ev_out == NULL) {
        return false;
    }
    uint16_t                     qsize  = dev->qsize;
    virtq_input_avail_t*         avail  = (virtq_input_avail_t*)(void*)(dev->dma_base + (uint32_t)qsize * 16U);
    volatile virtq_input_used_t* used   = (volatile virtq_input_used_t*)(void*)(dev->dma_base + 0x1000U);
    const virtio_input_event_t*  events = (const virtio_input_event_t*)(const void*)(dev->dma_base + 0x2000U);

    if (used->idx == dev->last_used_idx) {
        return false;
    }
    vio_dsb();

    uint32_t slot    = (uint32_t)(dev->last_used_idx % qsize);
    uint16_t desc_id = (uint16_t)(used->ring[slot].id % qsize);
    *ev_out          = events[desc_id];
    dev->last_used_idx++;

    /* Recycle event buffer immediately back to QEMU's eventq */
    avail->ring[dev->avail_idx % qsize] = desc_id;
    vio_dsb();
    dev->avail_idx++;
    avail->idx = dev->avail_idx;
    vio_dsb();

    uint32_t isr = vio_mmio_r32(dev->mmio_base, VIRTIO_MMIO_INTERRUPT_STATUS);
    if (isr != 0U) {
        vio_mmio_w32(dev->mmio_base, VIRTIO_MMIO_INTERRUPT_ACK, isr);
    }
    (void)dev->aot_notify_fn(dev->mmio_base, 0);
    return true;
}

/* ---------------- US-QWERTY Linux Evdev & Pointer HID Translator ---------------- */

/* Linux input-event-codes.h US-QWERTY scancodes 0..57 */
static const char EVDEV_MAP_NORMAL[58] = {
    0,    0,   '1', '2',  '3', '4', '5', '6', '7',  '8', '9', '0', '-', '=', '\b', '\t', 'q', 'w', 'e', 'r',
    't',  'y', 'u', 'i',  'o', 'p', '[', ']', '\n', 0,   'a', 's', 'd', 'f', 'g',  'h',  'j', 'k', 'l', ';',
    '\'', '`', 0,   '\\', 'z', 'x', 'c', 'v', 'b',  'n', 'm', ',', '.', '/', 0,    '*',  0,   ' ',
};

static const char EVDEV_MAP_SHIFT[58] = {
    0,   0,   '!', '@', '#', '$', '%', '^', '&',  '*', '(', ')', '_', '+', '\b', '\t', 'Q', 'W', 'E', 'R',
    'T', 'Y', 'U', 'I', 'O', 'P', '{', '}', '\n', 0,   'A', 'S', 'D', 'F', 'G',  'H',  'J', 'K', 'L', ':',
    '"', '~', 0,   '|', 'Z', 'X', 'C', 'V', 'B',  'N', 'M', '<', '>', '?', 0,    '*',  0,   ' ',
};

void nomos_hid_init(nomos_hid_state_t* hid, int32_t screen_w, int32_t screen_h) {
    if (hid == NULL) {
        return;
    }
    vio_zero(hid, sizeof(*hid));
    hid->screen_w = screen_w > 0 ? screen_w : 800;
    hid->screen_h = screen_h > 0 ? screen_h : 600;
    hid->cursor_x = hid->screen_w / 2;
    hid->cursor_y = hid->screen_h / 2;
}

void nomos_hid_begin_frame(nomos_hid_state_t* hid) {
    if (hid != NULL) {
        hid->left_just_pressed = false;
    }
}

void nomos_hid_push_char(nomos_hid_state_t* hid, char c) {
    if (hid == NULL || c == '\0' || hid->key_count >= NOMOS_HID_CHAR_RING) {
        return;
    }
    uint32_t tail       = (hid->key_head + hid->key_count) % NOMOS_HID_CHAR_RING;
    hid->key_ring[tail] = c;
    hid->key_count++;
}

bool nomos_hid_pop_char(nomos_hid_state_t* hid, char* ch_out) {
    if (hid == NULL || ch_out == NULL || hid->key_count == 0U) {
        return false;
    }
    *ch_out       = hid->key_ring[hid->key_head];
    hid->key_head = (hid->key_head + 1U) % NOMOS_HID_CHAR_RING;
    hid->key_count--;
    return true;
}

static int32_t clamp_i32(int32_t v, int32_t lo, int32_t hi) {
    if (v < lo) {
        return lo;
    }
    if (v > hi) {
        return hi;
    }
    return v;
}

void nomos_hid_process_event(nomos_hid_state_t* hid, const virtio_input_event_t* ev) {
    if (hid == NULL || ev == NULL) {
        return;
    }
    if (ev->type == NOMOS_EV_ABS) {
        int32_t raw = clamp_i32((int32_t)ev->value, 0, NOMOS_ABS_MAX);
        if (ev->code == NOMOS_ABS_X) {
            hid->cursor_x = (int32_t)(((int64_t)raw * (int64_t)(hid->screen_w - 1)) / NOMOS_ABS_MAX);
        } else if (ev->code == NOMOS_ABS_Y) {
            hid->cursor_y = (int32_t)(((int64_t)raw * (int64_t)(hid->screen_h - 1)) / NOMOS_ABS_MAX);
        }
        return;
    }

    if (ev->type == NOMOS_EV_REL) {
        int32_t delta = (int32_t)ev->value;
        if (ev->code == NOMOS_REL_X) {
            hid->cursor_x = clamp_i32(hid->cursor_x + delta, 0, hid->screen_w - 1);
        } else if (ev->code == NOMOS_REL_Y) {
            hid->cursor_y = clamp_i32(hid->cursor_y + delta, 0, hid->screen_h - 1);
        }
        return;
    }

    if (ev->type == NOMOS_EV_KEY) {
        bool pressed = (ev->value != 0U);
        if (ev->code == NOMOS_BTN_LEFT) {
            if (pressed && !hid->left_down) {
                hid->left_just_pressed = true;
            }
            hid->left_down = pressed;
            return;
        }
        if (ev->code == NOMOS_BTN_RIGHT) {
            hid->right_down = pressed;
            return;
        }
        if (ev->code == 42U /* KEY_LEFTSHIFT */) {
            hid->shift_l = pressed;
            return;
        }
        if (ev->code == 54U /* KEY_RIGHTSHIFT */) {
            hid->shift_r = pressed;
            return;
        }
        if (ev->code == 29U /* KEY_LEFTCTRL */) {
            hid->ctrl_l = pressed;
            return;
        }
        if (ev->code == 97U /* KEY_RIGHTCTRL */) {
            hid->ctrl_r = pressed;
            return;
        }
        if (ev->code == 58U /* KEY_CAPSLOCK */ && ev->value == 1U) {
            hid->caps_lock = !hid->caps_lock;
            return;
        }
        /* Emit ASCII or navigation keycodes on key press (1) and key repeat (2) */
        if (ev->value == 1U || ev->value == 2U) {
            if (ev->code == 103U /* KEY_UP */) {
                nomos_hid_push_char(hid, (char)NOMOS_HID_KEY_UP);
                return;
            }
            if (ev->code == 108U /* KEY_DOWN */) {
                nomos_hid_push_char(hid, (char)NOMOS_HID_KEY_DOWN);
                return;
            }
            if (ev->code == 105U /* KEY_LEFT */) {
                nomos_hid_push_char(hid, (char)NOMOS_HID_KEY_LEFT);
                return;
            }
            if (ev->code == 106U /* KEY_RIGHT */) {
                nomos_hid_push_char(hid, (char)NOMOS_HID_KEY_RIGHT);
                return;
            }
            if (ev->code == 102U /* KEY_HOME */) {
                nomos_hid_push_char(hid, (char)NOMOS_HID_KEY_HOME);
                return;
            }
            if (ev->code == 107U /* KEY_END */) {
                nomos_hid_push_char(hid, (char)NOMOS_HID_KEY_END);
                return;
            }
            if (ev->code >= 59U && ev->code <= 62U /* F1..F4 -> Workspaces 1..4 */) {
                nomos_hid_push_char(hid, (char)(NOMOS_HID_KEY_WS1 + (ev->code - 59U)));
                return;
            }
            if (ev->code == 63U /* F5 -> Toggle Tiled/Floating WM */) {
                nomos_hid_push_char(hid, (char)NOMOS_HID_KEY_WM_TOGGLE);
                return;
            }
            if (ev->code == 111U /* KEY_DELETE */) {
                nomos_hid_push_char(hid, (char)NOMOS_HID_KEY_DEL_FWD);
                return;
            }
            if (ev->code == 96U /* KEY_KPENTER */) {
                nomos_hid_push_char(hid, '\n');
                return;
            }
            if (ev->code < 58U) {
                bool shifted = hid->shift_l || hid->shift_r;
                bool ctrl    = hid->ctrl_l || hid->ctrl_r;
                char c       = shifted ? EVDEV_MAP_SHIFT[ev->code] : EVDEV_MAP_NORMAL[ev->code];
                if (ctrl) {
                    if (ev->code >= 2U && ev->code <= 5U /* Ctrl+1..4 -> Workspaces 1..4 */) {
                        nomos_hid_push_char(hid, (char)(NOMOS_HID_KEY_WS1 + (ev->code - 2U)));
                        return;
                    }
                    if (ev->code == 43U /* Ctrl+\ -> Toggle Tiled/Floating WM */) {
                        nomos_hid_push_char(hid, (char)NOMOS_HID_KEY_WM_TOGGLE);
                        return;
                    }
                    if (c >= 'a' && c <= 'z') {
                        nomos_hid_push_char(hid, (char)(c - 'a' + 1));
                        return;
                    }
                    if (c >= 'A' && c <= 'Z') {
                        nomos_hid_push_char(hid, (char)(c - 'A' + 1));
                        return;
                    }
                }
                if (hid->caps_lock) {
                    if (c >= 'a' && c <= 'z') {
                        c = (char)(c - 'a' + 'A');
                    } else if (c >= 'A' && c <= 'Z') {
                        c = (char)(c - 'A' + 'a');
                    }
                }
                if (c != 0) {
                    nomos_hid_push_char(hid, c);
                }
            }
        }
    }
}
