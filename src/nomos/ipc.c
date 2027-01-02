#include <nomos/ipc.h>

static void k_zero(void* dst, size_t n) {
    uint8_t* p = (uint8_t*)dst;
    for (size_t i = 0; i < n; ++i) {
        p[i] = 0;
    }
}

static void k_copy(void* dst, const void* src, size_t n) {
    uint8_t*       d = (uint8_t*)dst;
    const uint8_t* s = (const uint8_t*)src;
    for (size_t i = 0; i < n; ++i) {
        d[i] = s[i];
    }
}

static void k_copy_name(char dst[24], const char* src) {
    size_t i = 0;
    if (src != NULL) {
        while (i < 23U && src[i] != '\0') {
            dst[i] = src[i];
            ++i;
        }
    }
    while (i < 24U) {
        dst[i++] = '\0';
    }
}

static nomos_process_t* get_proc(nomos_kernel_t* k, uint32_t pid) {
    if (k == NULL || pid == 0U || pid >= NOMOS_MAX_PROCS || !k->procs[pid].active) {
        return NULL;
    }
    return &k->procs[pid];
}

static nomos_status_t cspace_install(
    nomos_process_t* proc, uint8_t obj_kind, uint32_t obj_id, uint8_t side, uint16_t rights, nomos_cap_t* cap_out) {
    for (uint32_t s = 1U; s < NOMOS_CSPACE_SLOTS; ++s) {
        if (proc->cspace[s].obj_kind == (uint8_t)NOMOS_KOBJ_NONE) {
            uint32_t gen = proc->cspace[s].generation + 1U;
            if (gen == 0U) {
                gen = 1U;
            }
            proc->cspace[s].obj_kind   = obj_kind;
            proc->cspace[s].obj_id     = obj_id;
            proc->cspace[s].side       = side;
            proc->cspace[s].rights     = rights;
            proc->cspace[s].generation = gen;
            *cap_out                   = nomos_cap_make(s, gen, rights);
            return NOMOS_OK;
        }
    }
    return NOMOS_ERR_NO_MEMORY;
}

static nomos_status_t cspace_lookup(nomos_process_t*       proc,
                                    nomos_cap_t            cap,
                                    uint8_t                expected_kind,
                                    uint16_t               required_rights,
                                    nomos_cspace_entry_t** entry_out) {
    uint32_t slot          = nomos_cap_slot(cap);
    uint32_t gen           = nomos_cap_gen(cap);
    uint16_t handle_rights = nomos_cap_rights(cap);
    if (slot == 0U || slot >= NOMOS_CSPACE_SLOTS) {
        return NOMOS_ERR_CAP_INVALID;
    }
    nomos_cspace_entry_t* e = &proc->cspace[slot];
    if (e->obj_kind == (uint8_t)NOMOS_KOBJ_NONE || e->generation != gen) {
        return NOMOS_ERR_CAP_INVALID;
    }
    if (expected_kind != (uint8_t)NOMOS_KOBJ_NONE && e->obj_kind != expected_kind) {
        return NOMOS_ERR_CAP_INVALID;
    }
    uint16_t effective = (uint16_t)(e->rights & handle_rights);
    if ((effective & required_rights) != required_rights) {
        return NOMOS_ERR_CAP_RIGHTS;
    }
    *entry_out = e;
    return NOMOS_OK;
}

static void cspace_clear_slot(nomos_process_t* proc, uint32_t slot) {
    proc->cspace[slot].obj_kind = (uint8_t)NOMOS_KOBJ_NONE;
    proc->cspace[slot].obj_id   = 0U;
    proc->cspace[slot].side     = 0U;
    proc->cspace[slot].rights   = 0U;
    proc->cspace[slot].generation++;
}

static nomos_status_t alloc_raw_arena(nomos_kernel_t* k, uint8_t state, uint32_t* id_out) {
    for (uint32_t i = 0U; i < k->slab_count; ++i) {
        if (k->arenas[i].state == (uint8_t)NOMOS_ARENA_FREE) {
            k->arenas[i].state     = state;
            k->arenas[i].owner_pid = 0U;
            k->arenas[i].ref_count = 1U;
            k_zero(k->arenas[i].phys_base, NDRON_ARENA_QUANTUM);
            *id_out = i;
            return NOMOS_OK;
        }
    }
    return NOMOS_ERR_NO_MEMORY;
}

