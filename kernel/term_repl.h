#ifndef NOMOS_KERNEL_TERM_REPL_H
#define NOMOS_KERNEL_TERM_REPL_H

#include <nomos/ui.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define NOMOS_TERM_HIST_MAX 64U
#define NOMOS_TERM_LINE_CAP 160U
#define NOMOS_TERM_MAX_VIS_ROWS 26U

extern const char BRED_C23_TEMPLATE[];
extern const char BRED_SCM_TEMPLATE[];

void term_clear(void);
void term_println(const char* s);

void render_nsh_ui_frame(uint32_t           win_slot,
                         const char* const* btn_ids,
                         const char* const* btn_labels,
                         int32_t*           clicked_btn_out,
                         const char*        cmd_text,
                         uint32_t           cmd_len,
                         bool               show_caret,
                         uint32_t           accent_rgba);

void run_el0_live_sandbox_demo(uintptr_t el0_code_arena,
                               uintptr_t el0_stack_arena,
                               uintptr_t el0_ro_dron_arena,
                               uintptr_t el0_peer_arena);

bool run_el0_cross_asid_ipc_demo(int64_t seed, int64_t* sum_out, uint64_t* uaf_ec_out, bool log_to_term);

bool compile_and_run_bred_el0(int64_t arg_x0, int64_t* result_out, char* status_buf, size_t status_cap);

void ai_agent_auto_tune_studio(uint32_t       agent_pid,
                               nomos_ui_cap_t inspect_cap,
                               nomos_ui_cap_t act_cap,
                               uint32_t*      preset_seq_inout,
                               char*          agent_status_out,
                               size_t         status_cap);

void exec_interactive_nsh_command(const char*       raw_line,
                                  uint32_t          agent_pid,
                                  nomos_ui_cap_t    studio_inspect_cap,
                                  nomos_ui_cap_t    studio_act_cap,
                                  uintptr_t         el0_code_arena,
                                  uintptr_t         el0_stack_arena,
                                  uintptr_t         el0_ro_dron_arena,
                                  uintptr_t         el0_peer_arena,
                                  nomos_theme_id_t* theme_inout,
                                  uint32_t*         agent_seq_inout,
                                  char*             agent_status_buf,
                                  size_t            agent_status_cap);

#endif /* NOMOS_KERNEL_TERM_REPL_H */
