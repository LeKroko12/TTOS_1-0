/*
 * TTOS 1.0 - TT-UI widgets & canvas drawing API
 */
#include "ttui_internal.h"

static inline uint32_t rgb_to_argb(uint32_t rgb) {
    return 0xFF000000u | (rgb & 0x00FFFFFFu);
}

ttui_widget_t* ttui_find_widget(ttui_window_t* win, ttui_id_t id) {
    if (!win || id <= 0) {
        return NULL;
    }
    for (size_t i = 0; i < win->widget_count; ++i) {
        if (win->widgets[i].id == id) {
            return &win->widgets[i];
        }
    }
    return NULL;
}

const ttui_widget_t* ttui_find_widget_const(const ttui_window_t* win, ttui_id_t id) {
    if (!win || id <= 0) {
        return NULL;
    }
    for (size_t i = 0; i < win->widget_count; ++i) {
        if (win->widgets[i].id == id) {
            return &win->widgets[i];
        }
    }
    return NULL;
}

bool ttui_widget_is_focusable(const ttui_widget_t* w) {
    if (!w || !w->visible || !w->enabled) {
        return false;
    }
    return (w->kind == TTUI_INPUT || w->kind == TTUI_BUTTON || w->kind == TTUI_CHECKBOX);
}

void ttui_input_ensure_visible(ttui_widget_t* w) {
    if (!w || w->kind != TTUI_INPUT) {
        return;
    }
    int32_t inner_w = w->w - 12;
    if (inner_w < TTUI_FONT_W) {
        inner_w = TTUI_FONT_W;
    }
    int32_t caret_px = ttui_measure_utf8_prefix_px(w->text, w->cursor);
    if (caret_px < w->scroll_x) {
        w->scroll_x = caret_px;
    } else if (caret_px > w->scroll_x + inner_w - 2) {
        w->scroll_x = caret_px - inner_w + 2;
    }
    if (w->scroll_x < 0) {
        w->scroll_x = 0;
    }
}

static ttui_widget_t* alloc_widget(ttui_window_t* win, int kind, int32_t x, int32_t y,
                                   int32_t w, int32_t h, ttui_id_t* out_err) {
    if (!win || !win->open) {
        *out_err = TTOS_ERR_BADF;
        return NULL;
    }
    if (win->widget_count >= TTUI_MAX_WIDGETS) {
        *out_err = TTOS_ERR_LIMIT;
        return NULL;
    }
    ttui_widget_t* widget = &win->widgets[win->widget_count++];
    memset(widget, 0, sizeof(*widget));
    widget->id      = win->next_widget_id++;
    widget->kind    = kind;
    widget->x       = x;
    widget->y       = y;
    widget->w       = w;
    widget->h       = h;
    widget->visible = true;
    widget->enabled = true;
    return widget;
}

static void copy_short_text(char dst[TTUI_TEXT_MAX + 1], const char* src) {
    if (!src) {
        dst[0] = '\0';
        return;
    }
    strlcpy(dst, src, TTUI_TEXT_MAX + 1);
}

static void textbox_set_content(ttui_widget_t* w, const char* text, bool scroll_end) {
    if (!w->tb_buf) {
        return;
    }
    size_t len = text ? strlen(text) : 0;
    if (len > TTUI_TEXTBOX_MAX) {
        const char* start = text + (len - TTUI_TEXTBOX_MAX);
        const char* nl = strchr(start, '\n');
        if (nl && (size_t)((text + len) - (nl + 1)) <= TTUI_TEXTBOX_MAX) {
            start = nl + 1;
        }
        len = (size_t)((text + len) - start);
        memcpy(w->tb_buf, start, len);
    } else if (len > 0) {
        memcpy(w->tb_buf, text, len);
    }
    w->tb_buf[len] = '\0';
    w->tb_len = len;

    int32_t vis_rows = 1;
    int32_t total = ttui_textbox_layout_info(w, &vis_rows, NULL, NULL);
    w->tb_total_lines = total;
    int32_t max_scroll = (total > vis_rows) ? (total - vis_rows) : 0;
    if (scroll_end) {
        w->tb_scroll = max_scroll;
    } else if (w->tb_scroll > max_scroll) {
        w->tb_scroll = max_scroll;
    }
}

