#include "ui_internal.h"

void nomos_compositor_init(nomos_compositor_t* comp, nomos_kernel_t* k, uint32_t comp_pid) {
    if (comp == NULL) {
        return;
    }
    ui_zero(comp, sizeof(*comp));
    comp->kernel           = k;
    comp->comp_pid         = comp_pid;
    comp->desktop_scale    = 1;
    comp->split_x_permille = 580;
    comp->split_y_permille = 450;
}

void nomos_compositor_set_scale(nomos_compositor_t* comp, int32_t scale) {
    if (comp != NULL) {
        comp->desktop_scale = (scale >= 2) ? 2 : 1;
    }
}

void nomos_compositor_enable_wm(nomos_compositor_t* comp,
                                int32_t             screen_w,
                                int32_t             screen_h,
                                nomos_wm_mode_t     initial_mode) {
    if (comp == NULL) {
        return;
    }
    comp->wm_enabled       = true;
    comp->wm_mode          = initial_mode;
    comp->screen_w         = screen_w > 320 ? screen_w : 800;
    comp->screen_h         = screen_h > 200 ? screen_h : 600;
    comp->active_workspace = 0U;
    comp->split_x_permille = 580;
    comp->split_y_permille = 450;
}

bool nomos_ui_comp_win_on_active_ws(const nomos_compositor_t* comp, uint32_t slot) {
    if (slot == 0U || slot >= NOMOS_UI_MAX_WINDOWS || !comp->windows[slot].active) {
        return false;
    }
    if (!comp->wm_enabled) {
        return true;
    }
    uint8_t mask = comp->windows[slot].ws_mask != 0U ? comp->windows[slot].ws_mask : 0x0FU;
    return (mask & (uint8_t)(1U << (comp->active_workspace & 3U))) != 0U;
}

uint32_t nomos_ui_comp_collect_ws_windows(const nomos_compositor_t* comp, uint32_t out_slots[NOMOS_UI_MAX_WINDOWS]) {
    uint32_t cnt = 0U;
    for (uint32_t i = 1U; i < NOMOS_UI_MAX_WINDOWS; ++i) {
        if (nomos_ui_comp_win_on_active_ws(comp, i)) {
            out_slots[cnt++] = i;
        }
    }
    return cnt;
}

bool nomos_compositor_set_window_workspaces(nomos_compositor_t* comp, uint32_t win_slot, uint8_t ws_mask) {
    if (comp == NULL || win_slot == 0U || win_slot >= NOMOS_UI_MAX_WINDOWS || !comp->windows[win_slot].active) {
        return false;
    }
    comp->windows[win_slot].ws_mask = ws_mask != 0U ? ws_mask : 0x01U;
    return true;
}

bool nomos_compositor_switch_workspace(nomos_compositor_t* comp, uint32_t ws_idx) {
    if (comp == NULL || ws_idx >= NOMOS_WM_MAX_WORKSPACES) {
        return false;
    }
    comp->active_workspace = ws_idx;
    comp->drag_kind        = COMP_DRAG_NONE;
    comp->dragging_slot    = 0U;

    /* Ensure focused window is visible on the new workspace; otherwise focus topmost visible */
    if (!nomos_ui_comp_win_on_active_ws(comp, comp->focused_slot)) {
        for (uint32_t z = comp->z_count; z >= 1U; --z) {
            uint32_t sl = comp->z_order[z - 1U];
            if (nomos_ui_comp_win_on_active_ws(comp, sl)) {
                comp->focused_slot = sl;
                break;
            }
        }
    }
    return true;
}

void nomos_compositor_toggle_wm_mode(nomos_compositor_t* comp) {
    if (comp == NULL) {
        return;
    }
    comp->wm_mode       = (comp->wm_mode == NOMOS_WM_TILED) ? NOMOS_WM_FLOAT : NOMOS_WM_TILED;
    comp->drag_kind     = COMP_DRAG_NONE;
    comp->dragging_slot = 0U;
}

void nomos_compositor_cycle_focus(nomos_compositor_t* comp) {
    if (comp == NULL) {
        return;
    }
    uint32_t vis[NOMOS_UI_MAX_WINDOWS];
    uint32_t n = nomos_ui_comp_collect_ws_windows(comp, vis);
    if (n == 0U) {
        return;
    }
    uint32_t next_slot = vis[0];
    for (uint32_t i = 0U; i < n; ++i) {
        if (vis[i] == comp->focused_slot) {
            next_slot = vis[(i + 1U) % n];
            break;
        }
    }
    (void)nomos_compositor_bring_to_front(comp, next_slot);
}

