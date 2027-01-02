#ifndef NOMOS_UI_H
#define NOMOS_UI_H

#include <nomos/ipc.h>
#include <nomos/ndron.h>
#include <nomos/vecfont.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Milestones M5 & M7 — OS Compositor, Crisp 8x16 Font Rasterizer, Immediate-Mode `^UiFrame`
 * Semantic UI, SPIR-V `^Canvas` Escape Hatch, Interactive Mouse Hit-Testing, & Day-1
 * `UiInspect` / `UiAct` AI Agent Bus.
 *
 * Applications author UI with immediate-mode calls (`nomos_ui_button`, `nomos_ui_button_row`,
 * `nomos_ui_slider`, `nomos_ui_label`, `nomos_ui_text_editor`, `nomos_ui_canvas_spirv`),
 * emitting a zero-parse `^UiFrame` DRON v2 widget tree over a triple-buffered `PublishSlot`
 * to `compositor`. Both user pointer input and AI Agents route `^UiIntent` messages through
 * the exact same capability-gated semantic event channel.
 */

#define NOMOS_SPIRV_MAGIC 0x07230203U
#define NOMOS_UI_MAX_WIDGETS 36U
#define NOMOS_UI_MAX_WINDOWS 8U
#define NOMOS_UI_MAX_INTENTS 16U
#define NOMOS_WM_MAX_WORKSPACES 4U

#define NOMOS_FONT_W 8
#define NOMOS_FONT_H 16

typedef enum nomos_wm_mode {
    NOMOS_WM_FLOAT = 0,
    NOMOS_WM_TILED = 1,
} nomos_wm_mode_t;

typedef enum nomos_theme_id {
    NOMOS_THEME_MIDNIGHT      = 0,
    NOMOS_THEME_PAPER         = 1,
    NOMOS_THEME_HIGH_CONTRAST = 2,
} nomos_theme_id_t;

typedef struct nomos_ui_theme {
    uint32_t desktop_bg;
    uint32_t win_bg;
    uint32_t win_border;
    uint32_t header_bg;
    uint32_t widget_bg;
    uint32_t accent;
    uint32_t text_fg;
} nomos_ui_theme_t;

typedef struct nomos_ui_widget_spec {
    const char* role;
    const char* id_kw;
    char        id_buf[24];
    char        label_buf[160];
    int64_t     val;
    int64_t     min_val;
    int64_t     max_val;
    int32_t     x;
    int32_t     y;
    int32_t     w;
    int32_t     h;
    uint32_t    aux_rgba;
    uint32_t    cap_slot;
    bool        has_cap;
} nomos_ui_widget_spec_t;

typedef struct nomos_ui_pending_intent {
    bool    valid;
    char    target_kw[24];
    char    op[16];
    int64_t value;
} nomos_ui_pending_intent_t;

typedef struct nomos_ui_client {
    nomos_kernel_t*           kernel;
    uint32_t                  app_pid;
    nomos_cap_t               slot_write_cap;
    nomos_cap_t               intent_recv_ep;
    const char*               window_title;
    int32_t                   win_x;
    int32_t                   win_y;
    int32_t                   win_w;
    int32_t                   win_h;
    int32_t                   scale;
    int32_t                   layout_cursor_y;
    uint32_t                  widget_count;
    nomos_ui_widget_spec_t    widgets[NOMOS_UI_MAX_WIDGETS];
    uint32_t                  intent_count;
    nomos_ui_pending_intent_t intents[NOMOS_UI_MAX_INTENTS];
} nomos_ui_client_t;

typedef uint64_t nomos_ui_cap_t;

typedef struct nomos_comp_window {
    bool        active;
    uint32_t    owner_pid;
    uint32_t    gen;
    nomos_cap_t slot_read_cap;
    nomos_cap_t intent_send_ep;
    uint8_t     ws_mask; /* Bitmask of workspaces (bit 0..3) where window is visible */
    bool        has_pos;
    int32_t     pos_x;
    int32_t     pos_y;
    bool        has_size;
    int32_t     size_w;
    int32_t     size_h;
} nomos_comp_window_t;

