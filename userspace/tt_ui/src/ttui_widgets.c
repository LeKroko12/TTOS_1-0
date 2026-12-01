/*
 * TTOS 1.0 - TT-UI widgets, layout/anchors, selection & canvas drawing API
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
    return (w->kind == TTUI_INPUT || w->kind == TTUI_BUTTON ||
            w->kind == TTUI_CHECKBOX || w->kind == TTUI_LIST ||
            w->kind == TTUI_MENU_BUTTON || w->kind == TTUI_TEXTBOX ||
            w->kind == TTUI_EDITOR);
}

bool ttui_widget_effective_visible(const ttui_window_t* win, const ttui_widget_t* w) {
    if (!win || !w || !w->visible) {
        return false;
    }
    const ttui_widget_t* cur = w;
    for (int d = 0; d < TTUI_MAX_DEPTH + 1; ++d) {
        if (cur->parent_id == 0) {
            return true;
        }
        const ttui_widget_t* p = ttui_find_widget_const(win, cur->parent_id);
        if (!p || !p->visible) {
            return false;
        }
        if (p->kind == TTUI_TABS && p->value != cur->parent_page) {
            return false;
        }
        cur = p;
    }
    return false;
}

bool ttui_widget_effective_enabled(const ttui_window_t* win, const ttui_widget_t* w) {
    if (!win || !w || !w->enabled) {
        return false;
    }
    const ttui_widget_t* cur = w;
    for (int d = 0; d < TTUI_MAX_DEPTH + 1; ++d) {
        if (cur->parent_id == 0) {
            return true;
        }
        const ttui_widget_t* p = ttui_find_widget_const(win, cur->parent_id);
        if (!p || !p->enabled) {
            return false;
        }
        cur = p;
    }
    return false;
}

int ttui_widget_depth(const ttui_window_t* win, const ttui_widget_t* w) {
    int depth = 0;
    const ttui_widget_t* cur = w;
    while (cur && cur->parent_id != 0 && depth <= TTUI_MAX_DEPTH) {
        cur = ttui_find_widget_const(win, cur->parent_id);
        depth++;
    }
    return depth;
}

void ttui_parent_content_size(const ttui_window_t* win, ttui_id_t parent_id,
                              int32_t* out_w, int32_t* out_h) {
    int32_t pw = win ? win->width : 0;
    int32_t ph = win ? win->height : 0;
    if (win && parent_id != 0) {
        const ttui_widget_t* p = ttui_find_widget_const(win, parent_id);
        if (p) {
            if (p->kind == TTUI_TABS) {
                pw = p->w - 2;
                ph = p->h - TTUI_TABS_BAR_H - 1;
            } else if (p->kind == TTUI_SCROLL) {
                pw = p->w - 2 - TTUI_SCROLLBAR_W;
                ph = p->h - 2;
            } else {
                pw = p->w;
                ph = p->h;
            }
        }
    }
    if (pw < 0) pw = 0;
    if (ph < 0) ph = 0;
    if (out_w) *out_w = pw;
    if (out_h) *out_h = ph;
}

void ttui_widget_abs_rect(const ttui_window_t* win, const ttui_widget_t* w,
                          int32_t* out_x, int32_t* out_y,
                          int32_t* out_cx0, int32_t* out_cy0,
                          int32_t* out_cx1, int32_t* out_cy1) {
    int32_t cx0 = 0;
    int32_t cy0 = 0;
    int32_t cx1 = win ? win->width : 0;
    int32_t cy1 = win ? win->height : 0;

    if (!win || !w) {
        if (out_x) *out_x = 0;
        if (out_y) *out_y = 0;
        if (out_cx0) *out_cx0 = cx0;
        if (out_cy0) *out_cy0 = cy0;
        if (out_cx1) *out_cx1 = cx1;
        if (out_cy1) *out_cy1 = cy1;
        return;
    }

    /* Collect ancestor chain top-down */
    const ttui_widget_t* chain[TTUI_MAX_DEPTH + 2];
    int n = 0;
    const ttui_widget_t* cur = w;
    while (cur && n < TTUI_MAX_DEPTH + 2) {
        chain[n++] = cur;
        if (cur->parent_id == 0) {
            break;
        }
        cur = ttui_find_widget_const(win, cur->parent_id);
    }

    int32_t ox = 0;
    int32_t oy = 0;
    for (int i = n - 1; i >= 0; --i) {
        const ttui_widget_t* node = chain[i];
        int32_t nx = ox + node->x;
        int32_t ny = oy + node->y;
        if (i == 0) {
            ox = nx;
            oy = ny;
        } else {
            int32_t pcx0 = nx;
            int32_t pcy0 = ny;
            int32_t pcx1 = nx + node->w;
            int32_t pcy1 = ny + node->h;
            if (node->kind == TTUI_TABS) {
                ox = nx + 1;
                oy = ny + TTUI_TABS_BAR_H;
                pcx0 = nx + 1;
                pcy0 = ny + TTUI_TABS_BAR_H;
                pcx1 = nx + node->w - 1;
                pcy1 = ny + node->h - 1;
            } else if (node->kind == TTUI_SCROLL) {
                ox = nx + 1;
                oy = ny + 1 - node->value;
                pcx0 = nx + 1;
                pcy0 = ny + 1;
                pcx1 = nx + node->w - 1 - TTUI_SCROLLBAR_W;
                pcy1 = ny + node->h - 1;
            } else {
                ox = nx;
                oy = ny;
            }
            if (pcx0 > cx0) cx0 = pcx0;
            if (pcy0 > cy0) cy0 = pcy0;
            if (pcx1 < cx1) cx1 = pcx1;
            if (pcy1 < cy1) cy1 = pcy1;
        }
    }

    if (out_x) *out_x = ox;
    if (out_y) *out_y = oy;
    if (out_cx0) *out_cx0 = cx0;
    if (out_cy0) *out_cy0 = cy0;
    if (out_cx1) *out_cx1 = cx1;
    if (out_cy1) *out_cy1 = cy1;
}