static void comp_compute_tiled_rect(const nomos_compositor_t* comp,
                                    uint32_t                  target_slot,
                                    int32_t*                  x_out,
                                    int32_t*                  y_out,
                                    int32_t*                  w_out,
                                    int32_t*                  h_out) {
    int32_t s      = comp->desktop_scale >= 2 ? 2 : 1;
    int32_t pad    = 8 * s;
    int32_t gap    = 10 * s;
    int32_t top_y  = 27 * s + pad;
    int32_t area_x = pad;
    int32_t area_y = top_y;
    int32_t area_w = comp->screen_w - 2 * pad;
    int32_t area_h = comp->screen_h - top_y - pad;

    uint32_t vis[NOMOS_UI_MAX_WINDOWS];
    uint32_t n   = nomos_ui_comp_collect_ws_windows(comp, vis);
    uint32_t idx = 0U;
    for (uint32_t i = 0U; i < n; ++i) {
        if (vis[i] == target_slot) {
            idx = i;
            break;
        }
    }

    if (n <= 1U) {
        *x_out = area_x;
        *y_out = area_y;
        *w_out = area_w;
        *h_out = area_h;
        return;
    }

    int32_t left_w  = ((area_w - gap) * comp->split_x_permille) / 1000;
    int32_t right_w = area_w - gap - left_w;
    int32_t right_x = area_x + left_w + gap;

    if (n == 2U) {
        if (idx == 0U) {
            *x_out = area_x;
            *y_out = area_y;
            *w_out = left_w;
            *h_out = area_h;
        } else {
            *x_out = right_x;
            *y_out = area_y;
            *w_out = right_w;
            *h_out = area_h;
        }
        return;
    }

    /* 3+ windows: Left column splits Top (`vis[0]`, e.g. `nsh`) & Bottom (`vis[n-1]`, e.g. `Bred`);
     * Right column hosts `vis[1]` (`Studio`) and any extra windows stacked vertically! */
    int32_t top_h = ((area_h - gap) * comp->split_y_permille) / 1000;
    int32_t bot_h = area_h - gap - top_h;
    if (idx == 0U) {
        *x_out = area_x;
        *y_out = area_y;
        *w_out = left_w;
        *h_out = top_h;
    } else if (idx == 2U) {
        *x_out = area_x;
        *y_out = area_y + top_h + gap;
        *w_out = left_w;
        *h_out = bot_h;
    } else {
        uint32_t right_cnt = n - 2U;
        uint32_t r_idx     = (idx == 1U) ? 0U : (idx - 2U);
        int32_t  cell_h    = (area_h - gap * ((int32_t)right_cnt - 1)) / (int32_t)right_cnt;
        *x_out             = right_x;
        *y_out             = area_y + (int32_t)r_idx * (cell_h + gap);
        *w_out             = right_w;
        *h_out             = cell_h;
    }
}

bool nomos_compositor_bring_to_front(nomos_compositor_t* comp, uint32_t win_slot) {
    if (comp == NULL || win_slot == 0U || win_slot >= NOMOS_UI_MAX_WINDOWS || !comp->windows[win_slot].active) {
        return false;
    }
    uint32_t found = comp->z_count;
    for (uint32_t i = 0U; i < comp->z_count; ++i) {
        if (comp->z_order[i] == win_slot) {
            found = i;
            break;
        }
    }
    if (found < comp->z_count) {
        for (uint32_t i = found; i + 1U < comp->z_count; ++i) {
            comp->z_order[i] = comp->z_order[i + 1U];
        }
        comp->z_order[comp->z_count - 1U] = win_slot;
    } else if (comp->z_count < NOMOS_UI_MAX_WINDOWS) {
        comp->z_order[comp->z_count++] = win_slot;
    }
    comp->focused_slot = win_slot;
    return true;
}

uint32_t nomos_compositor_top_window(const nomos_compositor_t* comp) {
    if (comp == NULL || comp->z_count == 0U) {
        return 0U;
    }
    return comp->z_order[comp->z_count - 1U];
}

bool nomos_ui_comp_read_win_frame(const nomos_compositor_t* comp,
                                  uint32_t                  slot,
                                  const void**              arena_out,
                                  int32_t*                  base_x_out,
                                  int32_t*                  base_y_out,
                                  int32_t*                  eff_x_out,
                                  int32_t*                  eff_y_out,
                                  int32_t*                  w_out,
                                  int32_t*                  h_out) {
    const void* arena = NULL;
    if (nomos_sys_slot_read_latest(comp->kernel, comp->comp_pid, comp->windows[slot].slot_read_cap, &arena, NULL) !=
        NOMOS_OK) {
        return false;
    }
    const ndron_val_t* fmap   = ndron_tagged_inner(ndron_root(arena));
    const ndron_val_t* bounds = ndron_map_get_kw(arena, fmap, ":bounds");
    if (bounds == NULL || bounds->sym_or_len < 4U) {
        return false;
    }
    int32_t bx = (int32_t)ndron_list_get(bounds, 0U)->as.i64;
    int32_t by = (int32_t)ndron_list_get(bounds, 1U)->as.i64;
    int32_t bw = (int32_t)ndron_list_get(bounds, 2U)->as.i64;
    int32_t bh = (int32_t)ndron_list_get(bounds, 3U)->as.i64;
    int32_t ex = comp->windows[slot].has_pos ? comp->windows[slot].pos_x : bx;
    int32_t ey = comp->windows[slot].has_pos ? comp->windows[slot].pos_y : by;
    int32_t ew = comp->windows[slot].has_size ? comp->windows[slot].size_w : bw;
    int32_t eh = comp->windows[slot].has_size ? comp->windows[slot].size_h : bh;
    if (comp->wm_enabled && comp->wm_mode == NOMOS_WM_TILED) {
        comp_compute_tiled_rect(comp, slot, &ex, &ey, &ew, &eh);
    }
    if (arena_out != NULL) {
        *arena_out = arena;
    }
    if (base_x_out != NULL) {
        *base_x_out = bx;
    }
    if (base_y_out != NULL) {
        *base_y_out = by;
    }
    if (eff_x_out != NULL) {
        *eff_x_out = ex;
    }
    if (eff_y_out != NULL) {
        *eff_y_out = ey;
    }
    if (w_out != NULL) {
        *w_out = ew;
    }
    if (h_out != NULL) {
        *h_out = eh;
    }
    return true;
}