typedef struct nomos_compositor {
    nomos_kernel_t*     kernel;
    uint32_t            comp_pid;
    uint32_t            focused_slot;
    uint32_t            z_count;
    uint32_t            z_order[NOMOS_UI_MAX_WINDOWS]; /* Bottom-to-top stacking order */
    uint8_t             drag_kind;                     /* 0=none, 1=move, 2=resize, 3=split_v, 4=split_h */
    uint32_t            dragging_slot;
    int32_t             drag_grab_dx;
    int32_t             drag_grab_dy;
    int32_t             drag_orig_w;
    int32_t             drag_orig_h;
    int32_t             desktop_scale;
    bool                wm_enabled;
    nomos_wm_mode_t     wm_mode;
    uint32_t            active_workspace; /* 0..3 */
    int32_t             screen_w;
    int32_t             screen_h;
    int32_t             split_x_permille; /* Master/Left split ratio (250..750, default 580) */
    int32_t             split_y_permille; /* Left-column vertical split ratio (220..780, default 450) */
    nomos_comp_window_t windows[NOMOS_UI_MAX_WINDOWS];
} nomos_compositor_t;

/* Validates a SPIR-V 1.x binary shader module before embedding in a `^Canvas` node */
bool nomos_spirv_verify(const uint32_t* words, size_t word_count);

nomos_ui_theme_t nomos_ui_get_theme(nomos_theme_id_t preset);

/* Crisp 8x16 monospace bitmap glyph & pointer cursor primitives */
void nomos_fb_draw_char(uint32_t* fb, uint32_t fb_w, uint32_t fb_h, int32_t x, int32_t y, char c, uint32_t fg_rgba);

void nomos_fb_draw_text(uint32_t*   fb,
                        uint32_t    fb_w,
                        uint32_t    fb_h,
                        int32_t     x,
                        int32_t     y,
                        int32_t     max_w,
                        const char* text,
                        uint32_t    fg_rgba);

void nomos_fb_draw_cursor(uint32_t* fb, uint32_t fb_w, uint32_t fb_h, int32_t cx, int32_t cy, bool pressed);

/* Immediate-mode client API */
void nomos_ui_client_init(nomos_ui_client_t* ui,
                          nomos_kernel_t*    k,
                          uint32_t           app_pid,
                          nomos_cap_t        slot_write_cap,
                          nomos_cap_t        intent_recv_ep);

void nomos_ui_set_scale(nomos_ui_client_t* ui, int32_t scale);

void nomos_ui_begin(nomos_ui_client_t* ui, const char* window_title, int32_t x, int32_t y, int32_t w, int32_t h);

bool nomos_ui_button(nomos_ui_client_t* ui, const char* id_kw, const char* label);

bool nomos_ui_button_row(nomos_ui_client_t* ui,
                         uint32_t           count,
                         const char* const* id_kws,
                         const char* const* labels,
                         int32_t*           clicked_idx_out);

bool nomos_ui_slider(
    nomos_ui_client_t* ui, const char* id_kw, const char* label, int64_t* val_inout, int64_t min_val, int64_t max_val);

void nomos_ui_label(nomos_ui_client_t* ui, const char* id_kw, const char* text, uint32_t fg_rgba);

void nomos_ui_text_editor(nomos_ui_client_t* ui, const char* id_kw, uint32_t buffer_cap_slot_idx, int64_t cursor_line);

bool nomos_ui_text_editor_ex(nomos_ui_client_t* ui,
                             const char*        id_kw,
                             uint32_t           buffer_cap_slot_idx,
                             int32_t            height_px,
                             uint32_t*          clicked_line_out,
                             uint32_t*          clicked_col_out);

nomos_status_t nomos_ui_canvas_spirv(nomos_ui_client_t* ui,
                                     const char*        id_kw,
                                     int32_t            w,
                                     int32_t            h,
                                     const uint32_t*    spirv_words,
                                     size_t             spirv_word_count,
                                     uint32_t           clear_rgba);

nomos_status_t nomos_ui_end(nomos_ui_client_t* ui, uint64_t* published_gen_out);