/* ---- widget constructors ------------------------------------------------ */

ttui_id_t ttui_add_label(ttui_window_t* win, const char* text, int32_t x, int32_t y) {
    ttui_id_t err = TTOS_OK;
    int32_t w_px = ttui_measure_utf8_px(text);
    ttui_widget_t* w = alloc_widget(win, TTUI_LABEL, x, y, w_px, TTUI_FONT_H, &err);
    if (!w) {
        return err;
    }
    copy_short_text(w->text, text);
    ttui_mark_widget_dirty(win, w);
    return w->id;
}

ttui_id_t ttui_add_button(ttui_window_t* win, const char* text, int32_t x, int32_t y, int32_t width,
                          ttui_event_fn on_click, void* user) {
    if (width < 0) {
        return TTOS_ERR_INVAL;
    }
    ttui_id_t err = TTOS_OK;
    bool auto_w = (width == 0);
    int32_t w_px = auto_w ? (ttui_measure_utf8_px(text) + 24) : width;
    ttui_widget_t* w = alloc_widget(win, TTUI_BUTTON, x, y, w_px, TTUI_ROW_H, &err);
    if (!w) {
        return err;
    }
    w->auto_width = auto_w;
    w->on_event   = on_click;
    w->user       = user;
    copy_short_text(w->text, text);
    ttui_mark_widget_dirty(win, w);
    return w->id;
}

ttui_id_t ttui_add_input(ttui_window_t* win, const char* placeholder, int32_t x, int32_t y, int32_t width,
                         ttui_event_fn on_submit, void* user) {
    if (width <= 0) {
        return TTOS_ERR_INVAL;
    }
    ttui_id_t err = TTOS_OK;
    ttui_widget_t* w = alloc_widget(win, TTUI_INPUT, x, y, width, TTUI_ROW_H, &err);
    if (!w) {
        return err;
    }
    w->on_event = on_submit;
    w->user     = user;
    copy_short_text(w->placeholder, placeholder);
    ttui_mark_widget_dirty(win, w);
    return w->id;
}

ttui_id_t ttui_add_checkbox(ttui_window_t* win, const char* text, int32_t x, int32_t y,
                            ttui_event_fn on_change, void* user) {
    ttui_id_t err = TTOS_OK;
    int32_t w_px = 16 + 8 + ttui_measure_utf8_px(text);
    ttui_widget_t* w = alloc_widget(win, TTUI_CHECKBOX, x, y, w_px, TTUI_ROW_H, &err);
    if (!w) {
        return err;
    }
    w->on_event = on_change;
    w->user     = user;
    copy_short_text(w->text, text);
    ttui_mark_widget_dirty(win, w);
    return w->id;
}

ttui_id_t ttui_add_textbox(ttui_window_t* win, int32_t x, int32_t y, int32_t width, int32_t height) {
    if (width <= 0 || height <= 0) {
        return TTOS_ERR_INVAL;
    }
    if (!win || !win->open) {
        return TTOS_ERR_BADF;
    }
    if (win->widget_count >= TTUI_MAX_WIDGETS) {
        return TTOS_ERR_LIMIT;
    }
    char* buf = (char*)malloc(TTUI_TEXTBOX_MAX + 1);
    if (!buf) {
        return TTOS_ERR_NOMEM;
    }
    buf[0] = '\0';

    ttui_id_t err = TTOS_OK;
    ttui_widget_t* w = alloc_widget(win, TTUI_TEXTBOX, x, y, width, height, &err);
    if (!w) {
        free(buf);
        return err;
    }
    w->tb_buf = buf;
    w->tb_len = 0;
    ttui_mark_widget_dirty(win, w);
    return w->id;
}

ttui_id_t ttui_add_progress(ttui_window_t* win, int32_t x, int32_t y, int32_t width) {
    if (width <= 0) {
        return TTOS_ERR_INVAL;
    }
    ttui_id_t err = TTOS_OK;
    ttui_widget_t* w = alloc_widget(win, TTUI_PROGRESS, x, y, width, 12, &err);
    if (!w) {
        return err;
    }
    ttui_mark_widget_dirty(win, w);
    return w->id;
}

