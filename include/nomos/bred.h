#ifndef NOMOS_BRED_H
#define NOMOS_BRED_H

#include <nomos/ipc.h>
#include <nomos/ndron.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Milestone M10 — Native Freestanding `Bred` `^TextBuffer` Code Editor.
 *
 * Clean-room freestanding adaptation of `summa/bred`:
 *  - Zero-allocation multi-line code buffer with smart C23/Scheme indentation,
 *    cursor navigation, Emacs/Bred chord bindings + physical Arrow/Home/End keys,
 *    and a 64-step delta Undo/Redo log.
 *  - Publishes zero-parse 16 KB `DRON v2` `^TextBuffer` arenas over lock-free
 *    `PublishSlot` capabilities so `compositor` rasterizes live syntax-highlighted
 *    code and AI Agents inspect/edit buffers without string screen-scraping.
 */

#define NOMOS_BRED_MAX_LINES 48U
#define NOMOS_BRED_LINE_CAP 96U
#define NOMOS_BRED_UNDO_CAP 64U

/* Single-byte non-printable HID navigation key codes */
#define NOMOS_KEY_UP 0x11
#define NOMOS_KEY_DOWN 0x12
#define NOMOS_KEY_LEFT 0x13
#define NOMOS_KEY_RIGHT 0x14
#define NOMOS_KEY_HOME 0x15
#define NOMOS_KEY_END 0x16
#define NOMOS_KEY_DEL_FWD 0x7F

typedef enum nomos_bred_lang {
    NOMOS_BRED_LANG_C23    = 0,
    NOMOS_BRED_LANG_SCHEME = 1,
} nomos_bred_lang_t;

typedef enum nomos_bred_op_kind {
    NOMOS_BRED_OP_INS_CHAR   = 1,
    NOMOS_BRED_OP_DEL_CHAR   = 2,
    NOMOS_BRED_OP_SPLIT_LINE = 3,
    NOMOS_BRED_OP_JOIN_LINE  = 4,
} nomos_bred_op_kind_t;

typedef struct nomos_bred_undo_op {
    uint8_t  kind;
    uint16_t line;
    uint16_t col;
    char     ch;
} nomos_bred_undo_op_t;

typedef struct nomos_bred {
    char                 name[32];
    nomos_bred_lang_t    lang;
    uint32_t             line_count;
    char                 lines[NOMOS_BRED_MAX_LINES][NOMOS_BRED_LINE_CAP];
    uint16_t             line_lens[NOMOS_BRED_MAX_LINES];
    uint32_t             cursor_line;
    uint32_t             cursor_col;
    uint32_t             goal_col;
    uint32_t             scroll_top;
    uint32_t             visible_rows;
    uint64_t             revision;
    bool                 dirty;
    uint32_t             undo_len;
    uint32_t             undo_cursor;
    nomos_bred_undo_op_t undo_ops[NOMOS_BRED_UNDO_CAP];
} nomos_bred_t;

void nomos_bred_init(nomos_bred_t* ed, const char* name, nomos_bred_lang_t lang);

void nomos_bred_set_text(nomos_bred_t* ed, const char* text);

size_t nomos_bred_to_string(const nomos_bred_t* ed, char* out_buf, size_t out_cap);

bool nomos_bred_insert_char(nomos_bred_t* ed, char ch);
bool nomos_bred_backspace(nomos_bred_t* ed);
bool nomos_bred_delete_forward(nomos_bred_t* ed);
bool nomos_bred_kill_line(nomos_bred_t* ed);

void nomos_bred_set_cursor(nomos_bred_t* ed, uint32_t line, uint32_t col);
void nomos_bred_move_cursor(nomos_bred_t* ed, int32_t dline, int32_t dcol);
void nomos_bred_move_bol(nomos_bred_t* ed);
void nomos_bred_move_eol(nomos_bred_t* ed);

bool nomos_bred_undo(nomos_bred_t* ed);
bool nomos_bred_redo(nomos_bred_t* ed);

/* Processes printable ASCII, `\n`, `\b`, `\t`, Arrow/Home/End keys, and Ctrl+A/E/P/N/B/F/K/Z/Y */
bool nomos_bred_handle_key(nomos_bred_t* ed, char key_code);

/* Serializes live buffer state into a zero-parse 16 KB `DRON v2` `^TextBuffer` arena */
nomos_status_t nomos_bred_build_dron(const nomos_bred_t* ed, void* arena_16k, uint32_t* bytes_out);

/* Restores a `nomos_bred_t` directly from a `DRON v2` `^TextBuffer` arena (e.g. after disk recovery) */
nomos_status_t nomos_bred_load_dron(nomos_bred_t* ed, const void* arena_16k, size_t arena_cap);

/* Publishes the `^TextBuffer` arena into a triple-buffered `PublishSlot` for `compositor` */
nomos_status_t nomos_bred_publish_slot(
    const nomos_bred_t* ed, nomos_kernel_t* kernel, uint32_t owner_pid, nomos_cap_t slot_write_cap, uint64_t* gen_out);

#ifdef __cplusplus
}
#endif

#endif /* NOMOS_BRED_H */
