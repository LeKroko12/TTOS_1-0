/*
 * TTOS 1.0 - TT-UI: retained-mode widget toolkit for ring-3 programs (C11)
 *
 * FROZEN INTERFACE (owner: architect, spec rev 7 §7.6, rev 9 §7.24, rev 10 §7.26).
 * Implementation: wm (userspace/tt_ui/src/), linked into every user program.
 * Consumers: C programs in userspace/apps/, MicroPython module `tt_ui`
 * (sched_abi, userspace/runtimes/micropython/port/), QuickJS (M5c).
 *
 * Model
 *   - One ttui_window_t wraps one user window (TTOS_SYS_WIN_*). Widgets are
 *     placed at absolute content coordinates (x, y) in pixels.
 *   - TT-UI owns the surface: it repaints dirty widgets and presents only the
 *     dirty rectangle. Colours follow the system theme (ttos_sysinfo_t.theme_dark),
 *     re-read on TTOS_EV_REDRAW and TTOS_EV_FOCUS_IN.
 *   - Text is UTF-8, rendered with the 8x16 font of spec rev 7 §6.10 (ASCII,
 *     Latin-1, selected symbols); other code points are drawn as U+FFFD.
 *   - All callbacks run synchronously inside ttui_run()/ttui_pump(), on the
 *     caller's stack, one at a time. Callbacks may call every ttui_* function,
 *     including ttui_close() and ttui_add_*(), but not ttui_run()/ttui_pump().
 *   - Single-threaded. No function blocks except ttui_run() and ttui_pump().
 *
 * Errors: functions returning int64_t/ttui_id_t return >= 0 on success and a
 * TTOS_ERR_* code otherwise (TTOS_ERR_BADF: closed window or unknown id,
 * TTOS_ERR_INVAL: wrong widget kind or bad argument, TTOS_ERR_LIMIT: too many
 * widgets/timers, TTOS_ERR_NOMEM).
 */
#pragma once

#include "ttos.h"

TTOS_EXTERN_C_BEGIN

/* ---- limits & metrics --------------------------------------------------- */

#define TTUI_MAX_WIDGETS   64     /* per window                                     */
#define TTUI_MAX_TIMERS     8     /* per window                                     */
#define TTUI_TEXT_MAX     255     /* bytes per label/button/input/checkbox text     */
#define TTUI_TEXTBOX_MAX 8192     /* bytes kept per textbox, oldest lines dropped   */

#define TTUI_FONT_W         8
#define TTUI_FONT_H        16
#define TTUI_ROW_H         28     /* height of button, input and checkbox           */

/* ---- widget kinds (ttui_kind) -------------------------------------------- */

#define TTUI_LABEL          1
#define TTUI_BUTTON         2
#define TTUI_INPUT          3
#define TTUI_CHECKBOX       4
#define TTUI_TEXTBOX        5
#define TTUI_PROGRESS       6
#define TTUI_CANVAS         7

/* ---- theme colour roles (ttui_color) ------------------------------------- */

#define TTUI_COLOR_BG       0     /* window background                              */
#define TTUI_COLOR_FG       1     /* primary text                                   */
#define TTUI_COLOR_MUTED    2     /* secondary text, placeholders                   */
#define TTUI_COLOR_ACCENT   3     /* primary buttons, focus ring, progress          */
#define TTUI_COLOR_PANEL    4     /* input / textbox background                     */
#define TTUI_COLOR_OK       5
#define TTUI_COLOR_WARN     6
#define TTUI_COLOR_DANGER   7

/* ---- types --------------------------------------------------------------- */

typedef struct ttui_window ttui_window_t;   /* opaque, owned by the caller       */
typedef int32_t ttui_id_t;                  /* widget id >= 1, or TTOS_ERR_*     */

/* Button click, input submit (Enter), checkbox toggle. */
typedef void (*ttui_event_fn)(ttui_window_t* win, ttui_id_t id, void* user);
/* Canvas mouse: ev->type is TTOS_EV_MOUSE_DOWN/UP/MOVE, ev->x/y are relative
 * to the canvas origin. MOVE is delivered only while a button is held. */