/* OS Compositor, Draggable Z-Order Stack, Pointer Hit-Testing, & Day-1 AI Agent Bus */
void nomos_compositor_init(nomos_compositor_t* comp, nomos_kernel_t* k, uint32_t comp_pid);

void nomos_compositor_set_scale(nomos_compositor_t* comp, int32_t scale);

bool nomos_compositor_bring_to_front(nomos_compositor_t* comp, uint32_t win_slot);

uint32_t nomos_compositor_top_window(const nomos_compositor_t* comp);

bool nomos_compositor_window_pos(const nomos_compositor_t* comp, uint32_t win_slot, int32_t* x_out, int32_t* y_out);

bool nomos_compositor_set_window_pos(nomos_compositor_t* comp, uint32_t win_slot, int32_t x, int32_t y);

bool nomos_compositor_set_window_size(nomos_compositor_t* comp, uint32_t win_slot, int32_t w, int32_t h);

/* Tiling Window Manager & 4-Workspace Switcher API */
void nomos_compositor_enable_wm(nomos_compositor_t* comp,
                                int32_t             screen_w,
                                int32_t             screen_h,
                                nomos_wm_mode_t     initial_mode);

bool nomos_compositor_set_window_workspaces(nomos_compositor_t* comp, uint32_t win_slot, uint8_t ws_mask);

bool nomos_compositor_switch_workspace(nomos_compositor_t* comp, uint32_t ws_idx);

void nomos_compositor_toggle_wm_mode(nomos_compositor_t* comp);

void nomos_compositor_cycle_focus(nomos_compositor_t* comp);

bool nomos_compositor_get_window_rect(const nomos_compositor_t* comp,
                                      uint32_t                  win_slot,
                                      int32_t*                  x_out,
                                      int32_t*                  y_out,
                                      int32_t*                  w_out,
                                      int32_t*                  h_out,
                                      bool*                     visible_out);

nomos_status_t nomos_compositor_register_window(nomos_compositor_t* comp,
                                                uint32_t            owner_pid,
                                                nomos_cap_t         slot_read_cap,
                                                nomos_cap_t         intent_send_ep,
                                                nomos_ui_cap_t*     inspect_cap_out,
                                                nomos_ui_cap_t*     act_cap_out);

nomos_status_t nomos_compositor_derive_inspect_only(const nomos_compositor_t* comp,
                                                    nomos_ui_cap_t            full_cap,
                                                    nomos_ui_cap_t*           inspect_only_out);

nomos_status_t nomos_compositor_inspect(const nomos_compositor_t* comp,
                                        nomos_ui_cap_t            inspect_cap,
                                        const void**              uiframe_dron_ro_out,
                                        uint64_t*                 frame_gen_out);

nomos_status_t nomos_compositor_act(nomos_compositor_t* comp,
                                    uint32_t            agent_pid,
                                    nomos_ui_cap_t      act_cap,
                                    nomos_cap_t         intent_dron_arena_cap);

/* Routes physical mouse/tablet clicks & drags into semantic `^UiIntent` messages */
nomos_status_t nomos_compositor_pointer_event(
    nomos_compositor_t* comp, int32_t mx, int32_t my, bool left_down, bool left_just_pressed, bool* handled_out);

nomos_status_t nomos_compositor_render_rgba(const nomos_compositor_t* comp,
                                            nomos_theme_id_t          theme_id,
                                            uint32_t*                 fb_rgba,
                                            uint32_t                  fb_w,
                                            uint32_t                  fb_h,
                                            uint32_t*                 widgets_drawn_out);

nomos_status_t nomos_compositor_render_desktop(const nomos_compositor_t* comp,
                                               nomos_theme_id_t          theme_id,
                                               const char*               status_left,
                                               const char*               status_right,
                                               int32_t                   cursor_x,
                                               int32_t                   cursor_y,
                                               bool                      cursor_down,
                                               uint32_t                  anim_tick,
                                               uint32_t*                 fb_rgba,
                                               uint32_t                  fb_w,
                                               uint32_t                  fb_h,
                                               uint32_t*                 widgets_drawn_out);

#ifdef __cplusplus
}
#endif

#endif /* NOMOS_UI_H */