nomos_status_t
nomos_kernel_init(nomos_kernel_t* k, void* slab_pool_16k_aligned, uint32_t slab_count, uint32_t* root_pid_out) {
    if (k == NULL || slab_pool_16k_aligned == NULL) {
        return NOMOS_ERR_NULL;
    }
    if (((uintptr_t)slab_pool_16k_aligned & (NDRON_ARENA_QUANTUM - 1U)) != 0U) {
        return NOMOS_ERR_ALIGNMENT;
    }
    if (slab_count == 0U) {
        return NOMOS_ERR_NO_MEMORY;
    }
    if (slab_count > NOMOS_MAX_ARENAS) {
        slab_count = NOMOS_MAX_ARENAS;
    }
    k_zero(k, sizeof(*k));
    k->slab_pool_base = (uint8_t*)slab_pool_16k_aligned;
    k->slab_count     = slab_count;
    for (uint32_t i = 0U; i < slab_count; ++i) {
        k->arenas[i].state     = (uint8_t)NOMOS_ARENA_FREE;
        k->arenas[i].phys_base = k->slab_pool_base + ((size_t)i * NDRON_ARENA_QUANTUM);
    }

    /* PID 1: root supervisor ("init") */
    k->procs[1].active     = true;
    k->procs[1].pid        = 1U;
    k->procs[1].parent_pid = 0U;
    k_copy_name(k->procs[1].name, "init");
    if (root_pid_out != NULL) {
        *root_pid_out = 1U;
    }
    return NOMOS_OK;
}

nomos_status_t nomos_sys_spawn(nomos_kernel_t*   k,
                               uint32_t          parent_pid,
                               const char*       name,
                               nomos_cap_t       bootstrap_arena_cap,
                               nomos_xfer_mode_t bootstrap_mode,
                               uint32_t*         child_pid_out,
                               nomos_cap_t*      child_proc_cap_out,
                               nomos_cap_t*      child_boot_arena_cap_out) {
    nomos_process_t* parent = get_proc(k, parent_pid);
    if (parent == NULL || child_pid_out == NULL) {
        return NOMOS_ERR_BAD_PID;
    }

    uint32_t child_pid = 0U;
    for (uint32_t p = 2U; p < NOMOS_MAX_PROCS; ++p) {
        if (!k->procs[p].active) {
            child_pid = p;
            break;
        }
    }
    if (child_pid == 0U) {
        return NOMOS_ERR_NO_MEMORY;
    }

    nomos_cspace_entry_t* boot_entry = NULL;
    uint32_t              boot_slot  = nomos_cap_slot(bootstrap_arena_cap);
    if (bootstrap_arena_cap != NOMOS_CAP_INVALID) {
        uint16_t       req = (bootstrap_mode == NOMOS_XFER_MOVE) ? NOMOS_RIGHT_MOVE : NOMOS_RIGHT_READ;
        nomos_status_t st  = cspace_lookup(parent, bootstrap_arena_cap, NOMOS_KOBJ_ARENA, req, &boot_entry);
        if (st != NOMOS_OK) {
            return st;
        }
        if (bootstrap_mode == NOMOS_XFER_SHARE && k->arenas[boot_entry->obj_id].state != (uint8_t)NOMOS_ARENA_SEALED) {
            return NOMOS_ERR_NOT_SEALED;
        }
    }

    nomos_process_t* child = &k->procs[child_pid];
    k_zero(child, sizeof(*child));
    child->active     = true;
    child->pid        = child_pid;
    child->parent_pid = parent_pid;
    k_copy_name(child->name, name);

    if (boot_entry != NULL) {
        uint32_t aid = boot_entry->obj_id;
        uint16_t child_rights =
            (bootstrap_mode == NOMOS_XFER_MOVE && k->arenas[aid].state == (uint8_t)NOMOS_ARENA_MUTABLE)
                ? NOMOS_RIGHTS_ARENA_OWNER
                : NOMOS_RIGHTS_ARENA_SEALED;
        nomos_cap_t child_arena_cap = NOMOS_CAP_INVALID;
        cspace_install(child, NOMOS_KOBJ_ARENA, aid, 0U, child_rights, &child_arena_cap);
        if (bootstrap_mode == NOMOS_XFER_MOVE) {
            k->arenas[aid].owner_pid = child_pid;
            cspace_clear_slot(parent, boot_slot);
        } else {
            k->arenas[aid].ref_count++;
        }
        if (child_boot_arena_cap_out != NULL) {
            *child_boot_arena_cap_out = child_arena_cap;
        }
    } else if (child_boot_arena_cap_out != NULL) {
        *child_boot_arena_cap_out = NOMOS_CAP_INVALID;
    }

    if (child_proc_cap_out != NULL) {
        nomos_status_t pst = cspace_install(
            parent, NOMOS_KOBJ_PROCESS, child_pid, 0U, NOMOS_RIGHT_READ | NOMOS_RIGHT_WRITE, child_proc_cap_out);
        if (pst != NOMOS_OK) {
            child->active = false;
            return pst;
        }
    }
    *child_pid_out = child_pid;
    return NOMOS_OK;
}