ttui_id_t ttui_add_canvas(ttui_window_t* win, int32_t x, int32_t y, int32_t width, int32_t height,
                          ttui_mouse_fn on_mouse, void* user) {
    if (width <= 0 || height <= 0) {
        return TTOS_ERR_INVAL;
    }
    if (!win || !win->open) {
        return TTOS_ERR_BADF;
    }
    if (win->widget_count >= TTUI_MAX_WIDGETS) {
        return TTOS_ERR_LIMIT;
    }
    size_t px_count = (size_t)width * (size_t)height;
    if (px_count / (size_t)width != (size_t)height || px_count > (SIZE_MAX / sizeof(uint32_t))) {
        return TTOS_ERR_NOMEM;
    }
    uint32_t* pixels = (uint32_t*)malloc(px_count * sizeof(uint32_t));
    if (!pixels) {
        return TTOS_ERR_NOMEM;
    }

    uint32_t init_col = rgb_to_argb(ttui_color(win, TTUI_COLOR_PANEL));
    for (size_t i = 0; i < px_count; ++i) {
        pixels[i] = init_col;
    }

    ttui_id_t err = TTOS_OK;
    ttui_widget_t* w = alloc_widget(win, TTUI_CANVAS, x, y, width, height, &err);
    if (!w) {
        free(pixels);
        return err;
    }
    w->canvas_px = pixels;
    w->on_mouse  = on_mouse;
    w->user      = user;
    ttui_mark_widget_dirty(win, w);
    return w->id;
}

/* ---- widget property accessors ------------------------------------------ */

int ttui_kind(const ttui_window_t* win, ttui_id_t id) {
    if (!win || !win->open) {
        return TTOS_ERR_BADF;
    }
    const ttui_widget_t* w = ttui_find_widget_const(win, id);
    if (!w) {
        return TTOS_ERR_BADF;
    }
    return w->kind;
}

int64_t ttui_set_text(ttui_window_t* win, ttui_id_t id, const char* text) {
    if (!win || !win->open) {
        return TTOS_ERR_BADF;
    }
    ttui_widget_t* w = ttui_find_widget(win, id);
    if (!w) {
        return TTOS_ERR_BADF;
    }
    if (!text) {
        text = "";
    }

    switch (w->kind) {
        case TTUI_LABEL:
            ttui_mark_widget_dirty(win, w);
            copy_short_text(w->text, text);
            w->w = ttui_measure_utf8_px(w->text);
            ttui_mark_widget_dirty(win, w);
            return TTOS_OK;

        case TTUI_BUTTON:
            ttui_mark_widget_dirty(win, w);
            copy_short_text(w->text, text);
            if (w->auto_width) {
                w->w = ttui_measure_utf8_px(w->text) + 24;
            }
            ttui_mark_widget_dirty(win, w);
            return TTOS_OK;

        case TTUI_INPUT:
            copy_short_text(w->text, text);
            w->cursor = strlen(w->text);
            w->scroll_x = 0;
            ttui_input_ensure_visible(w);
            ttui_mark_widget_dirty(win, w);
            return TTOS_OK;

        case TTUI_CHECKBOX:
            ttui_mark_widget_dirty(win, w);
            copy_short_text(w->text, text);
            w->w = 16 + 8 + ttui_measure_utf8_px(w->text);
            ttui_mark_widget_dirty(win, w);
            return TTOS_OK;

        case TTUI_TEXTBOX:
            textbox_set_content(w, text, false);
            ttui_mark_widget_dirty(win, w);
            return TTOS_OK;

        default:
            return TTOS_ERR_INVAL;
    }
}

