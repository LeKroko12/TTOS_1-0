/*
 * TTOS 1.0 - TT-UI internal definitions (rev 9 §7.24)
 */
#pragma once

#include "tt_ui.h"

#define TTUI_FOCUS_PAD      3
#define TTUI_BTN_RADIUS     6
#define TTUI_SCROLLBAR_W   12
#define TTUI_LIST_HEADER_H 24
#define TTUI_LIST_ROW_H    22
#define TTUI_TABS_BAR_H    28
#define TTUI_MENU_ROW_H    24
#define TTUI_MENU_SEP_H     8
#define TTUI_ED_LINE_H     18
#define TTUI_ED_PAD         6

typedef struct ttui_list_row {
    int64_t data;
    char    cells[TTUI_LIST_MAX_COLS][TTUI_CELL_MAX + 1];
} ttui_list_row_t;

typedef struct ttui_list_data {
    int32_t          col_count;
    char             col_titles[TTUI_LIST_MAX_COLS][64];
    int32_t          col_widths[TTUI_LIST_MAX_COLS];
    ttui_list_row_t* rows;
    int32_t          row_count;
    int32_t          row_cap;
    int32_t          selected;
    int32_t          scroll_row;
    int32_t          sort_col;
    bool             sort_asc;
    ttui_list_fn     on_select;
    ttui_list_fn     on_activate;
    ttui_list_fn     on_context;
    void*            user;
    void*            context_user;
    uint64_t         last_click_ms;
    int32_t          last_click_row;
} ttui_list_data_t;

typedef struct ttui_tabs_data {
    int32_t count;
    char    labels[TTUI_TABS_MAX][64];
} ttui_tabs_data_t;

typedef struct ttui_menu_btn_data {
    int32_t      count;
    char         items[TTUI_MENU_MAX_ITEMS][64];
    ttui_menu_fn on_pick;
    void*        user;
} ttui_menu_btn_data_t;

typedef struct ttui_menu_state {
    bool         active;
    int32_t      x;
    int32_t      y;
    int32_t      w;
    int32_t      h;
    int32_t      count;
    char         items[TTUI_MENU_MAX_ITEMS][64];
    bool         sep[TTUI_MENU_MAX_ITEMS];
    bool         disabled[TTUI_MENU_MAX_ITEMS];
    int32_t      hover;
    ttui_menu_fn on_pick;
    void*        user;
} ttui_menu_state_t;

typedef struct ttui_ed_vrow {
    int32_t  line;
    uint32_t start;
    uint32_t end;
} ttui_ed_vrow_t;

typedef struct ttui_editor_data {
    char*             buf;          /* malloc'd TTUI_EDITOR_MAX + 1 bytes */
    size_t            len;
    uint32_t          flags;
    uint32_t          lang;
    ttui_highlight_fn hl_fn;
    void*             hl_user;
    bool              modified;

    size_t*           line_starts;  /* byte offset of each logical line */
    int32_t           line_count;   /* >= 1 */
    int32_t           line_cap;

    ttui_ed_vrow_t*   vrows;        /* wrapped visual rows (used when TTUI_ED_WRAP) */
    int32_t           vrow_count;
    int32_t           vrow_cap;
    int32_t           vrow_cols;
    bool              vrows_dirty;

    int32_t           scroll_y;     /* first visible logical or visual line */
    int32_t           scroll_x;     /* horizontal scroll in columns (non-wrap) */
    int32_t           cursor_line;  /* 0-based logical line */
    int32_t           cursor_col;   /* 0-based codepoint column */
    int32_t           pref_col;     /* preferred column for Up/Down */
} ttui_editor_data_t;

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

    /* Parent / anchor layout (rev 9 §7.24) */
    ttui_id_t     parent_id;
    int32_t       parent_page;
    uint32_t      anchors;
    int32_t       base_x;
    int32_t       base_y;
    int32_t       base_w;
    int32_t       base_h;
    int32_t       ref_pw;
    int32_t       ref_ph;

    /* Text storage for label, button, input, checkbox, menu_button */
    char          text[TTUI_TEXT_MAX + 1];
    char          placeholder[TTUI_TEXT_MAX + 1];

    /* Input editing & selection state (also selection for textbox) */
    size_t        cursor;
    int32_t       scroll_x;
    size_t        sel_anchor;
    size_t        sel_end;
    uint64_t      last_click_ms;

    /* Checkbox (0/1), Progress (0..100), Tabs (active tab), Scroll (offset px) */
    int32_t       value;
    int32_t       scroll_content_h;

    /* Textbox storage (malloc'd TTUI_TEXTBOX_MAX + 1 bytes) */
    char*         tb_buf;
    size_t        tb_len;
    int32_t       tb_scroll;      /* first visible wrapped line index */
    int32_t       tb_total_lines; /* cached wrapped line count */

    /* Canvas storage (malloc'd w * h uint32_t pixels, 0xFFRRGGBB) */
    uint32_t*     canvas_px;
    int32_t       canvas_w;
    int32_t       canvas_h;

    /* Rev 9 / 10 heap-allocated widget data */
    ttui_list_data_t*     list;
    ttui_tabs_data_t*     tabs;
    ttui_menu_btn_data_t* menu_btn;
    ttui_editor_data_t*   editor;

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
    uint32_t      flags;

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
    ttui_id_t     pressed_id;      /* button, checkbox or menu_button currently pressed */
    ttui_id_t     canvas_capture_id;
    ttui_id_t     sb_drag_id;      /* textbox, list or scroll whose scrollbar thumb is dragged */
    int32_t       sb_drag_offset;
    ttui_id_t     sel_drag_id;     /* input or textbox currently dragging text selection */

    /* Popup menu (heap-allocated on demand) */
    ttui_menu_state_t* popup_menu;

    /* Modal dialog links (max 1 modal child per parent window) */
    struct ttui_window* modal_parent;
    struct ttui_window* modal_child;

    /* Window callbacks */
    ttui_key_fn    on_key;
    void*          on_key_user;
    ttui_close_fn  on_close;
    void*          on_close_user;
    ttui_resize_fn on_resize;
    void*          on_resize_user;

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
uint32_t       ttui_blend_rgb(uint32_t bg_rgb, uint32_t fg_rgb, uint32_t alpha_255);
void           ttui_mark_rect_dirty(ttui_window_t* win, int32_t x, int32_t y, int32_t w, int32_t h);
void           ttui_mark_widget_dirty(ttui_window_t* win, const ttui_widget_t* w);
void           ttui_mark_full_dirty(ttui_window_t* win);