nomos_status_t nomos_sys_cap_derive(
    nomos_kernel_t* k, uint32_t pid, nomos_cap_t src_cap, uint16_t reduced_rights_mask, nomos_cap_t* derived_out) {
    nomos_process_t* proc = get_proc(k, pid);
    if (proc == NULL || derived_out == NULL) {
        return NOMOS_ERR_BAD_PID;
    }
    nomos_cspace_entry_t* e  = NULL;
    nomos_status_t        st = cspace_lookup(proc, src_cap, NOMOS_KOBJ_NONE, NOMOS_RIGHT_DERIVE, &e);
    if (st != NOMOS_OK) {
        return st;
    }
    uint16_t cur = (uint16_t)(e->rights & nomos_cap_rights(src_cap));
    /* Rights can ONLY shrink, never grow */
    if ((reduced_rights_mask & ~cur) != 0U) {
        return NOMOS_ERR_CAP_RIGHTS;
    }
    st = cspace_install(proc, e->obj_kind, e->obj_id, e->side, reduced_rights_mask, derived_out);
    if (st == NOMOS_OK) {
        if (e->obj_kind == (uint8_t)NOMOS_KOBJ_ARENA) {
            k->arenas[e->obj_id].ref_count++;
        } else if (e->obj_kind == (uint8_t)NOMOS_KOBJ_CHAN_EP) {
            k->channels[e->obj_id].ep_ref_count++;
        }
    }
    return st;
}

static void drop_arena_ref(nomos_kernel_t* k, uint32_t aid) {
    if (aid < NOMOS_MAX_ARENAS && k->arenas[aid].ref_count > 0U) {
        k->arenas[aid].ref_count--;
        if (k->arenas[aid].ref_count == 0U && k->arenas[aid].state != (uint8_t)NOMOS_ARENA_SLOT_OWNED) {
            k->arenas[aid].state     = (uint8_t)NOMOS_ARENA_FREE;
            k->arenas[aid].owner_pid = 0U;
        }
    }
}

nomos_status_t nomos_sys_cap_drop(nomos_kernel_t* k, uint32_t pid, nomos_cap_t cap) {
    nomos_process_t* proc = get_proc(k, pid);
    if (proc == NULL) {
        return NOMOS_ERR_BAD_PID;
    }
    nomos_cspace_entry_t* e  = NULL;
    nomos_status_t        st = cspace_lookup(proc, cap, NOMOS_KOBJ_NONE, 0U, &e);
    if (st != NOMOS_OK) {
        return st;
    }
    if (e->obj_kind == (uint8_t)NOMOS_KOBJ_ARENA) {
        drop_arena_ref(k, e->obj_id);
    } else if (e->obj_kind == (uint8_t)NOMOS_KOBJ_CHAN_EP) {
        uint32_t cid = e->obj_id;
        if (cid < NOMOS_MAX_CHANNELS && k->channels[cid].ep_ref_count > 0U) {
            k->channels[cid].ep_ref_count--;
            if (k->channels[cid].ep_ref_count == 0U) {
                for (uint32_t d = 0U; d < 2U; ++d) {
                    nomos_chan_queue_t* q = &k->channels[cid].dir[d];
                    for (uint32_t m = 0U; m < q->count; ++m) {
                        uint32_t idx = (q->head + m) % NOMOS_CHAN_RING_CAP;
                        drop_arena_ref(k, q->items[idx].arena_id);
                    }
                }
                k->channels[cid].active = false;
            }
        }
    }
    cspace_clear_slot(proc, nomos_cap_slot(cap));
    return NOMOS_OK;
}

nomos_status_t nomos_sys_arena_create(nomos_kernel_t* k, uint32_t pid, nomos_cap_t* arena_cap_out, void** rw_ptr_out) {
    nomos_process_t* proc = get_proc(k, pid);
    if (proc == NULL || arena_cap_out == NULL) {
        return NOMOS_ERR_BAD_PID;
    }
    uint32_t       aid = 0U;
    nomos_status_t st  = alloc_raw_arena(k, NOMOS_ARENA_MUTABLE, &aid);
    if (st != NOMOS_OK) {
        return st;
    }
    k->arenas[aid].owner_pid = pid;
    st = cspace_install(proc, NOMOS_KOBJ_ARENA, aid, 0U, NOMOS_RIGHTS_ARENA_OWNER, arena_cap_out);
    if (st != NOMOS_OK) {
        k->arenas[aid].state = (uint8_t)NOMOS_ARENA_FREE;
        return st;
    }
    if (rw_ptr_out != NULL) {
        *rw_ptr_out = k->arenas[aid].phys_base;
    }
    return NOMOS_OK;
}

