#ifndef NOMOS_IPC_H
#define NOMOS_IPC_H

#include <nomos/cap.h>
#include <nomos/ndron.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Freestanding C23 Microkernel State: Processes, CSpace, 16 KB Physical Arenas,
 * Async Credit-Bounded Mailbox Channels, Triple-Buffered PublishSlots, and PodRings.
 *
 * Compiles identically into host ASan/UBSan test suites and bare-metal aarch64 EL1.
 */

#define NOMOS_MAX_PROCS 32U
#define NOMOS_CSPACE_SLOTS 64U
#define NOMOS_MAX_ARENAS 96U
#define NOMOS_MAX_CHANNELS 32U
#define NOMOS_CHAN_RING_CAP 8U
#define NOMOS_MSG_MAX_CAPS 4U
#define NOMOS_MAX_SLOTS 8U
#define NOMOS_MAX_POD_RINGS 8U
#define NOMOS_POD_RING_CAP 16U

typedef enum nomos_status {
    NOMOS_OK                 = 0,
    NOMOS_ERR_NULL           = -1,
    NOMOS_ERR_ALIGNMENT      = -2,
    NOMOS_ERR_NO_MEMORY      = -3,
    NOMOS_ERR_BAD_PID        = -4,
    NOMOS_ERR_CAP_INVALID    = -5,
    NOMOS_ERR_CAP_RIGHTS     = -6,
    NOMOS_ERR_NOT_SEALED     = -7,
    NOMOS_ERR_ALREADY_SEALED = -8,
    NOMOS_ERR_WOULD_BLOCK    = -9,
    NOMOS_ERR_EMPTY          = -10,
    NOMOS_ERR_NOT_POD        = -11,
    NOMOS_ERR_INVALID_DRON   = -12,
} nomos_status_t;

typedef enum nomos_xfer_mode {
    NOMOS_XFER_MOVE  = 1, /* Atomic unmap from sender + exclusive RW grant to receiver */
    NOMOS_XFER_SHARE = 2, /* Zero-copy RO broadcast (requires SEALED arena) */
} nomos_xfer_mode_t;

typedef enum nomos_kobj_kind {
    NOMOS_KOBJ_NONE         = 0,
    NOMOS_KOBJ_PROCESS      = 1,
    NOMOS_KOBJ_ARENA        = 2,
    NOMOS_KOBJ_CHAN_EP      = 3,
    NOMOS_KOBJ_PUBLISH_SLOT = 4,
    NOMOS_KOBJ_POD_RING     = 5,
} nomos_kobj_kind_t;

typedef enum nomos_arena_state {
    NOMOS_ARENA_FREE       = 0,
    NOMOS_ARENA_MUTABLE    = 1,
    NOMOS_ARENA_SEALED     = 2,
    NOMOS_ARENA_SLOT_OWNED = 3,
} nomos_arena_state_t;

typedef struct nomos_cspace_entry {
    uint8_t  obj_kind;
    uint8_t  side; /* For CHAN_EP: 0 or 1 */
    uint16_t rights;
    uint32_t obj_id;
    uint32_t generation;
} nomos_cspace_entry_t;

typedef struct nomos_process {
    bool                 active;
    uint32_t             pid;
    uint32_t             parent_pid;
    char                 name[24];
    nomos_cspace_entry_t cspace[NOMOS_CSPACE_SLOTS];
} nomos_process_t;

typedef struct nomos_arena_desc {
    uint8_t  state;
    uint32_t owner_pid; /* Valid when state == MUTABLE */
    uint32_t ref_count;
    uint8_t* phys_base; /* 16 KB-aligned backing slab */
} nomos_arena_desc_t;

typedef struct nomos_chan_item {
    uint32_t             arena_id;
    uint8_t              xfer_mode;
    uint8_t              cap_count;
    nomos_cspace_entry_t transferred_caps[NOMOS_MSG_MAX_CAPS];
} nomos_chan_item_t;

typedef struct nomos_chan_queue {
    uint32_t          head;
    uint32_t          count;
    uint32_t          credit_limit;
    nomos_chan_item_t items[NOMOS_CHAN_RING_CAP];
} nomos_chan_queue_t;

typedef struct nomos_channel {
    bool     active;
    uint32_t ep_ref_count;
    /* dir[0]: ep 0 sends -> ep 1 receives; dir[1]: ep 1 sends -> ep 0 receives */
    nomos_chan_queue_t dir[2];
} nomos_channel_t;

/* Triple-buffered 1-Writer / N-Reader zero-copy snapshot slot */
typedef struct nomos_publish_slot {
    bool     active;
    uint32_t buf_arenas[3];
    uint8_t  front_idx;   /* Latest published immutable snapshot */
    uint8_t  staging_idx; /* Writer's private mutable buffer */
    uint8_t  spare_idx;   /* Ready rotation buffer */
    uint64_t generation;
} nomos_publish_slot_t;

/* Offset-free POD-only 1-Writer / N-Reader ringbuffer */
typedef struct nomos_pod_ring {
    bool     active;
    uint64_t write_seq;
    uint32_t elem_bytes[NOMOS_POD_RING_CAP];
    uint8_t  slots[NOMOS_POD_RING_CAP][256];
} nomos_pod_ring_t;