int64_t ttui_get_text(const ttui_window_t* win, ttui_id_t id, char* buf, size_t cap) {
    if (!win || !win->open) {
        return TTOS_ERR_BADF;
    }
    const ttui_widget_t* w = ttui_find_widget_const(win, id);
    if (!w) {
        return TTOS_ERR_BADF;
    }
    if (!buf && cap > 0) {
        return TTOS_ERR_INVAL;
    }

    const char* src = NULL;
    size_t len = 0;
    switch (w->kind) {
        case TTUI_LABEL:
        case TTUI_BUTTON:
        case TTUI_INPUT:
        case TTUI_CHECKBOX:
            src = w->text;
            len = strlen(w->text);
            break;
        case TTUI_TEXTBOX:
            src = w->tb_buf ? w->tb_buf : "";
            len = w->tb_len;
            break;
        default:
            return TTOS_ERR_INVAL;
    }

    if (buf && cap > 0) {
        size_t copy_n = (len < cap - 1) ? len : (cap - 1);
        if (copy_n > 0) {
            memcpy(buf, src, copy_n);
        }
        buf[copy_n] = '\0';
    }
    return (int64_t)len;
}

int64_t ttui_append_text(ttui_window_t* win, ttui_id_t id, const char* text) {
    if (!win || !win->open) {
        return TTOS_ERR_BADF;
    }
    ttui_widget_t* w = ttui_find_widget(win, id);
    if (!w) {
        return TTOS_ERR_BADF;
    }
    if (w->kind != TTUI_TEXTBOX || !w->tb_buf) {
        return TTOS_ERR_INVAL;
    }
    if (!text || text[0] == '\0') {
        return TTOS_OK;
    }

    size_t add_len = strlen(text);
    if (add_len >= TTUI_TEXTBOX_MAX) {
        textbox_set_content(w, text, true);
        ttui_mark_widget_dirty(win, w);
        return TTOS_OK;
    }

    if (w->tb_len + add_len > TTUI_TEXTBOX_MAX) {
        size_t need_drop = (w->tb_len + add_len) - TTUI_TEXTBOX_MAX;
        size_t drop = need_drop;
        /* Prefer dropping complete oldest lines up to and including '\n' */
        for (size_t i = need_drop; i < w->tb_len; ++i) {
            if (w->tb_buf[i] == '\n') {
                drop = i + 1;
                break;
            }
        }
        if (drop > w->tb_len) {
            drop = w->tb_len;
        }
        size_t keep = w->tb_len - drop;
        if (keep > 0) {
            memmove(w->tb_buf, w->tb_buf + drop, keep);
        }
        w->tb_len = keep;
    }

    memcpy(w->tb_buf + w->tb_len, text, add_len);
    w->tb_len += add_len;
    w->tb_buf[w->tb_len] = '\0';

    int32_t vis_rows = 1;
    int32_t total = ttui_textbox_layout_info(w, &vis_rows, NULL, NULL);
    w->tb_total_lines = total;
    w->tb_scroll = (total > vis_rows) ? (total - vis_rows) : 0;

    ttui_mark_widget_dirty(win, w);
    return TTOS_OK;
}

int64_t ttui_set_value(ttui_window_t* win, ttui_id_t id, int32_t value) {
    if (!win || !win->open) {
        return TTOS_ERR_BADF;
    }
    ttui_widget_t* w = ttui_find_widget(win, id);
    if (!w) {
        return TTOS_ERR_BADF;
    }

    if (w->kind == TTUI_PROGRESS) {
        int32_t clamped = value;
        if (clamped < 0) clamped = 0;
        if (clamped > 100) clamped = 100;
        if (w->value != clamped) {
            w->value = clamped;
            ttui_mark_widget_dirty(win, w);
        }
        return TTOS_OK;
    }
    if (w->kind == TTUI_CHECKBOX) {
        int32_t v = (value != 0) ? 1 : 0;
        if (w->value != v) {
            w->value = v;
            ttui_mark_widget_dirty(win, w);
        }
        return TTOS_OK;
    }
    return TTOS_ERR_INVAL;
}

int64_t ttui_get_value(const ttui_window_t* win, ttui_id_t id) {
    if (!win || !win->open) {
        return TTOS_ERR_BADF;
    }
    const ttui_widget_t* w = ttui_find_widget_const(win, id);
    if (!w) {
        return TTOS_ERR_BADF;
    }
    if (w->kind == TTUI_PROGRESS || w->kind == TTUI_CHECKBOX) {
        return w->value;
    }
    return TTOS_ERR_INVAL;
}