nomos_status_t
nomos_sys_arena_map(nomos_kernel_t* k, uint32_t pid, nomos_cap_t arena_cap, bool want_write, void** ptr_out) {
    nomos_process_t* proc = get_proc(k, pid);
    if (proc == NULL || ptr_out == NULL) {
        return NOMOS_ERR_BAD_PID;
    }
    uint16_t              req = (uint16_t)(NOMOS_RIGHT_READ | (want_write ? NOMOS_RIGHT_WRITE : 0U));
    nomos_cspace_entry_t* e   = NULL;
    nomos_status_t        st  = cspace_lookup(proc, arena_cap, NOMOS_KOBJ_ARENA, req, &e);
    if (st != NOMOS_OK) {
        return st;
    }
    nomos_arena_desc_t* ad = &k->arenas[e->obj_id];
    if (want_write && (ad->state != (uint8_t)NOMOS_ARENA_MUTABLE || ad->owner_pid != pid)) {
        return NOMOS_ERR_CAP_RIGHTS;
    }
    *ptr_out = ad->phys_base;
    return NOMOS_OK;
}

nomos_status_t nomos_sys_arena_seal(nomos_kernel_t* k, uint32_t pid, nomos_cap_t* arena_cap_inout) {
    nomos_process_t* proc = get_proc(k, pid);
    if (proc == NULL || arena_cap_inout == NULL) {
        return NOMOS_ERR_BAD_PID;
    }
    nomos_cspace_entry_t* e  = NULL;
    nomos_status_t        st = cspace_lookup(proc, *arena_cap_inout, NOMOS_KOBJ_ARENA, NOMOS_RIGHT_SEAL, &e);
    if (st != NOMOS_OK) {
        return st;
    }
    nomos_arena_desc_t* ad = &k->arenas[e->obj_id];
    if (ad->state == (uint8_t)NOMOS_ARENA_SEALED) {
        return NOMOS_ERR_ALREADY_SEALED;
    }
    /* If arena holds a DRON v2 payload, verify structural integrity and mark NDRON_FLAG_SEALED */
    ndron_header_t* hdr = (ndron_header_t*)(void*)ad->phys_base;
    if (hdr->magic == NDRON_MAGIC) {
        if (ndron_validate(ad->phys_base, NDRON_ARENA_QUANTUM) != NDRON_OK) {
            return NOMOS_ERR_INVALID_DRON;
        }
        hdr->flags |= NDRON_FLAG_SEALED;
    }
    ad->state        = (uint8_t)NOMOS_ARENA_SEALED;
    ad->owner_pid    = 0U;
    e->rights        = (uint16_t)(e->rights & ~(NOMOS_RIGHT_WRITE | NOMOS_RIGHT_SEAL | NOMOS_RIGHT_MOVE));
    *arena_cap_inout = nomos_cap_make(nomos_cap_slot(*arena_cap_inout), e->generation, e->rights);
    return NOMOS_OK;
}

nomos_status_t nomos_sys_chan_create(
    nomos_kernel_t* k, uint32_t pid, uint32_t credit_limit, nomos_cap_t* ep_a_out, nomos_cap_t* ep_b_out) {
    nomos_process_t* proc = get_proc(k, pid);
    if (proc == NULL || ep_a_out == NULL || ep_b_out == NULL) {
        return NOMOS_ERR_BAD_PID;
    }
    if (credit_limit == 0U || credit_limit > NOMOS_CHAN_RING_CAP) {
        credit_limit = NOMOS_CHAN_RING_CAP;
    }
    uint32_t cid = NOMOS_MAX_CHANNELS;
    for (uint32_t i = 0U; i < NOMOS_MAX_CHANNELS; ++i) {
        if (!k->channels[i].active) {
            cid = i;
            break;
        }
    }
    if (cid == NOMOS_MAX_CHANNELS) {
        return NOMOS_ERR_NO_MEMORY;
    }
    k_zero(&k->channels[cid], sizeof(k->channels[cid]));
    k->channels[cid].active              = true;
    k->channels[cid].ep_ref_count        = 2U;
    k->channels[cid].dir[0].credit_limit = credit_limit;
    k->channels[cid].dir[1].credit_limit = credit_limit;

    uint16_t       ep_rights = NOMOS_RIGHT_SEND | NOMOS_RIGHT_RECV | NOMOS_RIGHT_MOVE | NOMOS_RIGHT_DERIVE;
    nomos_status_t st        = cspace_install(proc, NOMOS_KOBJ_CHAN_EP, cid, 0U, ep_rights, ep_a_out);
    if (st != NOMOS_OK) {
        k->channels[cid].active = false;
        return st;
    }
    st = cspace_install(proc, NOMOS_KOBJ_CHAN_EP, cid, 1U, ep_rights, ep_b_out);
    if (st != NOMOS_OK) {
        cspace_clear_slot(proc, nomos_cap_slot(*ep_a_out));
        k->channels[cid].active = false;
        return st;
    }
    return NOMOS_OK;
}

