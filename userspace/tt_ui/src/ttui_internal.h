/*
 * TTOS 1.0 - TT-UI internal definitions
 */
#pragma once

#include "tt_ui.h"

#define TTUI_FOCUS_PAD      3
#define TTUI_BTN_RADIUS     6
#define TTUI_SCROLLBAR_W   12

typedef struct ttui_widget {
    ttui_id_t     id;
    int           kind;
    int32_t       x;
    int32_t       y;
    int32_t       w;
    int32_t       h;
    bool          visible;
    bool          enabled;
    bool          auto_width; /* button created with width == 0 */

    /* Text storage for label, button, input, checkbox */
    char          text[TTUI_TEXT_MAX + 1];
    char          placeholder[TTUI_TEXT_MAX + 1];

    /* Input editing state */
    size_t        cursor;
    int32_t       scroll_x;

    /* Checkbox (0/1) or Progress (0..100) */
    int32_t       value;

    /* Textbox storage (malloc'd TTUI_TEXTBOX_MAX + 1 bytes) */
    char*         tb_buf;
    size_t        tb_len;
    int32_t       tb_scroll;      /* first visible wrapped line index */
    int32_t       tb_total_lines; /* cached wrapped line count */

    /* Canvas storage (malloc'd w * h uint32_t pixels, 0xFFRRGGBB) */
    uint32_t*     canvas_px;

    /* Callbacks */
    ttui_event_fn on_event;
    ttui_mouse_fn on_mouse;
    void*         user;
} ttui_widget_t;

typedef struct ttui_timer {
    bool          active;
    int64_t       id;
    uint32_t      interval_ms;
    uint64_t      next_fire_ms;
    ttui_timer_fn fn;
    void*         user;
} ttui_timer_t;

struct ttui_window {
    int64_t       handle;
    bool          open;
    bool          close_pending;
    bool          destroy_pending;
    bool          is_dark;

    uint32_t*     surface;
    int32_t       width;
    int32_t       height;
    int32_t       stride_px;

    /* Dirty rectangle tracking (in content coordinates) */
    bool          full_dirty;
    bool          dirty_valid;
    int32_t       dirty_x0;
    int32_t       dirty_y0;
    int32_t       dirty_x1;
    int32_t       dirty_y1;

    /* Widgets */
    ttui_widget_t widgets[TTUI_MAX_WIDGETS];
    size_t        widget_count;
    ttui_id_t     next_widget_id;

    /* Focus & mouse interaction state */
    ttui_id_t     focused_id;
    ttui_id_t     pressed_id;      /* button or checkbox currently pressed */
    ttui_id_t     canvas_capture_id;
    ttui_id_t     sb_drag_id;      /* textbox whose scrollbar thumb is dragged */
    int32_t       sb_drag_offset;

    /* Window callbacks */
    ttui_key_fn   on_key;
    void*         on_key_user;
    ttui_close_fn on_close;
    void*         on_close_user;

    /* Timers */
    ttui_timer_t  timers[TTUI_MAX_TIMERS];
    int64_t       next_timer_id;
};

/* Global state shared across TT-UI translation units */
extern ttui_window_t* g_ttui_windows[TTOS_WIN_MAX_PER_PROC];
extern int            g_ttui_in_callback;
extern int64_t        g_ttui_last_error;

/* Window registry & lifecycle helpers (ttui_window.c) */
void           ttui_registry_add(ttui_window_t* win);
void           ttui_registry_remove(ttui_window_t* win);
void           ttui_refresh_theme(ttui_window_t* win);
void           ttui_finalize_deferred(void);
uint32_t       ttui_border_color(const ttui_window_t* win);
uint32_t       ttui_darken_rgb(uint32_t rgb, int delta);
void           ttui_mark_rect_dirty(ttui_window_t* win, int32_t x, int32_t y, int32_t w, int32_t h);
void           ttui_mark_widget_dirty(ttui_window_t* win, const ttui_widget_t* w);
void           ttui_mark_full_dirty(ttui_window_t* win);

/* Widget lookup helpers (ttui_widgets.c) */
ttui_widget_t* ttui_find_widget(ttui_window_t* win, ttui_id_t id);
const ttui_widget_t* ttui_find_widget_const(const ttui_window_t* win, ttui_id_t id);
bool           ttui_widget_is_focusable(const ttui_widget_t* w);
void           ttui_input_ensure_visible(ttui_widget_t* w);

/* Font & UTF-8 helpers (ttui_font.c) */
size_t         ttui_utf8_to_ascii(const char* src, size_t src_len, char* dst, size_t dst_cap);
int32_t        ttui_measure_utf8_px(const char* src);
int32_t        ttui_measure_utf8_prefix_px(const char* src, size_t byte_len);
size_t         ttui_utf8_prev_char(const char* s, size_t pos);
size_t         ttui_utf8_next_char(const char* s, size_t len, size_t pos);
void           ttui_draw_glyph_buf(uint32_t* buf, int32_t stride, int32_t buf_w, int32_t buf_h,
                                   int32_t clip_x0, int32_t clip_y0, int32_t clip_x1, int32_t clip_y1,
                                   int32_t x, int32_t y, char ch, uint32_t argb);
void           ttui_draw_ascii_buf(uint32_t* buf, int32_t stride, int32_t buf_w, int32_t buf_h,
                                   int32_t clip_x0, int32_t clip_y0, int32_t clip_x1, int32_t clip_y1,
                                   int32_t x, int32_t y, const char* ascii, size_t len, uint32_t argb);
void           ttui_draw_utf8_buf(uint32_t* buf, int32_t stride, int32_t buf_w, int32_t buf_h,
                                  int32_t clip_x0, int32_t clip_y0, int32_t clip_x1, int32_t clip_y1,
                                  int32_t x, int32_t y, const char* utf8, uint32_t argb);

/* Rendering helpers (ttui_draw.c) */
void           ttui_render_window(ttui_window_t* win);
void           ttui_flush_all_dirty(void);
int32_t        ttui_textbox_layout_info(const ttui_widget_t* w, int32_t* out_vis_rows,
                                        int32_t* out_cols, int32_t* out_total_lines);
void           ttui_textbox_thumb_rect(const ttui_widget_t* w, int32_t* out_track_y,
                                       int32_t* out_track_h, int32_t* out_thumb_y,
                                       int32_t* out_thumb_h);