typedef void (*ttui_mouse_fn)(ttui_window_t* win, ttui_id_t id, const ttos_event_t* ev, void* user);
/* TTOS_EV_KEY_DOWN that no focused input/button consumed. */
typedef void (*ttui_key_fn)(ttui_window_t* win, const ttos_event_t* ev, void* user);
typedef void (*ttui_timer_fn)(ttui_window_t* win, int64_t timer_id, void* user);
/* Close button clicked: return true to close, false to keep the window. */
typedef bool (*ttui_close_fn)(ttui_window_t* win, void* user);

/* ---- windows -------------------------------------------------------------- */

/* Creates and shows a window (size clamped to TTOS_WIN_MIN/MAX).
 * Returns NULL on error; the reason is available via ttui_last_error(). */
ttui_window_t* ttui_window_create(const char* title, int32_t width, int32_t height);
int64_t        ttui_last_error(void);
/* Closes the window if still open and frees the object. NULL is a no-op. */
void           ttui_window_destroy(ttui_window_t* win);
/* Closes the kernel window (TTOS_SYS_WIN_DESTROY). The object stays valid:
 * every later call except ttui_window_destroy/ttui_is_open returns TTOS_ERR_BADF. */
void           ttui_close(ttui_window_t* win);
bool           ttui_is_open(const ttui_window_t* win);
int64_t        ttui_set_title(ttui_window_t* win, const char* title);
int32_t        ttui_width(const ttui_window_t* win);    /* content size after clamping */
int32_t        ttui_height(const ttui_window_t* win);
bool           ttui_is_dark(const ttui_window_t* win);
uint32_t       ttui_color(const ttui_window_t* win, int role);   /* 0xRRGGBB */

int64_t        ttui_on_key(ttui_window_t* win, ttui_key_fn fn, void* user);
int64_t        ttui_on_close(ttui_window_t* win, ttui_close_fn fn, void* user);

/* Periodic timer, first call after interval_ms (>= 10). Returns timer id >= 1. */
int64_t        ttui_add_timer(ttui_window_t* win, uint32_t interval_ms, ttui_timer_fn fn, void* user);
int64_t        ttui_remove_timer(ttui_window_t* win, int64_t timer_id);

/* ---- widgets -------------------------------------------------------------- */

ttui_id_t ttui_add_label(ttui_window_t* win, const char* text, int32_t x, int32_t y);
/* width 0 = text width + 24 px */
ttui_id_t ttui_add_button(ttui_window_t* win, const char* text, int32_t x, int32_t y, int32_t width,
                          ttui_event_fn on_click, void* user);
ttui_id_t ttui_add_input(ttui_window_t* win, const char* placeholder, int32_t x, int32_t y, int32_t width,
                         ttui_event_fn on_submit, void* user);
ttui_id_t ttui_add_checkbox(ttui_window_t* win, const char* text, int32_t x, int32_t y,
                            ttui_event_fn on_change, void* user);
/* Read-only multi-line text with its own scrollbar (mouse wheel not required). */
ttui_id_t ttui_add_textbox(ttui_window_t* win, int32_t x, int32_t y, int32_t width, int32_t height);
ttui_id_t ttui_add_progress(ttui_window_t* win, int32_t x, int32_t y, int32_t width);
/* Canvas with its own retained pixel buffer, initially TTUI_COLOR_PANEL. */
ttui_id_t ttui_add_canvas(ttui_window_t* win, int32_t x, int32_t y, int32_t width, int32_t height,
                          ttui_mouse_fn on_mouse, void* user);

int       ttui_kind(const ttui_window_t* win, ttui_id_t id);   /* TTUI_* or TTOS_ERR_* */

/* label, button, input, checkbox: replace text (truncated to TTUI_TEXT_MAX);
 * textbox: replace whole content. */
int64_t ttui_set_text(ttui_window_t* win, ttui_id_t id, const char* text);
/* Copies the text (UTF-8 as stored, NUL-terminated, truncated to cap-1).
 * Returns the full length. Textbox returns its whole content. */