nomos_status_t nomos_sys_chan_grant_ep(
    nomos_kernel_t* k, uint32_t src_pid, nomos_cap_t ep_cap, uint32_t dst_pid, nomos_cap_t* dst_ep_cap_out) {
    nomos_process_t* src = get_proc(k, src_pid);
    nomos_process_t* dst = get_proc(k, dst_pid);
    if (src == NULL || dst == NULL || dst_ep_cap_out == NULL) {
        return NOMOS_ERR_BAD_PID;
    }
    nomos_cspace_entry_t* e  = NULL;
    nomos_status_t        st = cspace_lookup(src, ep_cap, NOMOS_KOBJ_CHAN_EP, NOMOS_RIGHT_MOVE, &e);
    if (st != NOMOS_OK) {
        return st;
    }
    uint16_t rights = (uint16_t)(e->rights & nomos_cap_rights(ep_cap));
    st              = cspace_install(dst, NOMOS_KOBJ_CHAN_EP, e->obj_id, e->side, rights, dst_ep_cap_out);
    if (st != NOMOS_OK) {
        return st;
    }
    cspace_clear_slot(src, nomos_cap_slot(ep_cap));
    return NOMOS_OK;
}

nomos_status_t nomos_sys_chan_send(nomos_kernel_t*    k,
                                   uint32_t           sender_pid,
                                   nomos_cap_t        chan_ep_cap,
                                   nomos_cap_t        arena_cap,
                                   nomos_xfer_mode_t  mode,
                                   const nomos_cap_t* attached_caps,
                                   uint8_t            attached_cap_count) {
    nomos_process_t* sender = get_proc(k, sender_pid);
    if (sender == NULL) {
        return NOMOS_ERR_BAD_PID;
    }
    if (attached_cap_count > NOMOS_MSG_MAX_CAPS) {
        return NOMOS_ERR_NO_MEMORY;
    }
    nomos_cspace_entry_t* ep = NULL;
    nomos_status_t        st = cspace_lookup(sender, chan_ep_cap, NOMOS_KOBJ_CHAN_EP, NOMOS_RIGHT_SEND, &ep);
    if (st != NOMOS_OK) {
        return st;
    }
    uint16_t              req_arena_rights = (mode == NOMOS_XFER_MOVE) ? NOMOS_RIGHT_MOVE : NOMOS_RIGHT_READ;
    nomos_cspace_entry_t* ae               = NULL;
    st                                     = cspace_lookup(sender, arena_cap, NOMOS_KOBJ_ARENA, req_arena_rights, &ae);
    if (st != NOMOS_OK) {
        return st;
    }
    uint32_t aid = ae->obj_id;
    if (mode == NOMOS_XFER_SHARE && k->arenas[aid].state != (uint8_t)NOMOS_ARENA_SEALED) {
        return NOMOS_ERR_NOT_SEALED;
    }

    /* Validate all attached capabilities upfront so transfer is 100% atomic */
    nomos_cspace_entry_t* att_entries[NOMOS_MSG_MAX_CAPS];
    for (uint8_t i = 0U; i < attached_cap_count; ++i) {
        st = cspace_lookup(sender, attached_caps[i], NOMOS_KOBJ_NONE, 0U, &att_entries[i]);
        if (st != NOMOS_OK) {
            return st;
        }
    }

    nomos_chan_queue_t* q = &k->channels[ep->obj_id].dir[ep->side];
    if (q->count >= q->credit_limit) {
        return NOMOS_ERR_WOULD_BLOCK;
    }

    uint32_t           tail = (q->head + q->count) % NOMOS_CHAN_RING_CAP;
    nomos_chan_item_t* item = &q->items[tail];
    k_zero(item, sizeof(*item));
    item->arena_id  = aid;
    item->xfer_mode = (uint8_t)mode;
    item->cap_count = attached_cap_count;

    for (uint8_t i = 0U; i < attached_cap_count; ++i) {
        item->transferred_caps[i] = *att_entries[i];
        item->transferred_caps[i].rights &= nomos_cap_rights(attached_caps[i]);
        if (att_entries[i]->obj_kind == (uint8_t)NOMOS_KOBJ_ARENA) {
            k->arenas[att_entries[i]->obj_id].ref_count++;
        } else if (att_entries[i]->obj_kind == (uint8_t)NOMOS_KOBJ_CHAN_EP) {
            k->channels[att_entries[i]->obj_id].ep_ref_count++;
        }
    }

    /* Atomic ownership transition: sender loses mutable access immediately */
    if (mode == NOMOS_XFER_MOVE) {
        k->arenas[aid].owner_pid = 0U;
        cspace_clear_slot(sender, nomos_cap_slot(arena_cap));
    } else {
        k->arenas[aid].ref_count++;
    }
    q->count++;
    return NOMOS_OK;
}