bool nomos_compositor_get_window_rect(const nomos_compositor_t* comp,
                                      uint32_t                  win_slot,
                                      int32_t*                  x_out,
                                      int32_t*                  y_out,
                                      int32_t*                  w_out,
                                      int32_t*                  h_out,
                                      bool*                     visible_out) {
    if (visible_out != NULL) {
        *visible_out = false;
    }
    if (comp == NULL || win_slot == 0U || win_slot >= NOMOS_UI_MAX_WINDOWS || !comp->windows[win_slot].active) {
        return false;
    }
    bool vis = nomos_ui_comp_win_on_active_ws(comp, win_slot);
    if (visible_out != NULL) {
        *visible_out = vis;
    }
    if (comp->wm_enabled && comp->wm_mode == NOMOS_WM_TILED) {
        int32_t tx = 0, ty = 0, tw = 0, th = 0;
        comp_compute_tiled_rect(comp, win_slot, &tx, &ty, &tw, &th);
        if (x_out != NULL) {
            *x_out = tx;
        }
        if (y_out != NULL) {
            *y_out = ty;
        }
        if (w_out != NULL) {
            *w_out = tw;
        }
        if (h_out != NULL) {
            *h_out = th;
        }
        return true;
    }
    int32_t ex = 0, ey = 0, ew = 0, eh = 0;
    if (!nomos_ui_comp_read_win_frame(comp, win_slot, NULL, NULL, NULL, &ex, &ey, &ew, &eh)) {
        ex = comp->windows[win_slot].pos_x;
        ey = comp->windows[win_slot].pos_y;
        ew = comp->windows[win_slot].size_w;
        eh = comp->windows[win_slot].size_h;
    }
    if (x_out != NULL) {
        *x_out = ex;
    }
    if (y_out != NULL) {
        *y_out = ey;
    }
    if (w_out != NULL) {
        *w_out = ew;
    }
    if (h_out != NULL) {
        *h_out = eh;
    }
    return true;
}

bool nomos_compositor_set_window_size(nomos_compositor_t* comp, uint32_t win_slot, int32_t w, int32_t h) {
    if (comp == NULL || win_slot == 0U || win_slot >= NOMOS_UI_MAX_WINDOWS || !comp->windows[win_slot].active) {
        return false;
    }
    int32_t s                        = comp->desktop_scale >= 2 ? 2 : 1;
    comp->windows[win_slot].has_size = true;
    comp->windows[win_slot].size_w   = w > 220 * s ? w : 220 * s;
    comp->windows[win_slot].size_h   = h > 140 * s ? h : 140 * s;
    return true;
}

bool nomos_compositor_window_pos(const nomos_compositor_t* comp, uint32_t win_slot, int32_t* x_out, int32_t* y_out) {
    if (comp == NULL || win_slot == 0U || win_slot >= NOMOS_UI_MAX_WINDOWS || !comp->windows[win_slot].active) {
        return false;
    }
    if (comp->windows[win_slot].has_pos) {
        if (x_out != NULL) {
            *x_out = comp->windows[win_slot].pos_x;
        }
        if (y_out != NULL) {
            *y_out = comp->windows[win_slot].pos_y;
        }
        return true;
    }
    return nomos_ui_comp_read_win_frame(comp, win_slot, NULL, NULL, NULL, x_out, y_out, NULL, NULL);
}

bool nomos_compositor_set_window_pos(nomos_compositor_t* comp, uint32_t win_slot, int32_t x, int32_t y) {
    if (comp == NULL || win_slot == 0U || win_slot >= NOMOS_UI_MAX_WINDOWS || !comp->windows[win_slot].active) {
        return false;
    }
    comp->windows[win_slot].has_pos = true;
    comp->windows[win_slot].pos_x   = x;
    comp->windows[win_slot].pos_y   = y;
    return true;
}