typedef struct nomos_ipc_msg {
    nomos_cap_t arena_cap;
    const void* arena_ro_ptr;
    void*       arena_rw_ptr;
    uint8_t     cap_count;
    nomos_cap_t caps[NOMOS_MSG_MAX_CAPS];
} nomos_ipc_msg_t;

typedef struct nomos_kernel {
    uint8_t*             slab_pool_base;
    uint32_t             slab_count;
    nomos_process_t      procs[NOMOS_MAX_PROCS];
    nomos_arena_desc_t   arenas[NOMOS_MAX_ARENAS];
    nomos_channel_t      channels[NOMOS_MAX_CHANNELS];
    nomos_publish_slot_t slots[NOMOS_MAX_SLOTS];
    nomos_pod_ring_t     pod_rings[NOMOS_MAX_POD_RINGS];
} nomos_kernel_t;

/* Kernel bootstrap & process spawn (replaces POSIX fork+exec completely) */
nomos_status_t
nomos_kernel_init(nomos_kernel_t* k, void* slab_pool_16k_aligned, uint32_t slab_count, uint32_t* root_pid_out);

nomos_status_t nomos_sys_spawn(nomos_kernel_t*   k,
                               uint32_t          parent_pid,
                               const char*       name,
                               nomos_cap_t       bootstrap_arena_cap,
                               nomos_xfer_mode_t bootstrap_mode,
                               uint32_t*         child_pid_out,
                               nomos_cap_t*      child_proc_cap_out,
                               nomos_cap_t*      child_boot_arena_cap_out);

/* Capability attenuation & revocation */
nomos_status_t nomos_sys_cap_derive(
    nomos_kernel_t* k, uint32_t pid, nomos_cap_t src_cap, uint16_t reduced_rights_mask, nomos_cap_t* derived_out);

nomos_status_t nomos_sys_cap_drop(nomos_kernel_t* k, uint32_t pid, nomos_cap_t cap);

/* 16 KB Arena allocation, mapping & permanent read-only sealing */
nomos_status_t nomos_sys_arena_create(nomos_kernel_t* k, uint32_t pid, nomos_cap_t* arena_cap_out, void** rw_ptr_out);

nomos_status_t
nomos_sys_arena_map(nomos_kernel_t* k, uint32_t pid, nomos_cap_t arena_cap, bool want_write, void** ptr_out);

nomos_status_t nomos_sys_arena_seal(nomos_kernel_t* k, uint32_t pid, nomos_cap_t* arena_cap_inout);

/* Deadlock-free asynchronous bidirectional mailbox channels */
nomos_status_t nomos_sys_chan_create(
    nomos_kernel_t* k, uint32_t pid, uint32_t credit_limit, nomos_cap_t* ep_a_out, nomos_cap_t* ep_b_out);

nomos_status_t nomos_sys_chan_grant_ep(
    nomos_kernel_t* k, uint32_t src_pid, nomos_cap_t ep_cap, uint32_t dst_pid, nomos_cap_t* dst_ep_cap_out);

nomos_status_t nomos_sys_chan_send(nomos_kernel_t*    k,
                                   uint32_t           sender_pid,
                                   nomos_cap_t        chan_ep_cap,
                                   nomos_cap_t        arena_cap,
                                   nomos_xfer_mode_t  mode,
                                   const nomos_cap_t* attached_caps,
                                   uint8_t            attached_cap_count);

nomos_status_t
nomos_sys_chan_recv(nomos_kernel_t* k, uint32_t recv_pid, nomos_cap_t chan_ep_cap, nomos_ipc_msg_t* msg_out);

/* Triple-buffered PublishSlot (1 Writer Cap, N Reader Caps over rich DRON v2 trees) */
nomos_status_t
nomos_sys_slot_create(nomos_kernel_t* k, uint32_t pid, nomos_cap_t* write_cap_out, nomos_cap_t* read_cap_out);

nomos_status_t nomos_sys_slot_share_reader(
    nomos_kernel_t* k, uint32_t src_pid, nomos_cap_t read_cap, uint32_t dst_pid, nomos_cap_t* dst_read_cap_out);

nomos_status_t
nomos_sys_slot_staging_ptr(nomos_kernel_t* k, uint32_t pid, nomos_cap_t write_cap, void** rw_staging_out);

nomos_status_t nomos_sys_slot_publish(nomos_kernel_t* k, uint32_t pid, nomos_cap_t write_cap, uint64_t* new_gen_out);

nomos_status_t nomos_sys_slot_read_latest(
    nomos_kernel_t* k, uint32_t pid, nomos_cap_t read_cap, const void** ro_arena_out, uint64_t* gen_out);

/* Offset-free POD-only Ring (1 Writer Cap, N Reader Caps; rejects non-POD DRON!) */
nomos_status_t
nomos_sys_pod_ring_create(nomos_kernel_t* k, uint32_t pid, nomos_cap_t* write_cap_out, nomos_cap_t* read_cap_out);

nomos_status_t nomos_sys_pod_ring_push_dron(
    nomos_kernel_t* k, uint32_t pid, nomos_cap_t write_cap, const void* pod_dron_arena, uint64_t* seq_out);

nomos_status_t nomos_sys_pod_ring_read_latest(
    nomos_kernel_t* k, uint32_t pid, nomos_cap_t read_cap, const void** ro_pod_dron_out, uint64_t* seq_out);

#ifdef __cplusplus
}
#endif

#endif /* NOMOS_IPC_H */