nomos_status_t
nomos_sys_chan_recv(nomos_kernel_t* k, uint32_t recv_pid, nomos_cap_t chan_ep_cap, nomos_ipc_msg_t* msg_out) {
    nomos_process_t* recv_proc = get_proc(k, recv_pid);
    if (recv_proc == NULL || msg_out == NULL) {
        return NOMOS_ERR_BAD_PID;
    }
    nomos_cspace_entry_t* ep = NULL;
    nomos_status_t        st = cspace_lookup(recv_proc, chan_ep_cap, NOMOS_KOBJ_CHAN_EP, NOMOS_RIGHT_RECV, &ep);
    if (st != NOMOS_OK) {
        return st;
    }
    /* Endpoint 0 reads from dir[1]; Endpoint 1 reads from dir[0] */
    nomos_chan_queue_t* q = &k->channels[ep->obj_id].dir[ep->side ^ 1U];
    if (q->count == 0U) {
        return NOMOS_ERR_EMPTY;
    }

    nomos_chan_item_t* item = &q->items[q->head];
    uint32_t           aid  = item->arena_id;
    bool               is_mutable_move =
        (item->xfer_mode == (uint8_t)NOMOS_XFER_MOVE && k->arenas[aid].state == (uint8_t)NOMOS_ARENA_MUTABLE);
    uint16_t rights = is_mutable_move ? NOMOS_RIGHTS_ARENA_OWNER : NOMOS_RIGHTS_ARENA_SEALED;

    k_zero(msg_out, sizeof(*msg_out));
    st = cspace_install(recv_proc, NOMOS_KOBJ_ARENA, aid, 0U, rights, &msg_out->arena_cap);
    if (st != NOMOS_OK) {
        return st;
    }
    if (is_mutable_move) {
        k->arenas[aid].owner_pid = recv_pid;
        msg_out->arena_rw_ptr    = k->arenas[aid].phys_base;
    }
    msg_out->arena_ro_ptr = k->arenas[aid].phys_base;

    msg_out->cap_count = item->cap_count;
    for (uint8_t i = 0U; i < item->cap_count; ++i) {
        const nomos_cspace_entry_t* tc = &item->transferred_caps[i];
        cspace_install(recv_proc, tc->obj_kind, tc->obj_id, tc->side, tc->rights, &msg_out->caps[i]);
    }

    q->head = (q->head + 1U) % NOMOS_CHAN_RING_CAP;
    q->count--;
    return NOMOS_OK;
}

nomos_status_t
nomos_sys_slot_create(nomos_kernel_t* k, uint32_t pid, nomos_cap_t* write_cap_out, nomos_cap_t* read_cap_out) {
    nomos_process_t* proc = get_proc(k, pid);
    if (proc == NULL || write_cap_out == NULL || read_cap_out == NULL) {
        return NOMOS_ERR_BAD_PID;
    }
    uint32_t sid = NOMOS_MAX_SLOTS;
    for (uint32_t i = 0U; i < NOMOS_MAX_SLOTS; ++i) {
        if (!k->slots[i].active) {
            sid = i;
            break;
        }
    }
    if (sid == NOMOS_MAX_SLOTS) {
        return NOMOS_ERR_NO_MEMORY;
    }
    uint32_t bufs[3] = {0, 0, 0};
    for (uint32_t b = 0U; b < 3U; ++b) {
        if (alloc_raw_arena(k, NOMOS_ARENA_SLOT_OWNED, &bufs[b]) != NOMOS_OK) {
            for (uint32_t r = 0U; r < b; ++r) {
                k->arenas[bufs[r]].state = (uint8_t)NOMOS_ARENA_FREE;
            }
            return NOMOS_ERR_NO_MEMORY;
        }
    }
    nomos_publish_slot_t* sl = &k->slots[sid];
    sl->active               = true;
    sl->buf_arenas[0]        = bufs[0];
    sl->buf_arenas[1]        = bufs[1];
    sl->buf_arenas[2]        = bufs[2];
    sl->front_idx            = 0U;
    sl->staging_idx          = 1U;
    sl->spare_idx            = 2U;
    sl->generation           = 0ULL;

    nomos_status_t st =
        cspace_install(proc, NOMOS_KOBJ_PUBLISH_SLOT, sid, 0U, NOMOS_RIGHT_WRITE | NOMOS_RIGHT_PUBLISH, write_cap_out);
    if (st != NOMOS_OK) {
        return st;
    }
    return cspace_install(proc, NOMOS_KOBJ_PUBLISH_SLOT, sid, 0U, NOMOS_RIGHT_READ | NOMOS_RIGHT_DERIVE, read_cap_out);
}