/* Widget lookup & layout helpers (ttui_widgets.c) */
ttui_widget_t*       ttui_find_widget(ttui_window_t* win, ttui_id_t id);
const ttui_widget_t* ttui_find_widget_const(const ttui_window_t* win, ttui_id_t id);
bool                 ttui_widget_is_focusable(const ttui_widget_t* w);
bool                 ttui_widget_effective_visible(const ttui_window_t* win, const ttui_widget_t* w);
bool                 ttui_widget_effective_enabled(const ttui_window_t* win, const ttui_widget_t* w);
int                  ttui_widget_depth(const ttui_window_t* win, const ttui_widget_t* w);
void                 ttui_parent_content_size(const ttui_window_t* win, ttui_id_t parent_id,
                                              int32_t* out_w, int32_t* out_h);
void                 ttui_widget_abs_rect(const ttui_window_t* win, const ttui_widget_t* w,
                                          int32_t* out_x, int32_t* out_y,
                                          int32_t* out_cx0, int32_t* out_cy0,
                                          int32_t* out_cx1, int32_t* out_cy1);
void                 ttui_apply_anchors(ttui_window_t* win);
void                 ttui_input_ensure_visible(ttui_widget_t* w);
void                 ttui_sel_ordered(const ttui_widget_t* w, size_t* out_s, size_t* out_e);
bool                 ttui_input_delete_selection(ttui_widget_t* w);
ttui_widget_t*       ttui_alloc_widget_internal(ttui_window_t* win, int kind, int32_t x, int32_t y,
                                                int32_t w, int32_t h, ttui_id_t* out_err);

/* List helpers (ttui_list.c) */
void           ttui_list_free(ttui_list_data_t* ld);
int32_t        ttui_list_visible_rows(const ttui_widget_t* w);
void           ttui_list_clamp_scroll(const ttui_widget_t* w);
void           ttui_list_ensure_visible(ttui_widget_t* w, int32_t row);
void           ttui_list_thumb_rect(const ttui_window_t* win, const ttui_widget_t* w,
                                    int32_t* out_track_y, int32_t* out_track_h,
                                    int32_t* out_thumb_y, int32_t* out_thumb_h);
void           ttui_list_scroll_to_thumb_y(ttui_window_t* win, ttui_widget_t* w, int32_t desired_thumb_y);
void           ttui_list_handle_mouse_down(ttui_window_t* win, ttui_widget_t* w,
                                           int32_t abs_x, int32_t abs_y, uint16_t buttons);
bool           ttui_list_handle_key(ttui_window_t* win, ttui_widget_t* w, const ttos_event_t* ev);
void           ttui_list_handle_wheel(ttui_window_t* win, ttui_widget_t* w, int32_t steps);
void           ttui_scroll_thumb_rect(const ttui_window_t* win, const ttui_widget_t* w,
                                      int32_t* out_track_y, int32_t* out_track_h,
                                      int32_t* out_thumb_y, int32_t* out_thumb_h);
