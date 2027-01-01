#ifndef NOMOS_VIRTIO_NIR_H
#define NOMOS_VIRTIO_NIR_H

#include <nomos/nir.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Milestone M2 — CPU-Portable NIR Bytecode VirtIO-MMIO Drivers & Virtqueue Engine.
 *
 * Drivers are authored and distributed as capability-checked `.nir` (`NIR_MOD_DRIVER`)
 * bytecode packages using `NIR_OP_HW_MMIO_LOAD32` / `NIR_OP_HW_MMIO_STORE32`, verified
 * and AOT-compiled at install/boot time by `compilerd` into strict W^X CodeArenas.
 */

/* OASIS VirtIO MMIO Register Offsets */
#define VIRTIO_MMIO_MAGIC_VALUE 0x000U
#define VIRTIO_MMIO_VERSION 0x004U
#define VIRTIO_MMIO_DEVICE_ID 0x008U
#define VIRTIO_MMIO_VENDOR_ID 0x00CU
#define VIRTIO_MMIO_DEVICE_FEATURES 0x010U
#define VIRTIO_MMIO_DRIVER_FEATURES 0x020U
#define VIRTIO_MMIO_GUEST_PAGE_SIZE 0x028U /* v1 legacy */
#define VIRTIO_MMIO_QUEUE_SEL 0x030U
#define VIRTIO_MMIO_QUEUE_NUM_MAX 0x034U
#define VIRTIO_MMIO_QUEUE_NUM 0x038U
#define VIRTIO_MMIO_QUEUE_ALIGN 0x03CU /* v1 legacy */
#define VIRTIO_MMIO_QUEUE_PFN 0x040U   /* v1 legacy */
#define VIRTIO_MMIO_QUEUE_READY 0x044U /* v2 modern */
#define VIRTIO_MMIO_QUEUE_NOTIFY 0x050U
#define VIRTIO_MMIO_INTERRUPT_STATUS 0x060U
#define VIRTIO_MMIO_INTERRUPT_ACK 0x064U
#define VIRTIO_MMIO_STATUS 0x070U
#define VIRTIO_MMIO_QUEUE_DESC_LOW 0x080U
#define VIRTIO_MMIO_QUEUE_DESC_HIGH 0x084U
#define VIRTIO_MMIO_QUEUE_AVAIL_LOW 0x090U
#define VIRTIO_MMIO_QUEUE_AVAIL_HIGH 0x094U
#define VIRTIO_MMIO_QUEUE_USED_LOW 0x0A0U
#define VIRTIO_MMIO_QUEUE_USED_HIGH 0x0A4U

#define VIRTIO_MAGIC_LE 0x74726976U /* "virt" */

/* VirtIO Device IDs */
#define VIRTIO_DEV_NET 1U
#define VIRTIO_DEV_BLK 2U
#define VIRTIO_DEV_GPU 16U
#define VIRTIO_DEV_INPUT 18U

/* VirtIO Device Status Bits */
#define VIRTIO_STATUS_ACKNOWLEDGE 1U
#define VIRTIO_STATUS_DRIVER 2U
#define VIRTIO_STATUS_DRIVER_OK 4U
#define VIRTIO_STATUS_FEATURES_OK 8U

/* Virtqueue Descriptor Flags */
#define VIRTQ_DESC_F_NEXT 1U
#define VIRTQ_DESC_F_WRITE 2U

#define NOMOS_VIRTQ_SIZE 8U

typedef struct virtq_desc {
    uint64_t addr;
    uint32_t len;
    uint16_t flags;
    uint16_t next;
} virtq_desc_t;

typedef struct virtq_avail {
    uint16_t flags;
    uint16_t idx;
    uint16_t ring[NOMOS_VIRTQ_SIZE];
    uint16_t used_event;
} virtq_avail_t;

typedef struct virtq_used_elem {
    uint32_t id;
    uint32_t len;
} virtq_used_elem_t;

typedef struct virtq_used {
    uint16_t          flags;
    uint16_t          idx;
    virtq_used_elem_t ring[NOMOS_VIRTQ_SIZE];
    uint16_t          avail_event;
} virtq_used_t;

typedef struct virtio_blk_req_hdr {
    uint32_t type; /* 0 = VIRTIO_BLK_T_IN (read) */
    uint32_t reserved;
    uint64_t sector;
} virtio_blk_req_hdr_t;

/* Signature of AOT-compiled `virtio_probe.nir`: returns ((version << 16) | device_id), or 0 */
typedef int64_t (*nomos_virtio_probe_fn_t)(uintptr_t mmio_cap_base);

/* Signature of AOT-compiled `virtio_notify.nir`: notifies `queue_idx` and returns irq status */
typedef int64_t (*nomos_virtio_notify_fn_t)(uintptr_t mmio_cap_base, int64_t queue_idx);

/* Constructs portable `.nir` bytecode for VirtIO-MMIO bus probing & status handshake */
nir_status_t nomos_build_virtio_probe_nir(nir_module_t* out_mod);

/* Constructs portable `.nir` bytecode for VirtIO-MMIO queue notification & IRQ ack */
nir_status_t nomos_build_virtio_notify_nir(nir_module_t* out_mod);

/* Executes a synchronous Sector read over VirtIO-Blk using a 16 KB DMA Arena & AOT notify fn */
bool nomos_virtio_blk_read_sector(uintptr_t                mmio_base,
                                  uint32_t                 mmio_version,
                                  void*                    dma_arena_16k,
                                  uint64_t                 sector,
                                  void*                    dst_512b,
                                  nomos_virtio_notify_fn_t aot_notify_fn);

/* Initializes a VirtIO-GPU 2D scanout resource and flushes a rendered RGBA8888 framebuffer */
bool nomos_virtio_gpu_present_2d(uintptr_t                mmio_base,
                                 uint32_t                 mmio_version,
                                 void*                    dma_arena_16k,
                                 const uint32_t*          fb_rgba,
                                 uint32_t                 width,
                                 uint32_t                 height,
                                 nomos_virtio_notify_fn_t aot_notify_fn);

#ifdef __cplusplus
}
#endif

#endif /* NOMOS_VIRTIO_NIR_H */