nomos_status_t nomos_sys_slot_share_reader(
    nomos_kernel_t* k, uint32_t src_pid, nomos_cap_t read_cap, uint32_t dst_pid, nomos_cap_t* dst_read_cap_out) {
    nomos_process_t* src = get_proc(k, src_pid);
    nomos_process_t* dst = get_proc(k, dst_pid);
    if (src == NULL || dst == NULL || dst_read_cap_out == NULL) {
        return NOMOS_ERR_BAD_PID;
    }
    nomos_cspace_entry_t* e = NULL;
    nomos_status_t        st =
        cspace_lookup(src, read_cap, NOMOS_KOBJ_PUBLISH_SLOT, NOMOS_RIGHT_READ | NOMOS_RIGHT_DERIVE, &e);
    if (st != NOMOS_OK) {
        return st;
    }
    return cspace_install(
        dst, NOMOS_KOBJ_PUBLISH_SLOT, e->obj_id, 0U, NOMOS_RIGHT_READ | NOMOS_RIGHT_DERIVE, dst_read_cap_out);
}

nomos_status_t
nomos_sys_slot_staging_ptr(nomos_kernel_t* k, uint32_t pid, nomos_cap_t write_cap, void** rw_staging_out) {
    nomos_process_t* proc = get_proc(k, pid);
    if (proc == NULL || rw_staging_out == NULL) {
        return NOMOS_ERR_BAD_PID;
    }
    nomos_cspace_entry_t* e  = NULL;
    nomos_status_t        st = cspace_lookup(proc, write_cap, NOMOS_KOBJ_PUBLISH_SLOT, NOMOS_RIGHT_WRITE, &e);
    if (st != NOMOS_OK) {
        return st;
    }
    nomos_publish_slot_t* sl = &k->slots[e->obj_id];
    *rw_staging_out          = k->arenas[sl->buf_arenas[sl->staging_idx]].phys_base;
    return NOMOS_OK;
}

nomos_status_t nomos_sys_slot_publish(nomos_kernel_t* k, uint32_t pid, nomos_cap_t write_cap, uint64_t* new_gen_out) {
    nomos_process_t* proc = get_proc(k, pid);
    if (proc == NULL) {
        return NOMOS_ERR_BAD_PID;
    }
    nomos_cspace_entry_t* e = NULL;
    nomos_status_t        st =
        cspace_lookup(proc, write_cap, NOMOS_KOBJ_PUBLISH_SLOT, NOMOS_RIGHT_WRITE | NOMOS_RIGHT_PUBLISH, &e);
    if (st != NOMOS_OK) {
        return st;
    }
    nomos_publish_slot_t* sl        = &k->slots[e->obj_id];
    uint8_t*              stage_mem = k->arenas[sl->buf_arenas[sl->staging_idx]].phys_base;
    if (ndron_validate(stage_mem, NDRON_ARENA_QUANTUM) != NDRON_OK) {
        return NOMOS_ERR_INVALID_DRON;
    }
    ((ndron_header_t*)(void*)stage_mem)->flags |= NDRON_FLAG_SEALED;

    /* Triple-buffer atomic rotation: staging becomes front; spare becomes next staging */
    uint8_t old_front = sl->front_idx;
    sl->front_idx     = sl->staging_idx;
    sl->staging_idx   = sl->spare_idx;
    sl->spare_idx     = old_front;
    sl->generation++;
    if (new_gen_out != NULL) {
        *new_gen_out = sl->generation;
    }
    return NOMOS_OK;
}

nomos_status_t nomos_sys_slot_read_latest(
    nomos_kernel_t* k, uint32_t pid, nomos_cap_t read_cap, const void** ro_arena_out, uint64_t* gen_out) {
    nomos_process_t* proc = get_proc(k, pid);
    if (proc == NULL || ro_arena_out == NULL) {
        return NOMOS_ERR_BAD_PID;
    }
    nomos_cspace_entry_t* e  = NULL;
    nomos_status_t        st = cspace_lookup(proc, read_cap, NOMOS_KOBJ_PUBLISH_SLOT, NOMOS_RIGHT_READ, &e);
    if (st != NOMOS_OK) {
        return st;
    }
    nomos_publish_slot_t* sl = &k->slots[e->obj_id];
    if (sl->generation == 0ULL) {
        return NOMOS_ERR_EMPTY;
    }
    *ro_arena_out = k->arenas[sl->buf_arenas[sl->front_idx]].phys_base;
    if (gen_out != NULL) {
        *gen_out = sl->generation;
    }
    return NOMOS_OK;
}