int64_t ttui_set_visible(ttui_window_t* win, ttui_id_t id, bool visible) {
    if (!win || !win->open) {
        return TTOS_ERR_BADF;
    }
    ttui_widget_t* w = ttui_find_widget(win, id);
    if (!w) {
        return TTOS_ERR_BADF;
    }
    if (w->visible != visible) {
        w->visible = visible;
        if (!visible) {
            if (win->focused_id == id) win->focused_id = 0;
            if (win->pressed_id == id) win->pressed_id = 0;
            if (win->canvas_capture_id == id) win->canvas_capture_id = 0;
            if (win->sb_drag_id == id) win->sb_drag_id = 0;
        }
        ttui_mark_widget_dirty(win, w);
    }
    return TTOS_OK;
}

int64_t ttui_set_enabled(ttui_window_t* win, ttui_id_t id, bool enabled) {
    if (!win || !win->open) {
        return TTOS_ERR_BADF;
    }
    ttui_widget_t* w = ttui_find_widget(win, id);
    if (!w) {
        return TTOS_ERR_BADF;
    }
    if (w->enabled != enabled) {
        w->enabled = enabled;
        if (!enabled) {
            if (win->focused_id == id) win->focused_id = 0;
            if (win->pressed_id == id) win->pressed_id = 0;
            if (win->canvas_capture_id == id) win->canvas_capture_id = 0;
            if (win->sb_drag_id == id) win->sb_drag_id = 0;
        }
        ttui_mark_widget_dirty(win, w);
    }
    return TTOS_OK;
}

int64_t ttui_focus(ttui_window_t* win, ttui_id_t id) {
    if (!win || !win->open) {
        return TTOS_ERR_BADF;
    }
    ttui_widget_t* w = ttui_find_widget(win, id);
    if (!w) {
        return TTOS_ERR_BADF;
    }
    if (!ttui_widget_is_focusable(w)) {
        return TTOS_ERR_INVAL;
    }
    if (win->focused_id != id) {
        ttui_widget_t* prev = ttui_find_widget(win, win->focused_id);
        if (prev) {
            ttui_mark_widget_dirty(win, prev);
        }
        win->focused_id = id;
        ttui_mark_widget_dirty(win, w);
    }
    return TTOS_OK;
}

/* ---- canvas drawing ----------------------------------------------------- */

static ttui_widget_t* find_canvas(ttui_window_t* win, ttui_id_t id, int64_t* err) {
    if (!win || !win->open) {
        *err = TTOS_ERR_BADF;
        return NULL;
    }
    ttui_widget_t* w = ttui_find_widget(win, id);
    if (!w) {
        *err = TTOS_ERR_BADF;
        return NULL;
    }
    if (w->kind != TTUI_CANVAS || !w->canvas_px) {
        *err = TTOS_ERR_INVAL;
        return NULL;
    }
    return w;
}

int64_t ttui_canvas_clear(ttui_window_t* win, ttui_id_t id, uint32_t rgb) {
    int64_t err = TTOS_OK;
    ttui_widget_t* w = find_canvas(win, id, &err);
    if (!w) {
        return err;
    }
    uint32_t col = rgb_to_argb(rgb);
    size_t total = (size_t)w->w * (size_t)w->h;
    for (size_t i = 0; i < total; ++i) {
        w->canvas_px[i] = col;
    }
    ttui_mark_widget_dirty(win, w);
    return TTOS_OK;
}

int64_t ttui_canvas_pixel(ttui_window_t* win, ttui_id_t id, int32_t x, int32_t y, uint32_t rgb) {
    int64_t err = TTOS_OK;
    ttui_widget_t* w = find_canvas(win, id, &err);
    if (!w) {
        return err;
    }
    if (x >= 0 && y >= 0 && x < w->w && y < w->h) {
        w->canvas_px[y * w->w + x] = rgb_to_argb(rgb);
        ttui_mark_rect_dirty(win, w->x + x, w->y + y, 1, 1);
    }
    return TTOS_OK;
}