nomos_status_t nomos_compositor_register_window(nomos_compositor_t* comp,
                                                uint32_t            owner_pid,
                                                nomos_cap_t         slot_read_cap,
                                                nomos_cap_t         intent_send_ep,
                                                nomos_ui_cap_t*     inspect_cap_out,
                                                nomos_ui_cap_t*     act_cap_out) {
    if (comp == NULL) {
        return NOMOS_ERR_NULL;
    }
    for (uint32_t i = 1U; i < NOMOS_UI_MAX_WINDOWS; ++i) {
        if (!comp->windows[i].active) {
            uint32_t gen                    = ++comp->windows[i].gen;
            comp->windows[i].active         = true;
            comp->windows[i].owner_pid      = owner_pid;
            comp->windows[i].slot_read_cap  = slot_read_cap;
            comp->windows[i].intent_send_ep = intent_send_ep;
            comp->windows[i].ws_mask        = 0x01U;
            comp->windows[i].has_pos        = false;
            comp->windows[i].pos_x          = 0;
            comp->windows[i].pos_y          = 0;
            comp->windows[i].has_size       = false;
            comp->windows[i].size_w         = 0;
            comp->windows[i].size_h         = 0;
            (void)nomos_compositor_bring_to_front(comp, i);
            if (inspect_cap_out != NULL) {
                *inspect_cap_out = nomos_cap_make(i, gen, NOMOS_RIGHT_READ | NOMOS_RIGHT_DERIVE);
            }
            if (act_cap_out != NULL) {
                *act_cap_out = nomos_cap_make(i, gen, NOMOS_RIGHT_READ | NOMOS_RIGHT_SEND | NOMOS_RIGHT_DERIVE);
            }
            return NOMOS_OK;
        }
    }
    return NOMOS_ERR_NO_MEMORY;
}

nomos_status_t nomos_compositor_derive_inspect_only(const nomos_compositor_t* comp,
                                                    nomos_ui_cap_t            full_cap,
                                                    nomos_ui_cap_t*           inspect_only_out) {
    uint32_t slot   = nomos_cap_slot(full_cap);
    uint32_t gen    = nomos_cap_gen(full_cap);
    uint16_t rights = nomos_cap_rights(full_cap);
    if (comp == NULL || inspect_only_out == NULL || slot == 0U || slot >= NOMOS_UI_MAX_WINDOWS ||
        !comp->windows[slot].active || comp->windows[slot].gen != gen) {
        return NOMOS_ERR_CAP_INVALID;
    }
    if ((rights & (NOMOS_RIGHT_READ | NOMOS_RIGHT_DERIVE)) != (NOMOS_RIGHT_READ | NOMOS_RIGHT_DERIVE)) {
        return NOMOS_ERR_CAP_RIGHTS;
    }
    *inspect_only_out = nomos_cap_make(slot, gen, NOMOS_RIGHT_READ);
    return NOMOS_OK;
}

nomos_status_t nomos_compositor_inspect(const nomos_compositor_t* comp,
                                        nomos_ui_cap_t            inspect_cap,
                                        const void**              uiframe_dron_ro_out,
                                        uint64_t*                 frame_gen_out) {
    uint32_t slot   = nomos_cap_slot(inspect_cap);
    uint32_t gen    = nomos_cap_gen(inspect_cap);
    uint16_t rights = nomos_cap_rights(inspect_cap);
    if (comp == NULL || uiframe_dron_ro_out == NULL || slot == 0U || slot >= NOMOS_UI_MAX_WINDOWS ||
        !comp->windows[slot].active || comp->windows[slot].gen != gen) {
        return NOMOS_ERR_CAP_INVALID;
    }
    if ((rights & NOMOS_RIGHT_READ) == 0U) {
        return NOMOS_ERR_CAP_RIGHTS;
    }
    return nomos_sys_slot_read_latest(
        comp->kernel, comp->comp_pid, comp->windows[slot].slot_read_cap, uiframe_dron_ro_out, frame_gen_out);
}