static void resize_canvas_buffer(ttui_window_t* win, ttui_widget_t* w, int32_t nw, int32_t nh) {
    if (!w || w->kind != TTUI_CANVAS || nw <= 0 || nh <= 0) {
        return;
    }
    if (w->canvas_px && w->canvas_w == nw && w->canvas_h == nh) {
        return;
    }
    size_t px_count = (size_t)nw * (size_t)nh;
    if (px_count / (size_t)nw != (size_t)nh || px_count > (SIZE_MAX / sizeof(uint32_t))) {
        return;
    }
    uint32_t* np = (uint32_t*)malloc(px_count * sizeof(uint32_t));
    if (!np) {
        return;
    }
    uint32_t bg = rgb_to_argb(ttui_color(win, TTUI_COLOR_PANEL));
    for (size_t i = 0; i < px_count; ++i) {
        np[i] = bg;
    }
    if (w->canvas_px && w->canvas_w > 0 && w->canvas_h > 0) {
        int32_t cw = (w->canvas_w < nw) ? w->canvas_w : nw;
        int32_t ch = (w->canvas_h < nh) ? w->canvas_h : nh;
        for (int32_t py = 0; py < ch; ++py) {
            memcpy(np + py * nw, w->canvas_px + py * w->canvas_w, (size_t)cw * sizeof(uint32_t));
        }
        free(w->canvas_px);
    }
    w->canvas_px = np;
    w->canvas_w = nw;
    w->canvas_h = nh;
}