int64_t ttui_canvas_rect(ttui_window_t* win, ttui_id_t id, int32_t x, int32_t y, int32_t rw, int32_t rh,
                         uint32_t rgb) {
    int64_t err = TTOS_OK;
    ttui_widget_t* w = find_canvas(win, id, &err);
    if (!w) {
        return err;
    }
    if (rw <= 0 || rh <= 0) {
        return TTOS_OK;
    }
    int32_t x0 = (x < 0) ? 0 : x;
    int32_t y0 = (y < 0) ? 0 : y;
    int32_t x1 = (x + rw > w->w) ? w->w : (x + rw);
    int32_t y1 = (y + rh > w->h) ? w->h : (y + rh);
    if (x0 >= x1 || y0 >= y1) {
        return TTOS_OK;
    }
    uint32_t col = rgb_to_argb(rgb);
    for (int32_t py = y0; py < y1; ++py) {
        uint32_t* row = w->canvas_px + py * w->w;
        for (int32_t px = x0; px < x1; ++px) {
            row[px] = col;
        }
    }
    ttui_mark_rect_dirty(win, w->x + x0, w->y + y0, x1 - x0, y1 - y0);
    return TTOS_OK;
}

int64_t ttui_canvas_line(ttui_window_t* win, ttui_id_t id, int32_t x0, int32_t y0, int32_t x1, int32_t y1,
                         uint32_t rgb) {
    int64_t err = TTOS_OK;
    ttui_widget_t* w = find_canvas(win, id, &err);
    if (!w) {
        return err;
    }
    uint32_t col = rgb_to_argb(rgb);

    int32_t dx = (x1 >= x0) ? (x1 - x0) : (x0 - x1);
    int32_t sx = (x0 < x1) ? 1 : -1;
    int32_t dy = (y1 >= y0) ? -(y1 - y0) : -(y0 - y1);
    int32_t sy = (y0 < y1) ? 1 : -1;
    int32_t e  = dx + dy;

    int32_t min_x = w->w, min_y = w->h, max_x = -1, max_y = -1;
    for (;;) {
        if (x0 >= 0 && y0 >= 0 && x0 < w->w && y0 < w->h) {
            w->canvas_px[y0 * w->w + x0] = col;
            if (x0 < min_x) min_x = x0;
            if (y0 < min_y) min_y = y0;
            if (x0 > max_x) max_x = x0;
            if (y0 > max_y) max_y = y0;
        }
        if (x0 == x1 && y0 == y1) {
            break;
        }
        int32_t e2 = 2 * e;
        if (e2 >= dy) {
            e += dy;
            x0 += sx;
        }
        if (e2 <= dx) {
            e += dx;
            y0 += sy;
        }
    }

    if (max_x >= min_x && max_y >= min_y) {
        ttui_mark_rect_dirty(win, w->x + min_x, w->y + min_y, max_x - min_x + 1, max_y - min_y + 1);
    }
    return TTOS_OK;
}

int64_t ttui_canvas_text(ttui_window_t* win, ttui_id_t id, int32_t x, int32_t y, const char* text,
                         uint32_t rgb) {
    int64_t err = TTOS_OK;
    ttui_widget_t* w = find_canvas(win, id, &err);
    if (!w) {
        return err;
    }
    if (!text) {
        return TTOS_ERR_INVAL;
    }
    if (text[0] == '\0') {
        return TTOS_OK;
    }
    ttui_draw_utf8_buf(w->canvas_px, w->w, w->w, w->h,
                       0, 0, w->w, w->h, x, y, text, rgb_to_argb(rgb));
    int32_t tw = ttui_measure_utf8_px(text);
    int32_t x0 = (x < 0) ? 0 : x;
    int32_t y0 = (y < 0) ? 0 : y;
    int32_t x1 = (x + tw > w->w) ? w->w : (x + tw);
    int32_t y1 = (y + TTUI_FONT_H > w->h) ? w->h : (y + TTUI_FONT_H);
    if (x0 < x1 && y0 < y1) {
        ttui_mark_rect_dirty(win, w->x + x0, w->y + y0, x1 - x0, y1 - y0);
    }
    return TTOS_OK;
}