int64_t ttui_get_text(const ttui_window_t* win, ttui_id_t id, char* buf, size_t cap);
int64_t ttui_append_text(ttui_window_t* win, ttui_id_t id, const char* text);   /* textbox or editor */
/* progress: 0..100 (clamped); checkbox: 0/1. */
int64_t ttui_set_value(ttui_window_t* win, ttui_id_t id, int32_t value);
int64_t ttui_get_value(const ttui_window_t* win, ttui_id_t id);
int64_t ttui_set_visible(ttui_window_t* win, ttui_id_t id, bool visible);
int64_t ttui_set_enabled(ttui_window_t* win, ttui_id_t id, bool enabled);
int64_t ttui_focus(ttui_window_t* win, ttui_id_t id);          /* input, button, list, textbox or editor */

/* ---- clipboard (spec rev 7 §7.6; syscall TTOS_SYS_CLIPBOARD, focus rule §4.7) -- */
/* label/button/input/checkbox/textbox text -> clipboard. 0 or TTOS_ERR_*. */
int64_t ttui_copy(ttui_window_t* win, ttui_id_t id);
/* input only: copy, then clear (no on_submit). */
int64_t ttui_cut(ttui_window_t* win, ttui_id_t id);
/* input only: insert the first clipboard line at the cursor; returns inserted bytes. */
int64_t ttui_paste(ttui_window_t* win, ttui_id_t id);
int64_t ttui_clipboard_set(const char* text, size_t len);
/* returns the full size; NUL-terminates if cap > size. */
int64_t ttui_clipboard_get(char* buf, size_t cap);

/* ---- canvas drawing (clipped to the canvas, colours 0xRRGGBB) --------------- */

int64_t ttui_canvas_clear(ttui_window_t* win, ttui_id_t id, uint32_t rgb);
int64_t ttui_canvas_pixel(ttui_window_t* win, ttui_id_t id, int32_t x, int32_t y, uint32_t rgb);
int64_t ttui_canvas_rect(ttui_window_t* win, ttui_id_t id, int32_t x, int32_t y, int32_t w, int32_t h,
                         uint32_t rgb);
int64_t ttui_canvas_line(ttui_window_t* win, ttui_id_t id, int32_t x0, int32_t y0, int32_t x1, int32_t y1,
                         uint32_t rgb);
int64_t ttui_canvas_text(ttui_window_t* win, ttui_id_t id, int32_t x, int32_t y, const char* text,
                         uint32_t rgb);

/* ---- event loop ------------------------------------------------------------ */

/* Dispatches events and timers of ALL open TT-UI windows of the process until
 * `win` is closed. Returns 0, or TTOS_ERR_BADF if `win` is already closed. */
int64_t ttui_run(ttui_window_t* win);
/* One dispatch round over all open windows: waits up to timeout_ms
 * (TTOS_POLL_NONBLOCK = 0) for the first event or due timer, then handles
 * everything pending. Returns the number of handled events/timers (>= 0). */
int64_t ttui_pump(int64_t timeout_ms);

/* ==== rev 9 additions (spec rev 9 §7.24) ===================================== */

#define TTUI_LIST          8
#define TTUI_TABS          9
#define TTUI_SCROLL       10
#define TTUI_MENU_BUTTON  11

#define TTUI_WIN_RESIZABLE   0x01u
#define TTUI_ANCHOR_LEFT     0x01u
#define TTUI_ANCHOR_TOP      0x02u
#define TTUI_ANCHOR_RIGHT    0x04u
#define TTUI_ANCHOR_BOTTOM   0x08u

#define TTUI_LIST_MAX_COLS     8
#define TTUI_LIST_MAX_ROWS  1024
#define TTUI_CELL_MAX        127   /* bytes per list cell                         */
#define TTUI_TABS_MAX          8
#define TTUI_MENU_MAX_ITEMS   16
#define TTUI_MAX_DEPTH         4   /* parent nesting                              */

#define TTUI_FD_OPEN  1
#define TTUI_FD_SAVE  2
#define TTUI_FD_DIR   3

typedef void (*ttui_list_fn)(ttui_window_t* win, ttui_id_t id, int32_t row, void* user);
typedef void (*ttui_menu_fn)(ttui_window_t* win, int32_t item, void* user);      /* -1 = cancelled */
typedef void (*ttui_text_fn)(ttui_window_t* win, const char* text_or_null, void* user);
typedef void (*ttui_choice_fn)(ttui_window_t* win, int32_t button, void* user);  /* -1 = Esc/close */
typedef void (*ttui_resize_fn)(ttui_window_t* win, int32_t width, int32_t height, void* user);