void ttui_apply_anchors(ttui_window_t* win) {
    if (!win || !win->open) {
        return;
    }
    for (int depth = 0; depth <= TTUI_MAX_DEPTH; ++depth) {
        for (size_t i = 0; i < win->widget_count; ++i) {
            ttui_widget_t* w = &win->widgets[i];
            if (ttui_widget_depth(win, w) != depth) {
                continue;
            }
            int32_t pw = 0, ph = 0;
            ttui_parent_content_size(win, w->parent_id, &pw, &ph);
            int32_t dw = pw - w->ref_pw;
            int32_t dh = ph - w->ref_ph;
            uint32_t a = w->anchors;

            int32_t nx = w->base_x;
            int32_t nw = w->base_w;
            if ((a & TTUI_ANCHOR_LEFT) && (a & TTUI_ANCHOR_RIGHT)) {
                nw = w->base_w + dw;
                if (nw < 8) nw = 8;
            } else if (a & TTUI_ANCHOR_RIGHT) {
                nx = w->base_x + dw;
            }

            int32_t ny = w->base_y;
            int32_t nh = w->base_h;
            if ((a & TTUI_ANCHOR_TOP) && (a & TTUI_ANCHOR_BOTTOM)) {
                nh = w->base_h + dh;
                if (nh < 8) nh = 8;
            } else if (a & TTUI_ANCHOR_BOTTOM) {
                ny = w->base_y + dh;
            }

            w->x = nx;
            w->y = ny;
            w->w = nw;
            w->h = nh;

            if (w->kind == TTUI_CANVAS) {
                resize_canvas_buffer(win, w, nw, nh);
            } else if (w->kind == TTUI_LIST) {
                ttui_list_clamp_scroll(w);
            } else if (w->kind == TTUI_SCROLL) {
                int32_t vis_h = w->h - 2;
                int32_t max_off = (w->scroll_content_h > vis_h) ? (w->scroll_content_h - vis_h) : 0;
                if (w->value > max_off) w->value = max_off;
                if (w->value < 0) w->value = 0;
            } else if (w->kind == TTUI_INPUT) {
                ttui_input_ensure_visible(w);
            } else if (w->kind == TTUI_EDITOR) {
                ttui_editor_on_resize(w);
            }
        }
    }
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

void ttui_sel_ordered(const ttui_widget_t* w, size_t* out_s, size_t* out_e) {
    size_t a = w ? w->sel_anchor : 0;
    size_t b = w ? w->sel_end : 0;
    if (a <= b) {
        if (out_s) *out_s = a;
        if (out_e) *out_e = b;
    } else {
        if (out_s) *out_s = b;
        if (out_e) *out_e = a;
    }
}

bool ttui_input_delete_selection(ttui_widget_t* w) {
    if (!w || w->kind != TTUI_INPUT) {
        return false;
    }
    size_t s = 0, e = 0;
    ttui_sel_ordered(w, &s, &e);
    size_t len = strlen(w->text);
    if (s >= len || s == e) {
        return false;
    }
    if (e > len) e = len;
    memmove(w->text + s, w->text + e, len - e + 1);
    w->cursor = s;
    w->sel_anchor = s;
    w->sel_end = s;
    ttui_input_ensure_visible(w);
    return true;
}

ttui_widget_t* ttui_alloc_widget_internal(ttui_window_t* win, int kind, int32_t x, int32_t y,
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
    widget->id          = win->next_widget_id++;
    widget->kind        = kind;
    widget->x           = x;
    widget->y           = y;
    widget->w           = w;
    widget->h           = h;
    widget->visible     = true;
    widget->enabled     = true;
    widget->parent_id   = 0;
    widget->parent_page = 0;
    widget->anchors     = TTUI_ANCHOR_LEFT | TTUI_ANCHOR_TOP;
    widget->base_x      = x;
    widget->base_y      = y;
    widget->base_w      = w;
    widget->base_h      = h;
    widget->ref_pw      = win->width;
    widget->ref_ph      = win->height;
    return widget;
}

static void copy_short_text(char dst[TTUI_TEXT_MAX + 1], const char* src) {
    if (!src) {
        dst[0] = '\0';
        return;
    }
    size_t slen = strlen(src);
    size_t n = ttui_utf8_truncate_boundary(src, slen, TTUI_TEXT_MAX);
    if (n > 0) {
        memcpy(dst, src, n);
    }
    dst[n] = '\0';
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
    w->sel_anchor = 0;
    w->sel_end = 0;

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

/* ---- layout API (rev 9 §7.24) ------------------------------------------- */

int64_t ttui_set_rect(ttui_window_t* win, ttui_id_t id, int32_t x, int32_t y, int32_t w, int32_t h) {
    if (!win || !win->open) {
        return TTOS_ERR_BADF;
    }
    ttui_widget_t* wg = ttui_find_widget(win, id);
    if (!wg) {
        return TTOS_ERR_BADF;
    }
    if (w < 0 || h < 0) {
        return TTOS_ERR_INVAL;
    }
    ttui_mark_widget_dirty(win, wg);
    wg->x = x;
    wg->y = y;
    wg->w = w;
    wg->h = h;
    wg->base_x = x;
    wg->base_y = y;
    wg->base_w = w;
    wg->base_h = h;
    ttui_parent_content_size(win, wg->parent_id, &wg->ref_pw, &wg->ref_ph);
    if (wg->kind == TTUI_CANVAS && w > 0 && h > 0) {
        resize_canvas_buffer(win, wg, w, h);
    } else if (wg->kind == TTUI_LIST) {
        ttui_list_clamp_scroll(wg);
    } else if (wg->kind == TTUI_INPUT) {
        ttui_input_ensure_visible(wg);
    } else if (wg->kind == TTUI_EDITOR) {
        ttui_editor_on_resize(wg);
    }
    ttui_mark_full_dirty(win);
    return TTOS_OK;
}

int64_t ttui_set_anchor(ttui_window_t* win, ttui_id_t id, uint32_t anchors) {
    if (!win || !win->open) {
        return TTOS_ERR_BADF;
    }
    ttui_widget_t* wg = ttui_find_widget(win, id);
    if (!wg) {
        return TTOS_ERR_BADF;
    }
    uint32_t mask = TTUI_ANCHOR_LEFT | TTUI_ANCHOR_TOP | TTUI_ANCHOR_RIGHT | TTUI_ANCHOR_BOTTOM;
    if ((anchors & ~mask) != 0u) {
        return TTOS_ERR_INVAL;
    }
    wg->anchors = (anchors == 0u) ? (TTUI_ANCHOR_LEFT | TTUI_ANCHOR_TOP) : anchors;
    wg->base_x = wg->x;
    wg->base_y = wg->y;
    wg->base_w = wg->w;
    wg->base_h = wg->h;
    ttui_parent_content_size(win, wg->parent_id, &wg->ref_pw, &wg->ref_ph);
    return TTOS_OK;
}

int64_t ttui_set_parent(ttui_window_t* win, ttui_id_t id, ttui_id_t parent, int32_t page) {
    if (!win || !win->open) {
        return TTOS_ERR_BADF;
    }
    ttui_widget_t* wg = ttui_find_widget(win, id);
    if (!wg) {
        return TTOS_ERR_BADF;
    }
    if (parent == 0) {
        if (page != 0) {
            return TTOS_ERR_INVAL;
        }
        wg->parent_id = 0;
        wg->parent_page = 0;
        wg->base_x = wg->x;
        wg->base_y = wg->y;
        wg->base_w = wg->w;
        wg->base_h = wg->h;
        ttui_parent_content_size(win, 0, &wg->ref_pw, &wg->ref_ph);
        ttui_mark_full_dirty(win);
        return TTOS_OK;
    }
    if (parent == id) {
        return TTOS_ERR_INVAL;
    }
    ttui_widget_t* p = ttui_find_widget(win, parent);
    if (!p) {
        return TTOS_ERR_BADF;
    }
    if (p->kind == TTUI_TABS) {
        if (!p->tabs || page < 0 || page >= p->tabs->count) {
            return TTOS_ERR_INVAL;
        }
    } else if (p->kind == TTUI_SCROLL) {
        if (page != 0) {
            return TTOS_ERR_INVAL;
        }
    } else {
        return TTOS_ERR_INVAL;
    }

    /* Check cycle and nesting depth <= TTUI_MAX_DEPTH */
    const ttui_widget_t* anc = p;
    int depth = 1;
    while (anc && anc->parent_id != 0) {
        if (anc->parent_id == id) {
            return TTOS_ERR_INVAL;
        }
        anc = ttui_find_widget_const(win, anc->parent_id);
        depth++;
        if (depth > TTUI_MAX_DEPTH) {
            return TTOS_ERR_LIMIT;
        }
    }
    if (depth > TTUI_MAX_DEPTH) {
        return TTOS_ERR_LIMIT;
    }

    wg->parent_id = parent;
    wg->parent_page = page;
    wg->base_x = wg->x;
    wg->base_y = wg->y;
    wg->base_w = wg->w;
    wg->base_h = wg->h;
    ttui_parent_content_size(win, parent, &wg->ref_pw, &wg->ref_ph);
    ttui_mark_full_dirty(win);
    return TTOS_OK;
}

/* ---- widget constructors ------------------------------------------------ */

ttui_id_t ttui_add_label(ttui_window_t* win, const char* text, int32_t x, int32_t y) {
    ttui_id_t err = TTOS_OK;
    int32_t w_px = ttui_measure_utf8_px(text);
    ttui_widget_t* w = ttui_alloc_widget_internal(win, TTUI_LABEL, x, y, w_px, TTUI_FONT_H, &err);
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
    ttui_widget_t* w = ttui_alloc_widget_internal(win, TTUI_BUTTON, x, y, w_px, TTUI_ROW_H, &err);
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
    ttui_widget_t* w = ttui_alloc_widget_internal(win, TTUI_INPUT, x, y, width, TTUI_ROW_H, &err);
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
    ttui_widget_t* w = ttui_alloc_widget_internal(win, TTUI_CHECKBOX, x, y, w_px, TTUI_ROW_H, &err);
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
    ttui_widget_t* w = ttui_alloc_widget_internal(win, TTUI_TEXTBOX, x, y, width, height, &err);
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
    ttui_widget_t* w = ttui_alloc_widget_internal(win, TTUI_PROGRESS, x, y, width, 12, &err);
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
    ttui_widget_t* w = ttui_alloc_widget_internal(win, TTUI_CANVAS, x, y, width, height, &err);
    if (!w) {
        free(pixels);
        return err;
    }
    w->canvas_px = pixels;
    w->canvas_w  = width;
    w->canvas_h  = height;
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
            w->base_w = w->w;
            ttui_mark_widget_dirty(win, w);
            return TTOS_OK;

        case TTUI_BUTTON:
        case TTUI_MENU_BUTTON:
            ttui_mark_widget_dirty(win, w);
            copy_short_text(w->text, text);
            if (w->auto_width) {
                w->w = ttui_measure_utf8_px(w->text) + (w->kind == TTUI_MENU_BUTTON ? 36 : 24);
                w->base_w = w->w;
            }
            ttui_mark_widget_dirty(win, w);
            return TTOS_OK;

        case TTUI_INPUT:
            copy_short_text(w->text, text);
            w->cursor = strlen(w->text);
            w->sel_anchor = w->cursor;
            w->sel_end = w->cursor;
            w->scroll_x = 0;
            ttui_input_ensure_visible(w);
            ttui_mark_widget_dirty(win, w);
            return TTOS_OK;

        case TTUI_CHECKBOX:
            ttui_mark_widget_dirty(win, w);
            copy_short_text(w->text, text);
            w->w = 16 + 8 + ttui_measure_utf8_px(w->text);
            w->base_w = w->w;
            ttui_mark_widget_dirty(win, w);
            return TTOS_OK;

        case TTUI_TEXTBOX:
            textbox_set_content(w, text, false);
            ttui_mark_widget_dirty(win, w);
            return TTOS_OK;

        case TTUI_EDITOR:
            return ttui_editor_set_text(win, id, text, strlen(text));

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
        case TTUI_MENU_BUTTON:
        case TTUI_INPUT:
        case TTUI_CHECKBOX:
            src = w->text;
            len = strlen(w->text);
            break;
        case TTUI_TEXTBOX:
            src = w->tb_buf ? w->tb_buf : "";
            len = w->tb_len;
            break;
        case TTUI_EDITOR:
            return ttui_editor_get_text(win, id, buf, cap);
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
    if (w->kind == TTUI_EDITOR) {
        return ttui_editor_append_text_internal(win, w, text);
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
        w->sel_anchor = 0;
        w->sel_end = 0;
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
    if (w->kind == TTUI_TABS && w->tabs) {
        if (value < 0 || value >= w->tabs->count) {
            return TTOS_ERR_INVAL;
        }
        if (w->value != value) {
            w->value = value;
            ttui_mark_full_dirty(win);
        }
        return TTOS_OK;
    }
    if (w->kind == TTUI_SCROLL) {
        return ttui_scroll_to(win, id, value);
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
    if (w->kind == TTUI_PROGRESS || w->kind == TTUI_CHECKBOX ||
        w->kind == TTUI_TABS || w->kind == TTUI_SCROLL) {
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
            if (win->sel_drag_id == id) win->sel_drag_id = 0;
        }
        ttui_mark_full_dirty(win);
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
            if (win->sel_drag_id == id) win->sel_drag_id = 0;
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
    if (!ttui_widget_is_focusable(w) ||
        !ttui_widget_effective_visible(win, w) ||
        !ttui_widget_effective_enabled(win, w)) {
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

/* ---- text selection (rev 9 §7.24) --------------------------------------- */

int64_t ttui_get_selection(const ttui_window_t* win, ttui_id_t id, size_t* start, size_t* end) {
    if (!win || !win->open) {
        return TTOS_ERR_BADF;
    }
    const ttui_widget_t* w = ttui_find_widget_const(win, id);
    if (!w) {
        return TTOS_ERR_BADF;
    }
    if (w->kind != TTUI_INPUT && w->kind != TTUI_TEXTBOX && w->kind != TTUI_EDITOR) {
        return TTOS_ERR_INVAL;
    }
    size_t s = 0, e = 0;
    ttui_sel_ordered(w, &s, &e);
    if (start) *start = s;
    if (end)   *end   = e;
    return TTOS_OK;
}

int64_t ttui_set_selection(ttui_window_t* win, ttui_id_t id, size_t start, size_t end) {
    if (!win || !win->open) {
        return TTOS_ERR_BADF;
    }
    ttui_widget_t* w = ttui_find_widget(win, id);
    if (!w) {
        return TTOS_ERR_BADF;
    }
    const char* buf = NULL;
    size_t len = 0;
    if (w->kind == TTUI_INPUT) {
        buf = w->text;
        len = strlen(w->text);
    } else if (w->kind == TTUI_TEXTBOX) {
        buf = w->tb_buf ? w->tb_buf : "";
        len = w->tb_len;
    } else if (w->kind == TTUI_EDITOR && w->editor) {
        buf = w->editor->buf ? w->editor->buf : "";
        len = w->editor->len;
    } else {
        return TTOS_ERR_INVAL;
    }

    size_t s = ttui_utf8_snap_boundary(buf, len, start);
    size_t e = ttui_utf8_snap_boundary(buf, len, end);
    if (s > e) {
        size_t tmp = s;
        s = e;
        e = tmp;
    }
    w->sel_anchor = s;
    w->sel_end = e;
    if (w->kind == TTUI_INPUT) {
        w->cursor = e;
        ttui_input_ensure_visible(w);
    } else if (w->kind == TTUI_EDITOR) {
        w->cursor = e;
        ttui_editor_sync_from_offset(w);
    }
    ttui_mark_widget_dirty(win, w);
    return TTOS_OK;
}

/* ---- clipboard (spec rev 7 §7.6, rev 9 §7.24 selection) ----------------- */

int64_t ttui_clipboard_set(const char* text, size_t len) {
    return ttos_clipboard_set(text, len);
}

int64_t ttui_clipboard_get(char* buf, size_t cap) {
    int64_t r = ttos_clipboard_get(buf, cap);
    if (r >= 0 && buf && cap > (size_t)r) {
        buf[(size_t)r] = '\0';
    }
    return r;
}

int64_t ttui_copy(ttui_window_t* win, ttui_id_t id) {
    if (!win || !win->open) {
        return TTOS_ERR_BADF;
    }
    const ttui_widget_t* w = ttui_find_widget_const(win, id);
    if (!w) {
        return TTOS_ERR_BADF;
    }
    switch (w->kind) {
        case TTUI_LABEL:
        case TTUI_BUTTON:
        case TTUI_MENU_BUTTON:
        case TTUI_CHECKBOX:
            return ttos_clipboard_set(w->text, strlen(w->text));
        case TTUI_INPUT: {
            size_t len = strlen(w->text);
            size_t s = 0, e = 0;
            ttui_sel_ordered(w, &s, &e);
            if (e > len) e = len;
            if (s < e) {
                return ttos_clipboard_set(w->text + s, e - s);
            }
            return ttos_clipboard_set(w->text, len);
        }
        case TTUI_TEXTBOX: {
            const char* buf = w->tb_buf ? w->tb_buf : "";
            size_t s = 0, e = 0;
            ttui_sel_ordered(w, &s, &e);
            if (e > w->tb_len) e = w->tb_len;
            if (s < e) {
                return ttos_clipboard_set(buf + s, e - s);
            }
            return ttos_clipboard_set(buf, w->tb_len);
        }
        case TTUI_EDITOR:
            return ttui_editor_copy_internal(w);
        default:
            return TTOS_ERR_INVAL;
    }
}

int64_t ttui_cut(ttui_window_t* win, ttui_id_t id) {
    if (!win || !win->open) {
        return TTOS_ERR_BADF;
    }
    ttui_widget_t* w = ttui_find_widget(win, id);
    if (!w) {
        return TTOS_ERR_BADF;
    }
    if (w->kind == TTUI_EDITOR) {
        return ttui_editor_cut_internal(win, w);
    }
    if (w->kind != TTUI_INPUT) {
        return TTOS_ERR_INVAL;
    }
    size_t len = strlen(w->text);
    size_t s = 0, e = 0;
    ttui_sel_ordered(w, &s, &e);
    if (e > len) e = len;
    if (s < e) {
        int64_t r = ttos_clipboard_set(w->text + s, e - s);
        if (r < 0) {
            return r;
        }
        ttui_input_delete_selection(w);
        ttui_mark_widget_dirty(win, w);
        return TTOS_OK;
    }
    int64_t r = ttos_clipboard_set(w->text, len);
    if (r < 0) {
        return r;
    }
    w->text[0] = '\0';
    w->cursor = 0;
    w->sel_anchor = 0;
    w->sel_end = 0;
    w->scroll_x = 0;
    ttui_mark_widget_dirty(win, w);
    return TTOS_OK;
}

int64_t ttui_paste(ttui_window_t* win, ttui_id_t id) {
    if (!win || !win->open) {
        return TTOS_ERR_BADF;
    }
    ttui_widget_t* w = ttui_find_widget(win, id);
    if (!w) {
        return TTOS_ERR_BADF;
    }
    if (w->kind == TTUI_EDITOR) {
        return ttui_editor_paste_internal(win, w);
    }
    if (w->kind != TTUI_INPUT) {
        return TTOS_ERR_INVAL;
    }

    char clip_buf[512];
    int64_t total = ttos_clipboard_get(clip_buf, sizeof(clip_buf));
    if (total < 0) {
        return total;
    }
    if (total == 0) {
        return 0;
    }
    size_t got = ((size_t)total < sizeof(clip_buf)) ? (size_t)total : sizeof(clip_buf);

    /* Extract first line and drop control characters (< 0x20 and 0x7F) */
    char filtered[TTUI_TEXT_MAX + 1];
    size_t fn = 0;
    for (size_t i = 0; i < got && fn < TTUI_TEXT_MAX; ++i) {
        uint8_t u = (uint8_t)clip_buf[i];
        if (u == '\n' || u == '\r') {
            break;
        }
        if (u < 0x20u || u == 0x7Fu) {
            continue;
        }
        filtered[fn++] = clip_buf[i];
    }

    bool had_sel = ttui_input_delete_selection(w);
    size_t cur_len = strlen(w->text);
    if (w->cursor > cur_len) {
        w->cursor = cur_len;
    }
    if (cur_len >= TTUI_TEXT_MAX || fn == 0) {
        if (had_sel) {
            ttui_mark_widget_dirty(win, w);
        }
        return 0;
    }

    size_t avail = TTUI_TEXT_MAX - cur_len;
    size_t ins = ttui_utf8_truncate_boundary(filtered, fn, avail);
    if (ins == 0) {
        if (had_sel) {
            ttui_mark_widget_dirty(win, w);
        }
        return 0;
    }

    memmove(w->text + w->cursor + ins, w->text + w->cursor, cur_len - w->cursor + 1);
    memcpy(w->text + w->cursor, filtered, ins);
    w->cursor += ins;
    w->sel_anchor = w->cursor;
    w->sel_end = w->cursor;
    ttui_input_ensure_visible(w);
    ttui_mark_widget_dirty(win, w);
    return (int64_t)ins;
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
    size_t total = (size_t)w->canvas_w * (size_t)w->canvas_h;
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
    if (x >= 0 && y >= 0 && x < w->canvas_w && y < w->canvas_h) {
        w->canvas_px[y * w->canvas_w + x] = rgb_to_argb(rgb);
        int32_t ax = 0, ay = 0;
        ttui_widget_abs_rect(win, w, &ax, &ay, NULL, NULL, NULL, NULL);
        ttui_mark_rect_dirty(win, ax + x, ay + y, 1, 1);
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
    int32_t x1 = (x + rw > w->canvas_w) ? w->canvas_w : (x + rw);
    int32_t y1 = (y + rh > w->canvas_h) ? w->canvas_h : (y + rh);
    if (x0 >= x1 || y0 >= y1) {
        return TTOS_OK;
    }
    uint32_t col = rgb_to_argb(rgb);
    for (int32_t py = y0; py < y1; ++py) {
        uint32_t* row = w->canvas_px + py * w->canvas_w;
        for (int32_t px = x0; px < x1; ++px) {
            row[px] = col;
        }
    }
    int32_t ax = 0, ay = 0;
    ttui_widget_abs_rect(win, w, &ax, &ay, NULL, NULL, NULL, NULL);
    ttui_mark_rect_dirty(win, ax + x0, ay + y0, x1 - x0, y1 - y0);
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

    int32_t min_x = w->canvas_w, min_y = w->canvas_h, max_x = -1, max_y = -1;
    for (;;) {
        if (x0 >= 0 && y0 >= 0 && x0 < w->canvas_w && y0 < w->canvas_h) {
            w->canvas_px[y0 * w->canvas_w + x0] = col;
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
        int32_t ax = 0, ay = 0;
        ttui_widget_abs_rect(win, w, &ax, &ay, NULL, NULL, NULL, NULL);
        ttui_mark_rect_dirty(win, ax + min_x, ay + min_y, max_x - min_x + 1, max_y - min_y + 1);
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
    ttui_draw_utf8_buf(w->canvas_px, w->canvas_w, w->canvas_w, w->canvas_h,
                       0, 0, w->canvas_w, w->canvas_h, x, y, text, rgb_to_argb(rgb));
    int32_t tw = ttui_measure_utf8_px(text);
    int32_t x0 = (x < 0) ? 0 : x;
    int32_t y0 = (y < 0) ? 0 : y;
    int32_t x1 = (x + tw > w->canvas_w) ? w->canvas_w : (x + tw);
    int32_t y1 = (y + TTUI_FONT_H > w->canvas_h) ? w->canvas_h : (y + TTUI_FONT_H);
    if (x0 < x1 && y0 < y1) {
        int32_t ax = 0, ay = 0;
        ttui_widget_abs_rect(win, w, &ax, &ay, NULL, NULL, NULL, NULL);
        ttui_mark_rect_dirty(win, ax + x0, ay + y0, x1 - x0, y1 - y0);
    }
    return TTOS_OK;
}