void           ttui_scroll_to_thumb_y(ttui_window_t* win, ttui_widget_t* w, int32_t desired_thumb_y);

/* Menu helpers (ttui_menu_dialog.c) */
void           ttui_menu_close(ttui_window_t* win, bool notify_cancel);
bool           ttui_menu_handle_event(ttui_window_t* win, const ttos_event_t* ev);
void           ttui_menu_button_activate(ttui_window_t* win, ttui_widget_t* w);

/* Font & UTF-8 helpers (ttui_font.c) */
size_t         ttui_utf8_decode_next(const uint8_t* s, size_t len, uint32_t* out_cp, bool* truncated);
size_t         ttui_utf8_encode_cp(uint32_t cp, char out[4]);
size_t         ttui_utf8_snap_boundary(const char* s, size_t len, size_t pos);
int32_t        ttui_measure_utf8_px(const char* src);
int32_t        ttui_measure_utf8_prefix_px(const char* src, size_t byte_len);
size_t         ttui_utf8_prev_char(const char* s, size_t pos);
size_t         ttui_utf8_next_char(const char* s, size_t len, size_t pos);
size_t         ttui_utf8_truncate_boundary(const char* s, size_t len, size_t max_bytes);
void           ttui_draw_cp_buf(uint32_t* buf, int32_t stride, int32_t buf_w, int32_t buf_h,
                                int32_t clip_x0, int32_t clip_y0, int32_t clip_x1, int32_t clip_y1,
                                int32_t x, int32_t y, uint32_t cp, uint32_t argb);
void           ttui_draw_utf8_n_buf(uint32_t* buf, int32_t stride, int32_t buf_w, int32_t buf_h,
                                    int32_t clip_x0, int32_t clip_y0, int32_t clip_x1, int32_t clip_y1,
                                    int32_t x, int32_t y, const char* utf8, size_t len, uint32_t argb);
void           ttui_draw_utf8_buf(uint32_t* buf, int32_t stride, int32_t buf_w, int32_t buf_h,
                                  int32_t clip_x0, int32_t clip_y0, int32_t clip_x1, int32_t clip_y1,
                                  int32_t x, int32_t y, const char* utf8, uint32_t argb);

/* Rendering helpers (ttui_draw.c) */
void           ttui_render_window(ttui_window_t* win);
void           ttui_flush_all_dirty(void);
int32_t        ttui_textbox_layout_info(const ttui_widget_t* w, int32_t* out_vis_rows,
                                        int32_t* out_cols, int32_t* out_total_lines);
size_t         ttui_textbox_hit_offset(const ttui_window_t* win, const ttui_widget_t* w,
                                       int32_t abs_x, int32_t abs_y);
void           ttui_textbox_thumb_rect(const ttui_window_t* win, const ttui_widget_t* w,
                                       int32_t* out_track_y, int32_t* out_track_h,
                                       int32_t* out_thumb_y, int32_t* out_thumb_h);

/* Editor helpers (ttui_editor.c) */
void           ttui_editor_free(ttui_editor_data_t* ed);
void           ttui_editor_on_resize(ttui_widget_t* w);
void           ttui_editor_paint(ttui_window_t* win, const ttui_widget_t* w,
                                 int32_t ax, int32_t ay,
                                 int32_t cx0, int32_t cy0, int32_t cx1, int32_t cy1);
void           ttui_editor_thumb_rect(const ttui_window_t* win, const ttui_widget_t* w,
                                      int32_t* out_track_y, int32_t* out_track_h,
                                      int32_t* out_thumb_y, int32_t* out_thumb_h);
void           ttui_editor_scroll_to_thumb_y(ttui_window_t* win, ttui_widget_t* w, int32_t desired_thumb_y);
void           ttui_editor_handle_mouse_down(ttui_window_t* win, ttui_widget_t* w,
                                             int32_t abs_x, int32_t abs_y, uint16_t buttons);
void           ttui_editor_handle_mouse_drag(ttui_window_t* win, ttui_widget_t* w,
                                             int32_t abs_x, int32_t abs_y);
void           ttui_editor_handle_wheel(ttui_window_t* win, ttui_widget_t* w, int32_t steps);
bool           ttui_editor_handle_key(ttui_window_t* win, ttui_widget_t* w, const ttos_event_t* ev);
int64_t        ttui_editor_append_text_internal(ttui_window_t* win, ttui_widget_t* w, const char* text);
int64_t        ttui_editor_copy_internal(const ttui_widget_t* w);
int64_t        ttui_editor_cut_internal(ttui_window_t* win, ttui_widget_t* w);
int64_t        ttui_editor_paste_internal(ttui_window_t* win, ttui_widget_t* w);
void           ttui_editor_sync_from_offset(ttui_widget_t* w);
