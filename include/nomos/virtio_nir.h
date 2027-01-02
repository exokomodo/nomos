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
 * Milestones M2 & M7 — CPU-Portable NIR Bytecode VirtIO-MMIO Drivers & Interactive HID/GPU Engine.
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
#define NOMOS_INPUT_VIRTQ_MAX 64U

/* VirtIO-Input (Linux evdev) Event Types & Codes */
#define NOMOS_EV_SYN 0x00U
#define NOMOS_EV_KEY 0x01U
#define NOMOS_EV_REL 0x02U
#define NOMOS_EV_ABS 0x03U

#define NOMOS_REL_X 0x00U
#define NOMOS_REL_Y 0x01U
#define NOMOS_ABS_X 0x00U
#define NOMOS_ABS_Y 0x01U
#define NOMOS_ABS_MAX 32767

#define NOMOS_BTN_LEFT 0x110U
#define NOMOS_BTN_RIGHT 0x111U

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

#define VIRTIO_BLK_T_IN 0U
#define VIRTIO_BLK_T_OUT 1U

typedef struct virtio_blk_req_hdr {
    uint32_t type; /* 0 = VIRTIO_BLK_T_IN (read), 1 = VIRTIO_BLK_T_OUT (write) */
    uint32_t reserved;
    uint64_t sector;
} virtio_blk_req_hdr_t;

typedef struct virtio_input_event {
    uint16_t type;
    uint16_t code;
    uint32_t value;
} virtio_input_event_t;

/* Signature of AOT-compiled `virtio_probe.nir`: returns ((version << 16) | device_id), or 0 */
typedef int64_t (*nomos_virtio_probe_fn_t)(uintptr_t mmio_cap_base);

/* Signature of AOT-compiled `virtio_notify.nir`: notifies `queue_idx` and returns irq status */
typedef int64_t (*nomos_virtio_notify_fn_t)(uintptr_t mmio_cap_base, int64_t queue_idx);

/* Persistent 60 FPS VirtIO-GPU 2D scanout state */
typedef struct nomos_virtio_gpu_dev {
    bool                     initialized;
    bool                     scanout_bound;
    uintptr_t                mmio_base;
    uint32_t                 width;
    uint32_t                 height;
    uint16_t                 avail_seq;
    uint8_t*                 dma_base;
    nomos_virtio_notify_fn_t aot_notify_fn;
} nomos_virtio_gpu_dev_t;

/* Persistent VirtIO-Input (keyboard / tablet / mouse) eventq state */
typedef struct nomos_virtio_input_dev {
    bool                     initialized;
    uintptr_t                mmio_base;
    uint16_t                 qsize;
    uint16_t                 last_used_idx;
    uint16_t                 avail_idx;
    uint8_t*                 dma_base;
    nomos_virtio_notify_fn_t aot_notify_fn;
} nomos_virtio_input_dev_t;

/* Unified HID translator (US-QWERTY evdev keymap + absolute tablet + relative mouse) */
#define NOMOS_HID_CHAR_RING 64U

/* Single-byte non-printable navigation keycodes emitted by `nomos_hid_process_event` */
#define NOMOS_HID_KEY_UP 0x11
#define NOMOS_HID_KEY_DOWN 0x12
#define NOMOS_HID_KEY_LEFT 0x13
#define NOMOS_HID_KEY_RIGHT 0x14
#define NOMOS_HID_KEY_HOME 0x15
#define NOMOS_HID_KEY_END 0x16
#define NOMOS_HID_KEY_WM_TOGGLE 0x1B
#define NOMOS_HID_KEY_WS1 0x1C
#define NOMOS_HID_KEY_WS2 0x1D
#define NOMOS_HID_KEY_WS3 0x1E
#define NOMOS_HID_KEY_WS4 0x1F
#define NOMOS_HID_KEY_DEL_FWD 0x7F

typedef struct nomos_hid_state {
    int32_t  screen_w;
    int32_t  screen_h;
    int32_t  cursor_x;
    int32_t  cursor_y;
    bool     left_down;
    bool     left_just_pressed;
    bool     right_down;
    bool     shift_l;
    bool     shift_r;
    bool     ctrl_l;
    bool     ctrl_r;
    bool     caps_lock;
    uint32_t key_head;
    uint32_t key_count;
    char     key_ring[NOMOS_HID_CHAR_RING];
} nomos_hid_state_t;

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

/* Executes a synchronous Sector write (`VIRTIO_BLK_T_OUT`) over VirtIO-Blk */
bool nomos_virtio_blk_write_sector(uintptr_t                mmio_base,
                                   uint32_t                 mmio_version,
                                   void*                    dma_arena_16k,
                                   uint64_t                 sector,
                                   const void*              src_512b,
                                   nomos_virtio_notify_fn_t aot_notify_fn);

/* One-shot VirtIO-GPU 2D scanout initializer & frame presenter */
bool nomos_virtio_gpu_present_2d(uintptr_t                mmio_base,
                                 uint32_t                 mmio_version,
                                 void*                    dma_arena_16k,
                                 const uint32_t*          fb_rgba,
                                 uint32_t                 width,
                                 uint32_t                 height,
                                 nomos_virtio_notify_fn_t aot_notify_fn);

/* Stateful 60 FPS VirtIO-GPU 2D scanout driver (init once, flush dirty rects per frame) */
bool nomos_virtio_gpu_init(nomos_virtio_gpu_dev_t*  gpu,
                           uintptr_t                mmio_base,
                           uint32_t                 mmio_version,
                           void*                    dma_arena_16k,
                           const uint32_t*          fb_rgba,
                           uint32_t                 width,
                           uint32_t                 height,
                           nomos_virtio_notify_fn_t aot_notify_fn);

bool nomos_virtio_gpu_flush(nomos_virtio_gpu_dev_t* gpu, uint32_t x, uint32_t y, uint32_t width, uint32_t height);

/* VirtIO-Input (`VIRTIO_DEV_INPUT == 18`) non-blocking eventq driver */
bool nomos_virtio_input_init(nomos_virtio_input_dev_t* dev,
                             uintptr_t                 mmio_base,
                             uint32_t                  mmio_version,
                             void*                     dma_arena_16k,
                             nomos_virtio_notify_fn_t  aot_notify_fn);

bool nomos_virtio_input_poll(nomos_virtio_input_dev_t* dev, virtio_input_event_t* ev_out);

/* Unified HID keymap & pointer translator */
void nomos_hid_init(nomos_hid_state_t* hid, int32_t screen_w, int32_t screen_h);
void nomos_hid_begin_frame(nomos_hid_state_t* hid);
void nomos_hid_process_event(nomos_hid_state_t* hid, const virtio_input_event_t* ev);
void nomos_hid_push_char(nomos_hid_state_t* hid, char c);
bool nomos_hid_pop_char(nomos_hid_state_t* hid, char* ch_out);

#ifdef __cplusplus
}
#endif

#endif /* NOMOS_VIRTIO_NIR_H */