nomos_status_t nomos_compositor_act(nomos_compositor_t* comp,
                                    uint32_t            agent_pid,
                                    nomos_ui_cap_t      act_cap,
                                    nomos_cap_t         intent_dron_arena_cap) {
    uint32_t slot   = nomos_cap_slot(act_cap);
    uint32_t gen    = nomos_cap_gen(act_cap);
    uint16_t rights = nomos_cap_rights(act_cap);
    if (comp == NULL || slot == 0U || slot >= NOMOS_UI_MAX_WINDOWS || !comp->windows[slot].active ||
        comp->windows[slot].gen != gen) {
        return NOMOS_ERR_CAP_INVALID;
    }
    if ((rights & NOMOS_RIGHT_SEND) == 0U) {
        return NOMOS_ERR_CAP_RIGHTS;
    }

    /* Validate `^UiIntent` schema before routing to target window */
    void*          ro_ptr = NULL;
    nomos_status_t st     = nomos_sys_arena_map(comp->kernel, agent_pid, intent_dron_arena_cap, false, &ro_ptr);
    if (st != NOMOS_OK) {
        return st;
    }
    if (ndron_validate(ro_ptr, NDRON_ARENA_QUANTUM) != NDRON_OK) {
        return NOMOS_ERR_INVALID_DRON;
    }

    if (agent_pid == comp->comp_pid) {
        return nomos_sys_chan_send(comp->kernel,
                                   comp->comp_pid,
                                   comp->windows[slot].intent_send_ep,
                                   intent_dron_arena_cap,
                                   NOMOS_XFER_MOVE,
                                   NULL,
                                   0U);
    }

    /* Move arena from agent -> compositor -> target window's event mailbox */
    nomos_cap_t relay_a = NOMOS_CAP_INVALID;
    nomos_cap_t relay_b = NOMOS_CAP_INVALID;
    st                  = nomos_sys_chan_create(comp->kernel, agent_pid, 2U, &relay_a, &relay_b);
    if (st != NOMOS_OK) {
        return st;
    }
    nomos_cap_t comp_rx_ep = NOMOS_CAP_INVALID;
    st                     = nomos_sys_chan_grant_ep(comp->kernel, agent_pid, relay_b, comp->comp_pid, &comp_rx_ep);
    if (st != NOMOS_OK) {
        (void)nomos_sys_cap_drop(comp->kernel, agent_pid, relay_a);
        (void)nomos_sys_cap_drop(comp->kernel, agent_pid, relay_b);
        return st;
    }
    st = nomos_sys_chan_send(comp->kernel, agent_pid, relay_a, intent_dron_arena_cap, NOMOS_XFER_MOVE, NULL, 0U);
    if (st != NOMOS_OK) {
        (void)nomos_sys_cap_drop(comp->kernel, agent_pid, relay_a);
        (void)nomos_sys_cap_drop(comp->kernel, comp->comp_pid, comp_rx_ep);
        return st;
    }
    nomos_ipc_msg_t relayed;
    st = nomos_sys_chan_recv(comp->kernel, comp->comp_pid, comp_rx_ep, &relayed);
    (void)nomos_sys_cap_drop(comp->kernel, agent_pid, relay_a);
    (void)nomos_sys_cap_drop(comp->kernel, comp->comp_pid, comp_rx_ep);
    if (st != NOMOS_OK) {
        return st;
    }

    return nomos_sys_chan_send(comp->kernel,
                               comp->comp_pid,
                               comp->windows[slot].intent_send_ep,
                               relayed.arena_cap,
                               NOMOS_XFER_MOVE,
                               NULL,
                               0U);
}

static nomos_status_t comp_emit_intent(
    nomos_compositor_t* comp, uint32_t win_slot, const char* id_kw, uint32_t id_len, const char* op, int64_t val) {
    nomos_cap_t    icap = NOMOS_CAP_INVALID;
    void*          imem = NULL;
    nomos_status_t st   = nomos_sys_arena_create(comp->kernel, comp->comp_pid, &icap, &imem);
    if (st != NOMOS_OK) {
        return st;
    }
    ndron_builder_t b;
    ndron_builder_init(&b, imem, NDRON_ARENA_QUANTUM);
    uint32_t root = 0U;
    uint32_t map  = 0U;
    uint32_t kv   = 0U;
    ndron_alloc_slots(&b, 1U, &root);
    ndron_set_tagged(&b, root, "UiIntent", 8U, &map);
    ndron_set_map(&b, map, 3U, &kv);
    set_kv_kw(&b, kv, 0U, "target");
    ndron_set_sym_kind(&b, kv_val_off(kv, 0U), NDRON_KEYWORD, id_kw, id_len);
    set_kv_kw(&b, kv, 1U, "op");
    ndron_set_sym_kind(&b, kv_val_off(kv, 1U), NDRON_KEYWORD, op, (uint32_t)ui_strlen(op));
    set_kv_kw(&b, kv, 2U, "value");
    ndron_set_int(&b, kv_val_off(kv, 2U), val);
    if (ndron_builder_finish(&b, root, NULL, NULL) != NDRON_OK) {
        (void)nomos_sys_cap_drop(comp->kernel, comp->comp_pid, icap);
        return NOMOS_ERR_INVALID_DRON;
    }
    st = nomos_sys_chan_send(
        comp->kernel, comp->comp_pid, comp->windows[win_slot].intent_send_ep, icap, NOMOS_XFER_MOVE, NULL, 0U);
    if (st != NOMOS_OK) {
        (void)nomos_sys_cap_drop(comp->kernel, comp->comp_pid, icap);
    }
    return st;
}

const void* nomos_ui_comp_resolve_buffer_cap(const nomos_compositor_t* comp, uint32_t cslot) {
    if (comp == NULL || comp->kernel == NULL || cslot == 0U || cslot >= NOMOS_CSPACE_SLOTS) {
        return NULL;
    }
    const nomos_cspace_entry_t* ce  = &comp->kernel->procs[comp->comp_pid].cspace[cslot];
    nomos_cap_t                 cap = nomos_cap_make(cslot, ce->generation, ce->rights);
    if (ce->obj_kind == (uint8_t)NOMOS_KOBJ_PUBLISH_SLOT) {
        const void* ptr = NULL;
        if (nomos_sys_slot_read_latest(comp->kernel, comp->comp_pid, cap, &ptr, NULL) == NOMOS_OK) {
            return ptr;
        }
    } else if (ce->obj_kind == (uint8_t)NOMOS_KOBJ_ARENA) {
        void* ptr = NULL;
        if (nomos_sys_arena_map(comp->kernel, comp->comp_pid, cap, false, &ptr) == NOMOS_OK) {
            return ptr;
        }
    }
    return NULL;
}