/* windows & layout */
ttui_window_t* ttui_window_create_ex(const char* title, int32_t width, int32_t height, uint32_t flags);
int64_t   ttui_on_resize(ttui_window_t* win, ttui_resize_fn fn, void* user);
int64_t   ttui_set_rect(ttui_window_t* win, ttui_id_t id, int32_t x, int32_t y, int32_t w, int32_t h);
int64_t   ttui_set_anchor(ttui_window_t* win, ttui_id_t id, uint32_t anchors);
/* parent 0 = window; TTUI_TABS (page = tab index) or TTUI_SCROLL (page 0) */
int64_t   ttui_set_parent(ttui_window_t* win, ttui_id_t id, ttui_id_t parent, int32_t page);

/* lists / tables */
ttui_id_t ttui_add_list(ttui_window_t* win, int32_t x, int32_t y, int32_t width, int32_t height,
                        ttui_list_fn on_select, ttui_list_fn on_activate, void* user);
int64_t   ttui_list_set_columns(ttui_window_t* win, ttui_id_t id, const char* const* titles,
                                const int32_t* widths, int32_t count);
int64_t   ttui_list_add_row(ttui_window_t* win, ttui_id_t id, const char* const* cells, int64_t data); /* row */
int64_t   ttui_list_set_cell(ttui_window_t* win, ttui_id_t id, int32_t row, int32_t col, const char* text);
int64_t   ttui_list_get_cell(const ttui_window_t* win, ttui_id_t id, int32_t row, int32_t col,
                             char* buf, size_t cap);                                   /* full length */
int64_t   ttui_list_get_data(const ttui_window_t* win, ttui_id_t id, int32_t row, int64_t* out);
int64_t   ttui_list_remove_row(ttui_window_t* win, ttui_id_t id, int32_t row);
int64_t   ttui_list_clear(ttui_window_t* win, ttui_id_t id);
int64_t   ttui_list_count(const ttui_window_t* win, ttui_id_t id);
int64_t   ttui_list_selected(const ttui_window_t* win, ttui_id_t id);   /* row, TTOS_ERR_NOENT = none */
int64_t   ttui_list_select(ttui_window_t* win, ttui_id_t id, int32_t row);   /* -1 clears */
int64_t   ttui_list_sort(ttui_window_t* win, ttui_id_t id, int32_t col, bool ascending);
int64_t   ttui_list_on_context(ttui_window_t* win, ttui_id_t id, ttui_list_fn fn, void* user);

/* tabs (value = active tab), scroll areas (value = offset) */
ttui_id_t ttui_add_tabs(ttui_window_t* win, int32_t x, int32_t y, int32_t width, int32_t height,
                        const char* const* labels, int32_t count, ttui_event_fn on_change, void* user);
ttui_id_t ttui_add_scroll(ttui_window_t* win, int32_t x, int32_t y, int32_t width, int32_t height);
int64_t   ttui_scroll_set_content(ttui_window_t* win, ttui_id_t id, int32_t content_height);
int64_t   ttui_scroll_to(ttui_window_t* win, ttui_id_t id, int32_t offset);

/* menus: "-" = separator, leading '!' = disabled; items are copied */
int64_t   ttui_popup_menu(ttui_window_t* win, int32_t x, int32_t y, const char* const* items,
                          int32_t count, ttui_menu_fn on_pick, void* user);
ttui_id_t ttui_add_menu_button(ttui_window_t* win, const char* text, int32_t x, int32_t y, int32_t width,
                               const char* const* items, int32_t count, ttui_menu_fn on_pick, void* user);

/* modal dialogs (own TT-UI window, one per parent window) */
int64_t   ttui_file_dialog(ttui_window_t* win, int mode, const char* title, const char* start_dir,
                           const char* extensions_or_null, ttui_text_fn on_done, void* user);
int64_t   ttui_confirm(ttui_window_t* win, const char* title, const char* text,
                       const char* const* buttons, int32_t count, ttui_choice_fn on_done, void* user);
int64_t   ttui_input_dialog(ttui_window_t* win, const char* title, const char* label,
                            const char* initial, ttui_text_fn on_done, void* user);

