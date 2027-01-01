#ifndef NOMOS_UI_H
#define NOMOS_UI_H

#include <nomos/ipc.h>
#include <nomos/ndron.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Milestone M5 — OS Compositor, Immediate-Mode `^UiFrame` Semantic UI,
 * SPIR-V `^Canvas` Escape Hatch, & Day-1 `UiInspect` / `UiAct` AI Agent Bus.
 *
 * Applications author UI with immediate-mode calls (`nomos_ui_button`, `nomos_ui_slider`,
 * `nomos_ui_text_buffer`, `nomos_ui_canvas`), emitting a zero-parse `^UiFrame` DRON v2
 * widget tree over a triple-buffered `PublishSlot` to `compositor`.
 */

#define NOMOS_SPIRV_MAGIC 0x07230203U
#define NOMOS_UI_MAX_WIDGETS 24U
#define NOMOS_UI_MAX_WINDOWS 8U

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
    const char* label;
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
    int32_t                   layout_cursor_y;
    uint32_t                  widget_count;
    nomos_ui_widget_spec_t    widgets[NOMOS_UI_MAX_WIDGETS];
    uint32_t                  intent_count;
    nomos_ui_pending_intent_t intents[8];
} nomos_ui_client_t;

typedef uint64_t nomos_ui_cap_t;

typedef struct nomos_comp_window {
    bool        active;
    uint32_t    owner_pid;
    uint32_t    gen;
    nomos_cap_t slot_read_cap;
    nomos_cap_t intent_send_ep;
} nomos_comp_window_t;

typedef struct nomos_compositor {
    nomos_kernel_t*     kernel;
    uint32_t            comp_pid;
    nomos_comp_window_t windows[NOMOS_UI_MAX_WINDOWS];
} nomos_compositor_t;

/* Validates a SPIR-V 1.x binary shader module before embedding in a `^Canvas` node */
bool nomos_spirv_verify(const uint32_t* words, size_t word_count);

nomos_ui_theme_t nomos_ui_get_theme(nomos_theme_id_t preset);

/* Immediate-mode client API */
void nomos_ui_client_init(nomos_ui_client_t* ui,
                          nomos_kernel_t*    k,
                          uint32_t           app_pid,
                          nomos_cap_t        slot_write_cap,
                          nomos_cap_t        intent_recv_ep);

void nomos_ui_begin(nomos_ui_client_t* ui, const char* window_title, int32_t x, int32_t y, int32_t w, int32_t h);

bool nomos_ui_button(nomos_ui_client_t* ui, const char* id_kw, const char* label);

bool nomos_ui_slider(
    nomos_ui_client_t* ui, const char* id_kw, const char* label, int64_t* val_inout, int64_t min_val, int64_t max_val);

void nomos_ui_text_editor(nomos_ui_client_t* ui, const char* id_kw, uint32_t buffer_cap_slot_idx, int64_t cursor_line);

nomos_status_t nomos_ui_canvas_spirv(nomos_ui_client_t* ui,
                                     const char*        id_kw,
                                     int32_t            w,
                                     int32_t            h,
                                     const uint32_t*    spirv_words,
                                     size_t             spirv_word_count,
                                     uint32_t           clear_rgba);

nomos_status_t nomos_ui_end(nomos_ui_client_t* ui, uint64_t* published_gen_out);

/* OS Compositor & Day-1 AI Agent / Accessibility Bus (`UiInspect` & `UiAct`) */
void nomos_compositor_init(nomos_compositor_t* comp, nomos_kernel_t* k, uint32_t comp_pid);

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

nomos_status_t nomos_compositor_render_rgba(const nomos_compositor_t* comp,
                                            nomos_theme_id_t          theme_id,
                                            uint32_t*                 fb_rgba,
                                            uint32_t                  fb_w,
                                            uint32_t                  fb_h,
                                            uint32_t*                 widgets_drawn_out);

#ifdef __cplusplus
}
#endif

#endif /* NOMOS_UI_H */