nomos_status_t
nomos_sys_pod_ring_create(nomos_kernel_t* k, uint32_t pid, nomos_cap_t* write_cap_out, nomos_cap_t* read_cap_out) {
    nomos_process_t* proc = get_proc(k, pid);
    if (proc == NULL || write_cap_out == NULL || read_cap_out == NULL) {
        return NOMOS_ERR_BAD_PID;
    }
    uint32_t rid = NOMOS_MAX_POD_RINGS;
    for (uint32_t i = 0U; i < NOMOS_MAX_POD_RINGS; ++i) {
        if (!k->pod_rings[i].active) {
            rid = i;
            break;
        }
    }
    if (rid == NOMOS_MAX_POD_RINGS) {
        return NOMOS_ERR_NO_MEMORY;
    }
    k_zero(&k->pod_rings[rid], sizeof(k->pod_rings[rid]));
    k->pod_rings[rid].active = true;

    nomos_status_t st = cspace_install(proc, NOMOS_KOBJ_POD_RING, rid, 0U, NOMOS_RIGHT_WRITE, write_cap_out);
    if (st != NOMOS_OK) {
        return st;
    }
    return cspace_install(proc, NOMOS_KOBJ_POD_RING, rid, 0U, NOMOS_RIGHT_READ | NOMOS_RIGHT_DERIVE, read_cap_out);
}

nomos_status_t nomos_sys_pod_ring_push_dron(
    nomos_kernel_t* k, uint32_t pid, nomos_cap_t write_cap, const void* pod_dron_arena, uint64_t* seq_out) {
    nomos_process_t* proc = get_proc(k, pid);
    if (proc == NULL || pod_dron_arena == NULL) {
        return NOMOS_ERR_BAD_PID;
    }
    nomos_cspace_entry_t* e  = NULL;
    nomos_status_t        st = cspace_lookup(proc, write_cap, NOMOS_KOBJ_POD_RING, NOMOS_RIGHT_WRITE, &e);
    if (st != NOMOS_OK) {
        return st;
    }
    if (ndron_validate(pod_dron_arena, NDRON_ARENA_QUANTUM) != NDRON_OK) {
        return NOMOS_ERR_INVALID_DRON;
    }
    /* Strict POD Law: reject any DRON containing offsets, strings, lists, maps, or caps! */
    if (!ndron_is_pod_arena(pod_dron_arena)) {
        return NOMOS_ERR_NOT_POD;
    }
    const ndron_header_t* hdr = ndron_header(pod_dron_arena);
    if (hdr->total_bytes > 256U) {
        return NOMOS_ERR_NO_MEMORY;
    }
    nomos_pod_ring_t* ring = &k->pod_rings[e->obj_id];
    uint32_t          slot = (uint32_t)(ring->write_seq % NOMOS_POD_RING_CAP);
    k_copy(ring->slots[slot], pod_dron_arena, hdr->total_bytes);
    ring->elem_bytes[slot] = hdr->total_bytes;
    ring->write_seq++;
    if (seq_out != NULL) {
        *seq_out = ring->write_seq;
    }
    return NOMOS_OK;
}

nomos_status_t nomos_sys_pod_ring_read_latest(
    nomos_kernel_t* k, uint32_t pid, nomos_cap_t read_cap, const void** ro_pod_dron_out, uint64_t* seq_out) {
    nomos_process_t* proc = get_proc(k, pid);
    if (proc == NULL || ro_pod_dron_out == NULL) {
        return NOMOS_ERR_BAD_PID;
    }
    nomos_cspace_entry_t* e  = NULL;
    nomos_status_t        st = cspace_lookup(proc, read_cap, NOMOS_KOBJ_POD_RING, NOMOS_RIGHT_READ, &e);
    if (st != NOMOS_OK) {
        return st;
    }
    nomos_pod_ring_t* ring = &k->pod_rings[e->obj_id];
    if (ring->write_seq == 0ULL) {
        return NOMOS_ERR_EMPTY;
    }
    uint32_t slot    = (uint32_t)((ring->write_seq - 1ULL) % NOMOS_POD_RING_CAP);
    *ro_pod_dron_out = ring->slots[slot];
    if (seq_out != NULL) {
        *seq_out = ring->write_seq;
    }
    return NOMOS_OK;
}