/* text selection (input, textbox), byte offsets on code point boundaries */
int64_t   ttui_get_selection(const ttui_window_t* win, ttui_id_t id, size_t* start, size_t* end);
int64_t   ttui_set_selection(ttui_window_t* win, ttui_id_t id, size_t start, size_t end);

/* event loop integration (QuickJS main loop, spec rev 9 §7.25) */
size_t    ttui_poll_items(ttos_poll_item_t* out, size_t max);   /* one WINDOW item per open window */
int64_t   ttui_next_timer_ms(void);                             /* 0 = due, -1 = no timer */

/* ==== rev 10 additions (spec rev 10 §7.26) ==================================== */

#define TTUI_EDITOR       12
#define TTUI_EDITOR_MAX   49152u     /* bytes of text (= TTOS_FILE_MAX)                  */

#define TTUI_ED_READONLY  0x01u
#define TTUI_ED_WRAP      0x02u      /* soft wrap, only together with TTUI_ED_READONLY    */
#define TTUI_ED_NO_GUTTER 0x04u      /* no line-number column                             */

#define TTUI_LANG_NONE    0u
#define TTUI_LANG_PY      1u
#define TTUI_LANG_JS      2u         /* also TypeScript                                   */
#define TTUI_LANG_C       3u         /* also C++                                          */
#define TTUI_LANG_RS      4u
#define TTUI_LANG_TTSH    5u

#define TTUI_HL_TEXT      0u         /* highlight classes, one per byte                   */
#define TTUI_HL_KEYWORD   1u
#define TTUI_HL_STRING    2u
#define TTUI_HL_COMMENT   3u
#define TTUI_HL_NUMBER    4u
#define TTUI_HL_PREPROC   5u
#define TTUI_HL_ACCENT    6u

#define TTUI_WATCH_MAX    8

/* classes[0..len) is preset to TTUI_HL_TEXT; len <= 1024 */
typedef void (*ttui_highlight_fn)(const char* line, size_t len, uint8_t* classes, void* user);
/* level-triggered; revents = TTOS_POLL_* bits; NVAL removes the watch after the call */
typedef void (*ttui_watch_fn)(int32_t watch_id, uint32_t revents, void* user);

/* editor */
ttui_id_t ttui_add_editor(ttui_window_t* win, int32_t x, int32_t y, int32_t width, int32_t height,
                          uint32_t flags, ttui_event_fn on_change, void* user);
int64_t   ttui_editor_set_text(ttui_window_t* win, ttui_id_t id, const char* text, size_t len);
int64_t   ttui_editor_get_text(const ttui_window_t* win, ttui_id_t id, char* buf, size_t cap); /* full length */
int64_t   ttui_editor_insert(ttui_window_t* win, ttui_id_t id, const char* text, size_t len);
int64_t   ttui_editor_set_cursor(ttui_window_t* win, ttui_id_t id, int32_t line, int32_t col);
int64_t   ttui_editor_get_cursor(const ttui_window_t* win, ttui_id_t id, int32_t* line, int32_t* col);
int64_t   ttui_editor_line_count(const ttui_window_t* win, ttui_id_t id);
int64_t   ttui_editor_set_flags(ttui_window_t* win, ttui_id_t id, uint32_t flags);
int64_t   ttui_editor_set_language(ttui_window_t* win, ttui_id_t id, uint32_t lang);
int64_t   ttui_editor_set_highlighter(ttui_window_t* win, ttui_id_t id, ttui_highlight_fn fn, void* user);
int64_t   ttui_editor_modified(const ttui_window_t* win, ttui_id_t id);                /* 1 / 0 */
int64_t   ttui_editor_set_modified(ttui_window_t* win, ttui_id_t id, bool modified);
int64_t   ttui_editor_scroll_to_end(ttui_window_t* win, ttui_id_t id);

/* built-in highlighter (TTUI_LANG_*), fills classes[0..len); 0 */
int64_t   ttui_highlight_line(uint32_t lang, const char* line, size_t len, uint8_t* classes);

/* extra NET_POLL sources of ttui_pump/ttui_run: TTOS_POLL_SOCKET or TTOS_POLL_AI */
int32_t   ttui_watch(uint32_t kind, int64_t handle, uint32_t events, ttui_watch_fn fn, void* user);
int64_t   ttui_unwatch(int32_t watch_id);

TTOS_EXTERN_C_END
