/*
 * TTOS 1.0 - TT-UI: retained-mode widget toolkit for ring-3 programs (C11)
 *
 * FROZEN INTERFACE (owner: architect, spec rev 4 §7.6).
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
 *   - Text is UTF-8. Rendering is ASCII (8x16 font): ae/oe/ue/Ae/Oe/Ue/ss
 *     for the German umlauts and sharp s, '?' for every other non-ASCII code point.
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
int64_t ttui_append_text(ttui_window_t* win, ttui_id_t id, const char* text);   /* textbox only */
/* progress: 0..100 (clamped); checkbox: 0/1. */
int64_t ttui_set_value(ttui_window_t* win, ttui_id_t id, int32_t value);
int64_t ttui_get_value(const ttui_window_t* win, ttui_id_t id);
int64_t ttui_set_visible(ttui_window_t* win, ttui_id_t id, bool visible);
int64_t ttui_set_enabled(ttui_window_t* win, ttui_id_t id, bool enabled);
int64_t ttui_focus(ttui_window_t* win, ttui_id_t id);          /* input or button */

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

TTOS_EXTERN_C_END