/* Top-bar workspace & layout pill hit-box geometry (shared between pointer_event & render_desktop) */
int32_t nomos_ui_comp_topbar_pill_x(int32_t s, uint32_t pill_idx, int32_t* w_out) {
    /* Pills 0..3: Workspaces 1..4 (72*s wide); Pill 4: Tiled/Float (94*s); Pill 5: Focus Next (62*s) */
    int32_t base_x = 136 * s;
    int32_t gap    = 6 * s;
    int32_t ws_w   = 74 * s;
    if (pill_idx < 4U) {
        if (w_out != NULL) {
            *w_out = ws_w;
        }
        return base_x + (int32_t)pill_idx * (ws_w + gap);
    }
    int32_t after_ws = base_x + 4 * (ws_w + gap) + 6 * s;
    if (pill_idx == 4U) {
        if (w_out != NULL) {
            *w_out = 96 * s;
        }
        return after_ws;
    }
    if (w_out != NULL) {
        *w_out = 68 * s;
    }
    return after_ws + 96 * s + gap;
}

nomos_status_t nomos_compositor_pointer_event(
    nomos_compositor_t* comp, int32_t mx, int32_t my, bool left_down, bool left_just_pressed, bool* handled_out) {
    if (handled_out != NULL) {
        *handled_out = false;
    }
    if (comp == NULL) {
        return NOMOS_ERR_NULL;
    }
    int32_t s = comp->desktop_scale >= 2 ? 2 : 1;

    if (!left_down) {
        comp->drag_kind     = COMP_DRAG_NONE;
        comp->dragging_slot = 0U;
        if (!left_just_pressed) {
            return NOMOS_OK;
        }
    }

    /* Continue active drag (Window Move, Corner Resize, or Tiling Splitter Resize!) at 60 Hz */
    if (comp->drag_kind != COMP_DRAG_NONE && left_down && !left_just_pressed) {
        if (comp->drag_kind == COMP_DRAG_MOVE) {
            uint32_t ds = comp->dragging_slot;
            if (ds < NOMOS_UI_MAX_WINDOWS && comp->windows[ds].active) {
                int32_t min_y = comp->wm_enabled ? (27 * s) : 0;
                int32_t ny    = my - comp->drag_grab_dy;
                if (ny < min_y) {
                    ny = min_y;
                }
                comp->windows[ds].has_pos = true;
                comp->windows[ds].pos_x   = mx - comp->drag_grab_dx;
                comp->windows[ds].pos_y   = ny;
                if (handled_out != NULL) {
                    *handled_out = true;
                }
                return NOMOS_OK;
            }
        } else if (comp->drag_kind == COMP_DRAG_RESIZE) {
            uint32_t ds = comp->dragging_slot;
            if (ds < NOMOS_UI_MAX_WINDOWS && comp->windows[ds].active) {
                int32_t nw = comp->drag_orig_w + (mx - comp->drag_grab_dx);
                int32_t nh = comp->drag_orig_h + (my - comp->drag_grab_dy);
                (void)nomos_compositor_set_window_size(comp, ds, nw, nh);
                if (handled_out != NULL) {
                    *handled_out = true;
                }
                return NOMOS_OK;
            }
        } else if (comp->drag_kind == COMP_DRAG_SPLIT_V && comp->screen_w > 200) {
            int32_t pad    = 8 * s;
            int32_t area_w = comp->screen_w - 2 * pad;
            int32_t pm     = ((mx - pad) * 1000) / (area_w > 1 ? area_w : 1);
            if (pm < 260) {
                pm = 260;
            }
            if (pm > 740) {
                pm = 740;
            }
            comp->split_x_permille = pm;
            if (handled_out != NULL) {
                *handled_out = true;
            }
            return NOMOS_OK;
        } else if (comp->drag_kind == COMP_DRAG_SPLIT_H && comp->screen_h > 200) {
            int32_t pad    = 8 * s;
            int32_t top_y  = 27 * s + pad;
            int32_t area_h = comp->screen_h - top_y - pad;
            int32_t pm     = ((my - top_y) * 1000) / (area_h > 1 ? area_h : 1);
            if (pm < 240) {
                pm = 240;
            }
            if (pm > 760) {
                pm = 760;
            }
            comp->split_y_permille = pm;
            if (handled_out != NULL) {
                *handled_out = true;
            }
            return NOMOS_OK;
        }
        comp->drag_kind     = COMP_DRAG_NONE;
        comp->dragging_slot = 0U;
    }

    /* 1. Top OS Bar Workspace & WM Mode Pills (`y < 27 * s`) */
    if (comp->wm_enabled && left_just_pressed && my >= 0 && my < 27 * s) {
        for (uint32_t p = 0U; p < 6U; ++p) {
            int32_t pw = 0;
            int32_t px = nomos_ui_comp_topbar_pill_x(s, p, &pw);
            if (mx >= px && mx < px + pw && my >= 3 * s && my < 23 * s) {
                if (p < 4U) {
                    (void)nomos_compositor_switch_workspace(comp, p);
                } else if (p == 4U) {
                    nomos_compositor_toggle_wm_mode(comp);
                } else {
                    nomos_compositor_cycle_focus(comp);
                }
                if (handled_out != NULL) {
                    *handled_out = true;
                }
                return NOMOS_OK;
            }
        }
        return NOMOS_OK;
    }

    /* 2. Tiling Splitter Divider Drag Hit-Test in `NOMOS_WM_TILED` */
    if (comp->wm_enabled && comp->wm_mode == NOMOS_WM_TILED && left_just_pressed) {
        uint32_t vis[NOMOS_UI_MAX_WINDOWS];
        uint32_t n = nomos_ui_comp_collect_ws_windows(comp, vis);
        if (n >= 2U) {
            int32_t pad     = 8 * s;
            int32_t gap     = 10 * s;
            int32_t top_y   = 27 * s + pad;
            int32_t area_w  = comp->screen_w - 2 * pad;
            int32_t area_h  = comp->screen_h - top_y - pad;
            int32_t left_w  = ((area_w - gap) * comp->split_x_permille) / 1000;
            int32_t split_x = pad + left_w;
            if (mx >= split_x - 3 * s && mx <= split_x + gap + 3 * s && my >= top_y && my < top_y + area_h) {
                comp->drag_kind = COMP_DRAG_SPLIT_V;
                if (handled_out != NULL) {
                    *handled_out = true;
                }
                return NOMOS_OK;
            }
            if (n >= 3U) {
                int32_t top_h   = ((area_h - gap) * comp->split_y_permille) / 1000;
                int32_t split_y = top_y + top_h;
                if (mx >= pad && mx < split_x && my >= split_y - 3 * s && my <= split_y + gap + 3 * s) {
                    comp->drag_kind = COMP_DRAG_SPLIT_H;
                    if (handled_out != NULL) {
                        *handled_out = true;
                    }
                    return NOMOS_OK;
                }
            }
        }
    }

    /* 3. Hit-test visible windows strictly top-to-bottom in `z_order` */
    for (uint32_t z = comp->z_count; z >= 1U; --z) {
        uint32_t idx = comp->z_order[z - 1U];
        if (!nomos_ui_comp_win_on_active_ws(comp, idx)) {
            continue;
        }
        const void* arena  = NULL;
        int32_t     base_x = 0;
        int32_t     base_y = 0;
        int32_t     wx     = 0;
        int32_t     wy     = 0;
        int32_t     ww     = 0;
        int32_t     wh     = 0;
        if (!nomos_ui_comp_read_win_frame(comp, idx, &arena, &base_x, &base_y, &wx, &wy, &ww, &wh)) {
            continue;
        }
        if (mx < wx || mx >= wx + ww || my < wy || my >= wy + wh) {
            continue;
        }

        int32_t off_x = wx - base_x;
        int32_t off_y = wy - base_y;
        if (left_just_pressed) {
            (void)nomos_compositor_bring_to_front(comp, idx);
        }

        bool can_float_drag = (!comp->wm_enabled || comp->wm_mode == NOMOS_WM_FLOAT);

        /* Bottom-right 18*s x 18*s corner grip initiates live Window Resize in Float mode! */
        if (can_float_drag && left_just_pressed && mx >= wx + ww - 18 * s && my >= wy + wh - 18 * s) {
            comp->windows[idx].has_pos  = true;
            comp->windows[idx].pos_x    = wx;
            comp->windows[idx].pos_y    = wy;
            comp->windows[idx].has_size = true;
            comp->windows[idx].size_w   = ww;
            comp->windows[idx].size_h   = wh;
            comp->drag_kind             = COMP_DRAG_RESIZE;
            comp->dragging_slot         = idx;
            comp->drag_grab_dx          = mx;
            comp->drag_grab_dy          = my;
            comp->drag_orig_w           = ww;
            comp->drag_orig_h           = wh;
            if (handled_out != NULL) {
                *handled_out = true;
            }
            return NOMOS_OK;
        }

        /* Titlebar press initiates live window dragging in Float mode (or focus in Tiled mode)! */
        if (left_just_pressed && my >= wy && my < wy + 24 * s) {
            if (can_float_drag) {
                comp->drag_kind     = COMP_DRAG_MOVE;
                comp->dragging_slot = idx;
                comp->drag_grab_dx  = mx - wx;
                comp->drag_grab_dy  = my - wy;
            }
            if (handled_out != NULL) {
                *handled_out = true;
            }
            return NOMOS_OK;
        }

        /* Ignore widget hits outside the window's clipped client area! */
        if (mx < wx + s || mx >= wx + ww - s || my < wy + 24 * s || my >= wy + wh - s) {
            break;
        }

        const ndron_val_t* fmap    = ndron_tagged_inner(ndron_root(arena));
        const ndron_val_t* widgets = ndron_map_get_kw(arena, fmap, ":widgets");
        if (widgets == NULL || widgets->kind != (uint8_t)NDRON_LIST) {
            if (left_just_pressed && handled_out != NULL) {
                *handled_out = true;
            }
            break;
        }
        for (uint32_t i = 0U; i < widgets->sym_or_len; ++i) {
            const ndron_val_t* wmap   = ndron_tagged_inner(ndron_list_get(widgets, i));
            const ndron_val_t* wb     = ndron_map_get_kw(arena, wmap, ":bounds");
            const ndron_val_t* id_v   = ndron_map_get_kw(arena, wmap, ":id");
            const ndron_val_t* role_v = ndron_map_get_kw(arena, wmap, ":role");
            const ndron_val_t* val_v  = ndron_map_get_kw(arena, wmap, ":value");
            const ndron_val_t* rng_v  = ndron_map_get_kw(arena, wmap, ":range");
            const ndron_val_t* buf_v  = ndron_map_get_kw(arena, wmap, ":buffer");
            if (wb == NULL || wb->sym_or_len < 4U || id_v == NULL || role_v == NULL) {
                continue;
            }
            int32_t cx = (int32_t)ndron_list_get(wb, 0U)->as.i64 + off_x;
            int32_t cy = (int32_t)ndron_list_get(wb, 1U)->as.i64 + off_y;
            int32_t cw = (int32_t)ndron_list_get(wb, 2U)->as.i64;
            int32_t ch = (int32_t)ndron_list_get(wb, 3U)->as.i64;
            if (mx < cx || mx >= cx + cw || my < cy || my >= cy + ch) {
                continue;
            }
            uint32_t    id_len = 0U;
            const char* id_str = ndron_sym_lookup(arena, id_v->sym_or_len, &id_len);
            const char* role   = ndron_sym_lookup(arena, role_v->sym_or_len, NULL);

            if (ui_streq(role, "button") && left_just_pressed) {
                nomos_status_t st = comp_emit_intent(comp, idx, id_str, id_len, "invoke", 1);
                if (st == NOMOS_OK && handled_out != NULL) {
                    *handled_out = true;
                }
                return st;
            }
            if (ui_streq(role, "slider") && left_down && rng_v != NULL && rng_v->sym_or_len >= 2U) {
                int64_t lo    = ndron_list_get(rng_v, 0U)->as.i64;
                int64_t hi    = ndron_list_get(rng_v, 1U)->as.i64;
                int64_t denom = cw > 1 ? (int64_t)(cw - 1) : 1;
                int64_t nv    = lo + ((int64_t)(mx - cx) * (hi - lo)) / denom;
                if (nv < lo) {
                    nv = lo;
                }
                if (nv > hi) {
                    nv = hi;
                }
                int64_t cur = val_v != NULL ? val_v->as.i64 : lo;
                if (nv != cur || left_just_pressed) {
                    nomos_status_t st = comp_emit_intent(comp, idx, id_str, id_len, "set-value", nv);
                    if (st == NOMOS_OK && handled_out != NULL) {
                        *handled_out = true;
                    }
                    return st;
                }
            }
            if (ui_streq(role, "text-editor") && left_just_pressed) {
                uint32_t scroll_top = 0U;
                if (buf_v != NULL && buf_v->kind == (uint8_t)NDRON_CAP) {
                    const void* tb = nomos_ui_comp_resolve_buffer_cap(comp, buf_v->sym_or_len);
                    if (tb != NULL && ndron_validate(tb, NDRON_ARENA_QUANTUM) == NDRON_OK) {
                        const ndron_val_t* sv = ndron_map_get_kw(tb, ndron_tagged_inner(ndron_root(tb)), ":scroll");
                        if (sv != NULL && sv->kind == (uint8_t)NDRON_INT64 && sv->as.i64 > 0) {
                            scroll_top = (uint32_t)sv->as.i64;
                        }
                    }
                }
                int32_t        row_h    = 19 * s;
                int32_t        gutter_w = 42 * s;
                int32_t        rel_y    = my - (cy + 6 * s);
                int32_t        rel_x    = mx - (cx + gutter_w + 8 * s);
                uint32_t       ln       = scroll_top + (uint32_t)(rel_y > 0 ? (rel_y / row_h) : 0);
                uint32_t       col      = (uint32_t)(rel_x > 0 ? (rel_x / (NOMOS_FONT_W * s)) : 0);
                int64_t        packed   = ((int64_t)ln << 16U) | (int64_t)(col & 0xFFFFU);
                nomos_status_t st       = comp_emit_intent(comp, idx, id_str, id_len, "set-cursor", packed);
                if (st == NOMOS_OK && handled_out != NULL) {
                    *handled_out = true;
                }
                return st;
            }
        }
        if (left_just_pressed && handled_out != NULL) {
            *handled_out = true;
        }
        break;
    }
    return NOMOS_OK;
}
