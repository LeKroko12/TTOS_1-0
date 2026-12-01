/*
 * TTOS 1.0 - TT-UI rendering primitives, widget painters & dirty presentation (rev 9 §7.24)
 */
#include "ttui_internal.h"

static inline uint32_t rgb_to_argb(uint32_t rgb) {
    return 0xFF000000u | (rgb & 0x00FFFFFFu);
}

static void fill_rect(ttui_window_t* win, int32_t x, int32_t y, int32_t w, int32_t h,
                      int32_t cx0, int32_t cy0, int32_t cx1, int32_t cy1, uint32_t argb) {
    int32_t x0 = x;
    int32_t y0 = y;
    int32_t x1 = x + w;
    int32_t y1 = y + h;
    if (x0 < cx0) x0 = cx0;
    if (y0 < cy0) y0 = cy0;
    if (x1 > cx1) x1 = cx1;
    if (y1 > cy1) y1 = cy1;
    if (x0 >= x1 || y0 >= y1) {
        return;
    }
    for (int32_t py = y0; py < y1; ++py) {
        uint32_t* row = win->surface + py * win->stride_px;
        for (int32_t px = x0; px < x1; ++px) {
            row[px] = argb;
        }
    }
}

static void draw_rect_outline(ttui_window_t* win, int32_t x, int32_t y, int32_t w, int32_t h,
                              int32_t thick, int32_t cx0, int32_t cy0, int32_t cx1, int32_t cy1,
                              uint32_t argb) {
    if (w <= 0 || h <= 0 || thick <= 0) {
        return;
    }
    fill_rect(win, x, y, w, thick, cx0, cy0, cx1, cy1, argb);
    fill_rect(win, x, y + h - thick, w, thick, cx0, cy0, cx1, cy1, argb);
    fill_rect(win, x, y, thick, h, cx0, cy0, cx1, cy1, argb);
    fill_rect(win, x + w - thick, y, thick, h, cx0, cy0, cx1, cy1, argb);
}

static bool point_in_rounded_rect(int32_t lx, int32_t ly, int32_t w, int32_t h, int32_t r) {
    if (lx < 0 || ly < 0 || lx >= w || ly >= h) {
        return false;
    }
    if (r <= 0) {
        return true;
    }
    int32_t dx = 0;
    int32_t dy = 0;
    if (lx < r && ly < r) {
        dx = r - 1 - lx;
        dy = r - 1 - ly;
    } else if (lx >= w - r && ly < r) {
        dx = lx - (w - r);
        dy = r - 1 - ly;
    } else if (lx < r && ly >= h - r) {
        dx = r - 1 - lx;
        dy = ly - (h - r);
    } else if (lx >= w - r && ly >= h - r) {
        dx = lx - (w - r);
        dy = ly - (h - r);
    } else {
        return true;
    }
    return (dx * dx + dy * dy) <= (r * r);
}

static void fill_rounded_rect(ttui_window_t* win, int32_t x, int32_t y, int32_t w, int32_t h,
                              int32_t radius, int32_t cx0, int32_t cy0, int32_t cx1, int32_t cy1,
                              uint32_t argb) {
    if (w <= 0 || h <= 0) {
        return;
    }
    int32_t r = radius;
    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;

    int32_t x0 = (x < cx0) ? cx0 : x;
    int32_t y0 = (y < cy0) ? cy0 : y;
    int32_t x1 = (x + w > cx1) ? cx1 : (x + w);
    int32_t y1 = (y + h > cy1) ? cy1 : (y + h);
    if (x0 >= x1 || y0 >= y1) {
        return;
    }

    for (int32_t py = y0; py < y1; ++py) {
        uint32_t* row = win->surface + py * win->stride_px;
        int32_t ly = py - y;
        for (int32_t px = x0; px < x1; ++px) {
            if (point_in_rounded_rect(px - x, ly, w, h, r)) {
                row[px] = argb;
            }
        }
    }
}

static void draw_rounded_outline(ttui_window_t* win, int32_t x, int32_t y, int32_t w, int32_t h,
                                 int32_t radius, int32_t cx0, int32_t cy0, int32_t cx1, int32_t cy1,
                                 uint32_t argb) {
    if (w <= 2 || h <= 2) {
        return;
    }
    int32_t r = radius;
    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;
    int32_t ir = (r > 1) ? (r - 1) : 0;

    int32_t x0 = (x < cx0) ? cx0 : x;
    int32_t y0 = (y < cy0) ? cy0 : y;
    int32_t x1 = (x + w > cx1) ? cx1 : (x + w);
    int32_t y1 = (y + h > cy1) ? cy1 : (y + h);
    if (x0 >= x1 || y0 >= y1) {
        return;
    }

    for (int32_t py = y0; py < y1; ++py) {
        uint32_t* row = win->surface + py * win->stride_px;
        int32_t ly = py - y;
        for (int32_t px = x0; px < x1; ++px) {
            int32_t lx = px - x;
            if (point_in_rounded_rect(lx, ly, w, h, r) &&
                !point_in_rounded_rect(lx - 1, ly - 1, w - 2, h - 2, ir)) {
                row[px] = argb;
            }
        }
    }
}

static void draw_focus_ring_at(ttui_window_t* win, int32_t ax, int32_t ay, int32_t w, int32_t h,
                               int32_t cx0, int32_t cy0, int32_t cx1, int32_t cy1) {
    uint32_t accent = rgb_to_argb(ttui_color(win, TTUI_COLOR_ACCENT));
    draw_rect_outline(win, ax - 3, ay - 3, w + 6, h + 6, 2, cx0, cy0, cx1, cy1, accent);
}

static void draw_text_ellipsis(ttui_window_t* win, int32_t x, int32_t y, int32_t max_w,
                               int32_t cx0, int32_t cy0, int32_t cx1, int32_t cy1,
                               const char* s, uint32_t argb) {
    if (!s || !*s || max_w < TTUI_FONT_W) {
        return;
    }
    int32_t tw = ttui_measure_utf8_px(s);
    if (tw <= max_w) {
        ttui_draw_utf8_buf(win->surface, win->stride_px, win->width, win->height,
                           cx0, cy0, cx1, cy1, x, y, s, argb);
        return;
    }
    int32_t max_chars = max_w / TTUI_FONT_W;
    if (max_chars <= 3) {
        ttui_draw_utf8_buf(win->surface, win->stride_px, win->width, win->height,
                           cx0, cy0, cx1, cy1, x, y, "...", argb);
        return;
    }
    int32_t keep = max_chars - 3;
    size_t slen = strlen(s);
    size_t pos = 0;
    int32_t cnt = 0;
    while (pos < slen && cnt < keep) {
        pos = ttui_utf8_next_char(s, slen, pos);
        cnt++;
    }
    ttui_draw_utf8_n_buf(win->surface, win->stride_px, win->width, win->height,
                         cx0, cy0, cx1, cy1, x, y, s, pos, argb);
    ttui_draw_utf8_buf(win->surface, win->stride_px, win->width, win->height,
                       cx0, cy0, cx1, cy1, x + cnt * TTUI_FONT_W, y, "...", argb);
}

static void paint_label(ttui_window_t* win, const ttui_widget_t* w, int32_t ax, int32_t ay,
                        int32_t cx0, int32_t cy0, int32_t cx1, int32_t cy1) {
    bool en = ttui_widget_effective_enabled(win, w);
    uint32_t fg = rgb_to_argb(ttui_color(win, en ? TTUI_COLOR_FG : TTUI_COLOR_MUTED));
    ttui_draw_utf8_buf(win->surface, win->stride_px, win->width, win->height,
                       cx0, cy0, cx1, cy1, ax, ay, w->text, fg);
}

static void paint_button(ttui_window_t* win, const ttui_widget_t* w, int32_t ax, int32_t ay,
                         int32_t cx0, int32_t cy0, int32_t cx1, int32_t cy1, bool is_menu) {
    bool en = ttui_widget_effective_enabled(win, w);
    bool pressed = (win->pressed_id == w->id) && en;
    uint32_t fill_rgb;
    uint32_t text_rgb;

    if (!en) {
        fill_rgb = ttui_color(win, TTUI_COLOR_PANEL);
        text_rgb = ttui_color(win, TTUI_COLOR_MUTED);
    } else {
        fill_rgb = ttui_color(win, TTUI_COLOR_ACCENT);
        if (pressed) {
            fill_rgb = ttui_darken_rgb(fill_rgb, 36);
        }
        text_rgb = 0xFFFFFFu;
    }

    fill_rounded_rect(win, ax, ay, w->w, w->h, TTUI_BTN_RADIUS,
                      cx0, cy0, cx1, cy1, rgb_to_argb(fill_rgb));
    if (!en) {
        draw_rounded_outline(win, ax, ay, w->w, w->h, TTUI_BTN_RADIUS,
                             cx0, cy0, cx1, cy1, rgb_to_argb(ttui_border_color(win)));
    }

    int32_t right_pad = is_menu ? 16 : 4;
    int32_t tw = ttui_measure_utf8_px(w->text);
    int32_t tx = ax + ((w->w - right_pad) - tw) / 2;
    if (tx < ax + 6) tx = ax + 6;
    int32_t ty = ay + (w->h - TTUI_FONT_H) / 2;
    int32_t icx0 = (ax + 4 > cx0) ? (ax + 4) : cx0;
    int32_t icy0 = (ay > cy0) ? ay : cy0;
    int32_t icx1 = (ax + w->w - right_pad < cx1) ? (ax + w->w - right_pad) : cx1;
    int32_t icy1 = (ay + w->h < cy1) ? (ay + w->h) : cy1;

    ttui_draw_utf8_buf(win->surface, win->stride_px, win->width, win->height,
                       icx0, icy0, icx1, icy1, tx, ty, w->text, rgb_to_argb(text_rgb));

    if (is_menu && w->w >= 20) {
        int32_t vx = ax + w->w - 13;
        int32_t vy = ay + w->h / 2 - 2;
        uint32_t acol = rgb_to_argb(text_rgb);
        fill_rect(win, vx,     vy,     7, 1, cx0, cy0, cx1, cy1, acol);
        fill_rect(win, vx + 1, vy + 1, 5, 1, cx0, cy0, cx1, cy1, acol);
        fill_rect(win, vx + 2, vy + 2, 3, 1, cx0, cy0, cx1, cy1, acol);
        fill_rect(win, vx + 3, vy + 3, 1, 1, cx0, cy0, cx1, cy1, acol);
    }

    if (win->focused_id == w->id && en) {
        draw_focus_ring_at(win, ax, ay, w->w, w->h, cx0, cy0, cx1, cy1);
    }
}

static void paint_input(ttui_window_t* win, const ttui_widget_t* w, int32_t ax, int32_t ay,
                        int32_t cx0, int32_t cy0, int32_t cx1, int32_t cy1) {
    bool en = ttui_widget_effective_enabled(win, w);
    uint32_t panel_rgb  = ttui_color(win, TTUI_COLOR_PANEL);
    uint32_t accent_rgb = ttui_color(win, TTUI_COLOR_ACCENT);
    uint32_t panel  = rgb_to_argb(panel_rgb);
    uint32_t border = rgb_to_argb(ttui_border_color(win));
    uint32_t fg     = rgb_to_argb(ttui_color(win, en ? TTUI_COLOR_FG : TTUI_COLOR_MUTED));
    uint32_t muted  = rgb_to_argb(ttui_color(win, TTUI_COLOR_MUTED));

    fill_rect(win, ax, ay, w->w, w->h, cx0, cy0, cx1, cy1, panel);
    draw_rect_outline(win, ax, ay, w->w, w->h, 1, cx0, cy0, cx1, cy1, border);

    int32_t pad = 6;
    int32_t icx0 = (ax + pad > cx0) ? (ax + pad) : cx0;
    int32_t icy0 = (ay + 2 > cy0) ? (ay + 2) : cy0;
    int32_t icx1 = (ax + w->w - pad < cx1) ? (ax + w->w - pad) : cx1;
    int32_t icy1 = (ay + w->h - 2 < cy1) ? (ay + w->h - 2) : cy1;
    int32_t ty = ay + (w->h - TTUI_FONT_H) / 2;

    if (w->text[0] == '\0') {
        if (w->placeholder[0] != '\0') {
            ttui_draw_utf8_buf(win->surface, win->stride_px, win->width, win->height,
                               icx0, icy0, icx1, icy1, ax + pad, ty, w->placeholder, muted);
        }
    } else {
        /* Selection highlight (ACCENT 30% alpha over PANEL) */
        size_t s = 0, e = 0;
        ttui_sel_ordered(w, &s, &e);
        size_t tlen = strlen(w->text);
        if (e > tlen) e = tlen;
        if (s < e) {
            int32_t sx0 = ax + pad + ttui_measure_utf8_prefix_px(w->text, s) - w->scroll_x;
            int32_t sx1 = ax + pad + ttui_measure_utf8_prefix_px(w->text, e) - w->scroll_x;
            if (sx1 > sx0) {
                uint32_t sel_bg = rgb_to_argb(ttui_blend_rgb(panel_rgb, accent_rgb, 77u));
                fill_rect(win, sx0, ty, sx1 - sx0, TTUI_FONT_H, icx0, icy0, icx1, icy1, sel_bg);
            }
        }
        ttui_draw_utf8_buf(win->surface, win->stride_px, win->width, win->height,
                           icx0, icy0, icx1, icy1, ax + pad - w->scroll_x, ty, w->text, fg);
    }

    if (win->focused_id == w->id && en) {
        int32_t caret_px = ttui_measure_utf8_prefix_px(w->text, w->cursor);
        int32_t caret_x = ax + pad + caret_px - w->scroll_x;
        if (caret_x >= ax + pad && caret_x < ax + w->w - pad) {
            fill_rect(win, caret_x, ay + 5, 1, w->h - 10, icx0, icy0, icx1, icy1, fg);
        }
        draw_focus_ring_at(win, ax, ay, w->w, w->h, cx0, cy0, cx1, cy1);
    }
}

static void paint_checkbox(ttui_window_t* win, const ttui_widget_t* w, int32_t ax, int32_t ay,
                           int32_t cx0, int32_t cy0, int32_t cx1, int32_t cy1) {
    bool en = ttui_widget_effective_enabled(win, w);
    int32_t bx = ax;
    int32_t by = ay + (w->h - 16) / 2;

    if (w->value != 0) {
        uint32_t fill = rgb_to_argb(ttui_color(win, en ? TTUI_COLOR_ACCENT : TTUI_COLOR_MUTED));
        fill_rounded_rect(win, bx, by, 16, 16, 3, cx0, cy0, cx1, cy1, fill);
        uint32_t white = 0xFFFFFFFFu;
        for (int32_t i = 0; i < 4; ++i) {
            fill_rect(win, bx + 3 + i, by + 8 + i, 2, 2, cx0, cy0, cx1, cy1, white);
        }
        for (int32_t i = 0; i < 6; ++i) {
            fill_rect(win, bx + 6 + i, by + 11 - i, 2, 2, cx0, cy0, cx1, cy1, white);
        }
    } else {
        uint32_t panel = rgb_to_argb(ttui_color(win, TTUI_COLOR_PANEL));
        uint32_t border = rgb_to_argb(ttui_border_color(win));
        fill_rounded_rect(win, bx, by, 16, 16, 3, cx0, cy0, cx1, cy1, panel);
        draw_rounded_outline(win, bx, by, 16, 16, 3, cx0, cy0, cx1, cy1, border);
    }

    uint32_t fg = rgb_to_argb(ttui_color(win, en ? TTUI_COLOR_FG : TTUI_COLOR_MUTED));
    int32_t tx = ax + 16 + 8;
    int32_t ty = ay + (w->h - TTUI_FONT_H) / 2;
    ttui_draw_utf8_buf(win->surface, win->stride_px, win->width, win->height,
                       cx0, cy0, cx1, cy1, tx, ty, w->text, fg);

    if (win->focused_id == w->id && en) {
        draw_focus_ring_at(win, ax, ay, w->w, w->h, cx0, cy0, cx1, cy1);
    }
}

/* Iterate wrapped visual lines of a textbox's UTF-8 content. */
static int32_t textbox_layout_or_draw(ttui_window_t* draw_win, const ttui_widget_t* w,
                                      int32_t ax, int32_t ay,
                                      int32_t cx0, int32_t cy0, int32_t cx1, int32_t cy1,
                                      int32_t* out_vis_rows, int32_t* out_cols) {
    int32_t pad_x = 6;
    int32_t pad_y = 4;
    int32_t text_w = w->w - pad_x - 4 - TTUI_SCROLLBAR_W;
    int32_t cols = text_w / TTUI_FONT_W;
    if (cols < 1) cols = 1;
    int32_t vis_rows = (w->h - pad_y * 2) / TTUI_FONT_H;
    if (vis_rows < 1) vis_rows = 1;

    if (out_vis_rows) *out_vis_rows = vis_rows;
    if (out_cols) *out_cols = cols;

    if (!w->tb_buf || w->tb_len == 0) {
        return 0;
    }

    bool en = draw_win ? ttui_widget_effective_enabled(draw_win, w) : true;
    uint32_t fg = draw_win ? rgb_to_argb(ttui_color(draw_win, en ? TTUI_COLOR_FG : TTUI_COLOR_MUTED)) : 0;
    uint32_t sel_bg = draw_win ? rgb_to_argb(ttui_blend_rgb(ttui_color(draw_win, TTUI_COLOR_PANEL),
                                                            ttui_color(draw_win, TTUI_COLOR_ACCENT), 77u)) : 0;
    size_t sel_s = 0, sel_e = 0;
    ttui_sel_ordered(w, &sel_s, &sel_e);
    bool has_sel = (sel_s < sel_e);

    int32_t icx0 = draw_win ? ((ax + pad_x > cx0) ? (ax + pad_x) : cx0) : 0;
    int32_t icy0 = draw_win ? ((ay + pad_y > cy0) ? (ay + pad_y) : cy0) : 0;
    int32_t icx1 = draw_win ? ((ax + w->w - TTUI_SCROLLBAR_W - 2 < cx1) ? (ax + w->w - TTUI_SCROLLBAR_W - 2) : cx1) : 0;
    int32_t icy1 = draw_win ? ((ay + w->h - pad_y < cy1) ? (ay + w->h - pad_y) : cy1) : 0;

    int32_t line_idx = 0;
    size_t i = 0;
    while (i < w->tb_len) {
        int32_t col = 0;
        int32_t py = ay + pad_y + (line_idx - w->tb_scroll) * TTUI_FONT_H;
        bool visible_line = (draw_win != NULL && line_idx >= w->tb_scroll && line_idx < w->tb_scroll + vis_rows);

        while (i < w->tb_len) {
            size_t char_off = i;
            uint8_t b = (uint8_t)w->tb_buf[i];
            if (b == '\n') {
                i++;
                break;
            }
            if (b == '\r') {
                i++;
                continue;
            }
            uint32_t cp = 0;
            bool trunc = false;
            size_t step = ttui_utf8_decode_next((const uint8_t*)(w->tb_buf + i), w->tb_len - i, &cp, &trunc);
            if (step == 0) {
                i = w->tb_len;
                break;
            }
            i += step;
            if (cp == '\t') {
                cp = ' ';
            }

            if (col >= cols) {
                line_idx++;
                col = 0;
                py = ay + pad_y + (line_idx - w->tb_scroll) * TTUI_FONT_H;
                visible_line = (draw_win != NULL && line_idx >= w->tb_scroll && line_idx < w->tb_scroll + vis_rows);
            }
            if (visible_line) {
                int32_t px = ax + pad_x + col * TTUI_FONT_W;
                if (has_sel && char_off >= sel_s && char_off < sel_e) {
                    fill_rect(draw_win, px, py, TTUI_FONT_W, TTUI_FONT_H,
                              icx0, icy0, icx1, icy1, sel_bg);
                }
                if (cp >= 0x20u) {
                    ttui_draw_cp_buf(draw_win->surface, draw_win->stride_px,
                                     draw_win->width, draw_win->height,
                                     icx0, icy0, icx1, icy1, px, py, cp, fg);
                }
            }
            col++;
        }

        line_idx++;
    }

    return line_idx;
}

size_t ttui_textbox_hit_offset(const ttui_window_t* win, const ttui_widget_t* w,
                               int32_t abs_x, int32_t abs_y) {
    if (!win || !w || !w->tb_buf || w->tb_len == 0) {
        return 0;
    }
    int32_t ax = 0, ay = 0;
    ttui_widget_abs_rect(win, w, &ax, &ay, NULL, NULL, NULL, NULL);
    int32_t pad_x = 6;
    int32_t pad_y = 4;
    int32_t text_w = w->w - pad_x - 4 - TTUI_SCROLLBAR_W;
    int32_t cols = text_w / TTUI_FONT_W;
    if (cols < 1) cols = 1;

    int32_t target_line = w->tb_scroll + (abs_y - (ay + pad_y)) / TTUI_FONT_H;
    if (target_line < 0) target_line = 0;
    int32_t target_col = (abs_x - (ax + pad_x) + TTUI_FONT_W / 2) / TTUI_FONT_W;
    if (target_col < 0) target_col = 0;

    int32_t line_idx = 0;
    size_t i = 0;
    while (i < w->tb_len) {
        int32_t col = 0;
        while (i < w->tb_len) {
            size_t char_off = i;
            uint8_t b = (uint8_t)w->tb_buf[i];
            if (b == '\n') {
                if (line_idx == target_line) {
                    return char_off;
                }
                i++;
                break;
            }
            if (b == '\r') {
                i++;
                continue;
            }
            uint32_t cp = 0;
            bool trunc = false;
            size_t step = ttui_utf8_decode_next((const uint8_t*)(w->tb_buf + i), w->tb_len - i, &cp, &trunc);
            if (step == 0) {
                return w->tb_len;
            }
            if (col >= cols) {
                if (line_idx == target_line) {
                    return char_off;
                }
                line_idx++;
                col = 0;
            }
            if (line_idx == target_line && col >= target_col) {
                return char_off;
            }
            i += step;
            col++;
        }
        line_idx++;
    }
    return w->tb_len;
}

int32_t ttui_textbox_layout_info(const ttui_widget_t* w, int32_t* out_vis_rows,
                                 int32_t* out_cols, int32_t* out_total_lines) {
    int32_t vis_rows = 1;
    int32_t cols = 1;
    int32_t total = textbox_layout_or_draw(NULL, w, 0, 0, 0, 0, 0, 0, &vis_rows, &cols);
    if (out_vis_rows) *out_vis_rows = vis_rows;
    if (out_cols) *out_cols = cols;
    if (out_total_lines) *out_total_lines = total;
    return total;
}

void ttui_textbox_thumb_rect(const ttui_window_t* win, const ttui_widget_t* w,
                             int32_t* out_track_y, int32_t* out_track_h,
                             int32_t* out_thumb_y, int32_t* out_thumb_h) {
    int32_t ax = 0, ay = 0;
    ttui_widget_abs_rect(win, w, &ax, &ay, NULL, NULL, NULL, NULL);
    int32_t vis_rows = 1;
    int32_t total = 0;
    ttui_textbox_layout_info(w, &vis_rows, NULL, &total);

    int32_t track_y = ay + 2;
    int32_t track_h = w->h - 4;
    if (track_h < 4) track_h = 4;

    int32_t thumb_h = track_h;
    int32_t thumb_y = track_y;
    if (total > vis_rows) {
        thumb_h = (track_h * vis_rows) / total;
        if (thumb_h < 16) thumb_h = 16;
        if (thumb_h > track_h) thumb_h = track_h;
        int32_t max_scroll = total - vis_rows;
        int32_t clamped = w->tb_scroll;
        if (clamped < 0) clamped = 0;
        if (clamped > max_scroll) clamped = max_scroll;
        int32_t travel = track_h - thumb_h;
        thumb_y = track_y + (max_scroll > 0 ? (travel * clamped) / max_scroll : 0);
    }

    if (out_track_y) *out_track_y = track_y;
    if (out_track_h) *out_track_h = track_h;
    if (out_thumb_y) *out_thumb_y = thumb_y;
    if (out_thumb_h) *out_thumb_h = thumb_h;
}

static void paint_textbox(ttui_window_t* win, ttui_widget_t* w, int32_t ax, int32_t ay,
                          int32_t cx0, int32_t cy0, int32_t cx1, int32_t cy1) {
    uint32_t panel  = rgb_to_argb(ttui_color(win, TTUI_COLOR_PANEL));
    uint32_t border = rgb_to_argb(ttui_border_color(win));
    uint32_t bg     = rgb_to_argb(ttui_color(win, TTUI_COLOR_BG));
    uint32_t muted  = rgb_to_argb(ttui_color(win, TTUI_COLOR_MUTED));

    fill_rect(win, ax, ay, w->w, w->h, cx0, cy0, cx1, cy1, panel);
    draw_rect_outline(win, ax, ay, w->w, w->h, 1, cx0, cy0, cx1, cy1, border);

    int32_t vis_rows = 1;
    int32_t total = textbox_layout_or_draw(win, w, ax, ay, cx0, cy0, cx1, cy1, &vis_rows, NULL);
    w->tb_total_lines = total;

    int32_t sb_x = ax + w->w - TTUI_SCROLLBAR_W - 1;
    int32_t track_y = 0, track_h = 0, thumb_y = 0, thumb_h = 0;
    ttui_textbox_thumb_rect(win, w, &track_y, &track_h, &thumb_y, &thumb_h);
    fill_rect(win, sb_x, track_y, TTUI_SCROLLBAR_W, track_h, cx0, cy0, cx1, cy1, bg);
    fill_rounded_rect(win, sb_x + 2, thumb_y, TTUI_SCROLLBAR_W - 4, thumb_h, 3,
                      cx0, cy0, cx1, cy1, muted);
}

static void paint_progress(ttui_window_t* win, const ttui_widget_t* w, int32_t ax, int32_t ay,
                           int32_t cx0, int32_t cy0, int32_t cx1, int32_t cy1) {
    bool en = ttui_widget_effective_enabled(win, w);
    uint32_t panel  = rgb_to_argb(ttui_color(win, TTUI_COLOR_PANEL));
    uint32_t border = rgb_to_argb(ttui_border_color(win));
    uint32_t fill   = rgb_to_argb(ttui_color(win, en ? TTUI_COLOR_ACCENT : TTUI_COLOR_MUTED));

    fill_rounded_rect(win, ax, ay, w->w, w->h, 4, cx0, cy0, cx1, cy1, panel);
    if (w->value > 0) {
        int32_t fw = (w->w * w->value) / 100;
        if (fw > 0) {
            fill_rounded_rect(win, ax, ay, fw, w->h, 4, cx0, cy0, cx1, cy1, fill);
        }
    }
    draw_rounded_outline(win, ax, ay, w->w, w->h, 4, cx0, cy0, cx1, cy1, border);
}

static void paint_canvas(ttui_window_t* win, const ttui_widget_t* w, int32_t ax, int32_t ay,
                         int32_t cx0, int32_t cy0, int32_t cx1, int32_t cy1) {
    if (!w->canvas_px || w->canvas_w <= 0 || w->canvas_h <= 0) {
        return;
    }
    int32_t cw = (w->w < w->canvas_w) ? w->w : w->canvas_w;
    int32_t ch = (w->h < w->canvas_h) ? w->h : w->canvas_h;
    int32_t x0 = (ax < cx0) ? cx0 : ax;
    int32_t y0 = (ay < cy0) ? cy0 : ay;
    int32_t x1 = (ax + cw > cx1) ? cx1 : (ax + cw);
    int32_t y1 = (ay + ch > cy1) ? cy1 : (ay + ch);
    if (x0 >= x1 || y0 >= y1) {
        return;
    }
    size_t copy_bytes = (size_t)(x1 - x0) * sizeof(uint32_t);
    for (int32_t py = y0; py < y1; ++py) {
        const uint32_t* src = w->canvas_px + (py - ay) * w->canvas_w + (x0 - ax);
        uint32_t* dst = win->surface + py * win->stride_px + x0;
        memcpy(dst, src, copy_bytes);
    }
}

static void paint_list(ttui_window_t* win, const ttui_widget_t* w, int32_t ax, int32_t ay,
                       int32_t cx0, int32_t cy0, int32_t cx1, int32_t cy1) {
    if (!w->list) return;
    const ttui_list_data_t* ld = w->list;
    bool en = ttui_widget_effective_enabled(win, w);
    uint32_t bg_rgb     = ttui_color(win, TTUI_COLOR_BG);
    uint32_t panel_rgb  = ttui_color(win, TTUI_COLOR_PANEL);
    uint32_t accent_rgb = ttui_color(win, TTUI_COLOR_ACCENT);
    uint32_t border     = rgb_to_argb(ttui_border_color(win));
    uint32_t fg         = rgb_to_argb(ttui_color(win, en ? TTUI_COLOR_FG : TTUI_COLOR_MUTED));
    uint32_t muted      = rgb_to_argb(ttui_color(win, TTUI_COLOR_MUTED));
    uint32_t sel_bg     = rgb_to_argb(ttui_blend_rgb(panel_rgb, accent_rgb, 77u));

    fill_rect(win, ax, ay, w->w, w->h, cx0, cy0, cx1, cy1, rgb_to_argb(panel_rgb));
    draw_rect_outline(win, ax, ay, w->w, w->h, 1, cx0, cy0, cx1, cy1, border);

    int32_t body_w = w->w - 2 - TTUI_SCROLLBAR_W;
    if (body_w < 8) body_w = 8;
    int32_t header_h = (ld->col_count > 0) ? TTUI_LIST_HEADER_H : 0;

    /* Column header */
    if (header_h > 0) {
        fill_rect(win, ax + 1, ay + 1, w->w - 2, header_h, cx0, cy0, cx1, cy1, rgb_to_argb(bg_rgb));
        fill_rect(win, ax + 1, ay + header_h, w->w - 2, 1, cx0, cy0, cx1, cy1, border);
        int32_t col_x = ax + 1;
        for (int32_t c = 0; c < ld->col_count; ++c) {
            int32_t cw = ld->col_widths[c];
            if (cw <= 0 || c == ld->col_count - 1) {
                int32_t rem = (ax + 1 + body_w) - col_x;
                cw = (rem > 0) ? rem : 0;
            }
            int32_t ccx0 = (col_x + 4 > cx0) ? (col_x + 4) : cx0;
            int32_t ccx1 = (col_x + cw - 4 < cx1) ? (col_x + cw - 4) : cx1;
            int32_t ccy0 = (ay + 1 > cy0) ? (ay + 1) : cy0;
            int32_t ccy1 = (ay + header_h < cy1) ? (ay + header_h) : cy1;
            char hdr[72];
            strlcpy(hdr, ld->col_titles[c], sizeof(hdr));
            if (ld->sort_col == c) {
                size_t hl = strlen(hdr);
                if (hl + 2 < sizeof(hdr)) {
                    hdr[hl] = ' ';
                    hdr[hl + 1] = ld->sort_asc ? '^' : 'v';
                    hdr[hl + 2] = '\0';
                }
            }
            draw_text_ellipsis(win, col_x + 6, ay + 1 + (header_h - TTUI_FONT_H) / 2,
                               cw - 10, ccx0, ccy0, ccx1, ccy1, hdr, muted);
            if (c + 1 < ld->col_count) {
                fill_rect(win, col_x + cw - 1, ay + 3, 1, header_h - 6, cx0, cy0, cx1, cy1, border);
            }
            col_x += cw;
        }
    }

    /* Rows */
    int32_t body_y = ay + 1 + header_h;
    int32_t vis = ttui_list_visible_rows(w);
    int32_t cols = (ld->col_count > 0) ? ld->col_count : 1;
    int32_t bcx0 = (ax + 1 > cx0) ? (ax + 1) : cx0;
    int32_t bcy0 = (body_y > cy0) ? body_y : cy0;
    int32_t bcx1 = (ax + 1 + body_w < cx1) ? (ax + 1 + body_w) : cx1;
    int32_t bcy1 = (ay + w->h - 1 < cy1) ? (ay + w->h - 1) : cy1;

    for (int32_t i = 0; i < vis && (ld->scroll_row + i) < ld->row_count; ++i) {
        int32_t row_idx = ld->scroll_row + i;
        int32_t ry = body_y + i * TTUI_LIST_ROW_H;
        if (row_idx == ld->selected) {
            fill_rect(win, ax + 1, ry, body_w, TTUI_LIST_ROW_H, bcx0, bcy0, bcx1, bcy1, sel_bg);
        }
        int32_t col_x = ax + 1;
        for (int32_t c = 0; c < cols; ++c) {
            int32_t cw = (ld->col_count > 0) ? ld->col_widths[c] : body_w;
            if (cw <= 0 || c == cols - 1) {
                int32_t rem = (ax + 1 + body_w) - col_x;
                cw = (rem > 0) ? rem : 0;
            }
            int32_t ccx0 = (col_x + 4 > bcx0) ? (col_x + 4) : bcx0;
            int32_t ccx1 = (col_x + cw - 4 < bcx1) ? (col_x + cw - 4) : bcx1;
            draw_text_ellipsis(win, col_x + 6, ry + (TTUI_LIST_ROW_H - TTUI_FONT_H) / 2,
                               cw - 10, ccx0, bcy0, ccx1, bcy1, ld->rows[row_idx].cells[c], fg);
            col_x += cw;
        }
    }

    /* Scrollbar */
    int32_t sb_x = ax + w->w - TTUI_SCROLLBAR_W - 1;
    int32_t track_y = 0, track_h = 0, thumb_y = 0, thumb_h = 0;
    ttui_list_thumb_rect(win, w, &track_y, &track_h, &thumb_y, &thumb_h);
    fill_rect(win, sb_x, track_y, TTUI_SCROLLBAR_W, track_h, cx0, cy0, cx1, cy1, rgb_to_argb(bg_rgb));
    fill_rounded_rect(win, sb_x + 2, thumb_y, TTUI_SCROLLBAR_W - 4, thumb_h, 3,
                      cx0, cy0, cx1, cy1, muted);

    if (win->focused_id == w->id && en) {
        draw_focus_ring_at(win, ax, ay, w->w, w->h, cx0, cy0, cx1, cy1);
    }
}

static void paint_tabs(ttui_window_t* win, const ttui_widget_t* w, int32_t ax, int32_t ay,
                       int32_t cx0, int32_t cy0, int32_t cx1, int32_t cy1) {
    if (!w->tabs || w->tabs->count <= 0) return;
    uint32_t panel  = rgb_to_argb(ttui_color(win, TTUI_COLOR_PANEL));
    uint32_t border = rgb_to_argb(ttui_border_color(win));
    uint32_t accent = rgb_to_argb(ttui_color(win, TTUI_COLOR_ACCENT));
    uint32_t muted  = rgb_to_argb(ttui_color(win, TTUI_COLOR_MUTED));
    uint32_t bg     = rgb_to_argb(ttui_color(win, TTUI_COLOR_BG));

    /* Tab bar */
    fill_rect(win, ax, ay, w->w, TTUI_TABS_BAR_H, cx0, cy0, cx1, cy1, panel);
    draw_rect_outline(win, ax, ay, w->w, w->h, 1, cx0, cy0, cx1, cy1, border);
    fill_rect(win, ax + 1, ay + TTUI_TABS_BAR_H - 1, w->w - 2, 1, cx0, cy0, cx1, cy1, border);
    fill_rect(win, ax + 1, ay + TTUI_TABS_BAR_H, w->w - 2, w->h - TTUI_TABS_BAR_H - 1,
              cx0, cy0, cx1, cy1, bg);

    int32_t cnt = w->tabs->count;
    for (int32_t i = 0; i < cnt; ++i) {
        int32_t sx0 = ax + 1 + (i * (w->w - 2)) / cnt;
        int32_t sx1 = ax + 1 + ((i + 1) * (w->w - 2)) / cnt;
        int32_t sw = sx1 - sx0;
        bool active = (i == w->value);
        if (active && sw > 4) {
            fill_rounded_rect(win, sx0 + 2, ay + 2, sw - 4, TTUI_TABS_BAR_H - 5, 4,
                              cx0, cy0, cx1, cy1, accent);
        }
        int32_t tw = ttui_measure_utf8_px(w->tabs->labels[i]);
        int32_t tx = sx0 + (sw - tw) / 2;
        if (tx < sx0 + 4) tx = sx0 + 4;
        int32_t ty = ay + (TTUI_TABS_BAR_H - TTUI_FONT_H) / 2;
        int32_t tcx0 = (sx0 + 3 > cx0) ? (sx0 + 3) : cx0;
        int32_t tcx1 = (sx1 - 3 < cx1) ? (sx1 - 3) : cx1;
        ttui_draw_utf8_buf(win->surface, win->stride_px, win->width, win->height,
                           tcx0, cy0, tcx1, cy1, tx, ty, w->tabs->labels[i],
                           active ? 0xFFFFFFFFu : muted);
    }
}

static void paint_scroll(ttui_window_t* win, const ttui_widget_t* w, int32_t ax, int32_t ay,
                         int32_t cx0, int32_t cy0, int32_t cx1, int32_t cy1) {
    uint32_t bg     = rgb_to_argb(ttui_color(win, TTUI_COLOR_BG));
    uint32_t panel  = rgb_to_argb(ttui_color(win, TTUI_COLOR_PANEL));
    uint32_t border = rgb_to_argb(ttui_border_color(win));
    uint32_t muted  = rgb_to_argb(ttui_color(win, TTUI_COLOR_MUTED));

    fill_rect(win, ax, ay, w->w, w->h, cx0, cy0, cx1, cy1, bg);
    draw_rect_outline(win, ax, ay, w->w, w->h, 1, cx0, cy0, cx1, cy1, border);

    int32_t sb_x = ax + w->w - TTUI_SCROLLBAR_W - 1;
    int32_t track_y = 0, track_h = 0, thumb_y = 0, thumb_h = 0;
    ttui_scroll_thumb_rect(win, w, &track_y, &track_h, &thumb_y, &thumb_h);
    fill_rect(win, sb_x, track_y, TTUI_SCROLLBAR_W, track_h, cx0, cy0, cx1, cy1, panel);
    fill_rounded_rect(win, sb_x + 2, thumb_y, TTUI_SCROLLBAR_W - 4, thumb_h, 3,
                      cx0, cy0, cx1, cy1, muted);
}

static void paint_popup_menu(ttui_window_t* win, int32_t rx0, int32_t ry0, int32_t rx1, int32_t ry1) {
    if (!win->popup_menu || !win->popup_menu->active) {
        return;
    }
    const ttui_menu_state_t* m = win->popup_menu;
    uint32_t bg     = rgb_to_argb(ttui_color(win, TTUI_COLOR_BG));
    uint32_t border = rgb_to_argb(ttui_border_color(win));
    uint32_t fg     = rgb_to_argb(ttui_color(win, TTUI_COLOR_FG));
    uint32_t muted  = rgb_to_argb(ttui_color(win, TTUI_COLOR_MUTED));
    uint32_t accent = rgb_to_argb(ttui_color(win, TTUI_COLOR_ACCENT));

    fill_rounded_rect(win, m->x, m->y, m->w, m->h, 6, rx0, ry0, rx1, ry1, bg);
    draw_rounded_outline(win, m->x, m->y, m->w, m->h, 6, rx0, ry0, rx1, ry1, border);

    int32_t y = m->y + 4;
    for (int32_t i = 0; i < m->count; ++i) {
        if (m->sep[i]) {
            fill_rect(win, m->x + 8, y + TTUI_MENU_SEP_H / 2, m->w - 16, 1, rx0, ry0, rx1, ry1, border);
            y += TTUI_MENU_SEP_H;
        } else {
            bool hov = (i == m->hover && !m->disabled[i]);
            if (hov) {
                fill_rounded_rect(win, m->x + 3, y + 1, m->w - 6, TTUI_MENU_ROW_H - 2, 4,
                                  rx0, ry0, rx1, ry1, accent);
            }
            uint32_t col = hov ? 0xFFFFFFFFu : (m->disabled[i] ? muted : fg);
            int32_t icx0 = (m->x + 8 > rx0) ? (m->x + 8) : rx0;
            int32_t icx1 = (m->x + m->w - 8 < rx1) ? (m->x + m->w - 8) : rx1;
            draw_text_ellipsis(win, m->x + 10, y + (TTUI_MENU_ROW_H - TTUI_FONT_H) / 2,
                               m->w - 20, icx0, ry0, icx1, ry1, m->items[i], col);
            y += TTUI_MENU_ROW_H;
        }
    }
}

void ttui_render_window(ttui_window_t* win) {
    if (!win || !win->open || !win->surface || g_ttui_in_callback > 0) {
        return;
    }
    if (!win->full_dirty && !win->dirty_valid) {
        return;
    }

    int32_t rx0, ry0, rx1, ry1;
    if (win->full_dirty) {
        rx0 = 0;
        ry0 = 0;
        rx1 = win->width;
        ry1 = win->height;
    } else {
        rx0 = win->dirty_x0;
        ry0 = win->dirty_y0;
        rx1 = win->dirty_x1;
        ry1 = win->dirty_y1;
        if (rx0 < 0) rx0 = 0;
        if (ry0 < 0) ry0 = 0;
        if (rx1 > win->width) rx1 = win->width;
        if (ry1 > win->height) ry1 = win->height;
    }

    win->full_dirty = false;
    win->dirty_valid = false;

    if (rx0 >= rx1 || ry0 >= ry1) {
        return;
    }

    uint32_t bg = rgb_to_argb(ttui_color(win, TTUI_COLOR_BG));
    fill_rect(win, rx0, ry0, rx1 - rx0, ry1 - ry0, rx0, ry0, rx1, ry1, bg);

    /* Paint by parent nesting depth (0..TTUI_MAX_DEPTH) so containers draw before children */
    for (int depth = 0; depth <= TTUI_MAX_DEPTH; ++depth) {
        for (size_t i = 0; i < win->widget_count; ++i) {
            ttui_widget_t* w = &win->widgets[i];
            if (!ttui_widget_effective_visible(win, w)) {
                continue;
            }
            if (ttui_widget_depth(win, w) != depth) {
                continue;
            }
            int32_t ax = 0, ay = 0, pcx0 = 0, pcy0 = 0, pcx1 = 0, pcy1 = 0;
            ttui_widget_abs_rect(win, w, &ax, &ay, &pcx0, &pcy0, &pcx1, &pcy1);

            int32_t cx0 = (rx0 > pcx0) ? rx0 : pcx0;
            int32_t cy0 = (ry0 > pcy0) ? ry0 : pcy0;
            int32_t cx1 = (rx1 < pcx1) ? rx1 : pcx1;
            int32_t cy1 = (ry1 < pcy1) ? ry1 : pcy1;
            if (cx0 >= cx1 || cy0 >= cy1) {
                continue;
            }

            int32_t wx0 = ax - TTUI_FOCUS_PAD;
            int32_t wy0 = ay - TTUI_FOCUS_PAD;
            int32_t wx1 = ax + w->w + TTUI_FOCUS_PAD;
            int32_t wy1 = ay + w->h + TTUI_FOCUS_PAD;
            if (wx1 <= cx0 || wx0 >= cx1 || wy1 <= cy0 || wy0 >= cy1) {
                continue;
            }

            switch (w->kind) {
                case TTUI_LABEL:       paint_label(win, w, ax, ay, cx0, cy0, cx1, cy1); break;
                case TTUI_BUTTON:      paint_button(win, w, ax, ay, cx0, cy0, cx1, cy1, false); break;
                case TTUI_MENU_BUTTON: paint_button(win, w, ax, ay, cx0, cy0, cx1, cy1, true); break;
                case TTUI_INPUT:       paint_input(win, w, ax, ay, cx0, cy0, cx1, cy1); break;
                case TTUI_CHECKBOX:    paint_checkbox(win, w, ax, ay, cx0, cy0, cx1, cy1); break;
                case TTUI_TEXTBOX:     paint_textbox(win, w, ax, ay, cx0, cy0, cx1, cy1); break;
                case TTUI_PROGRESS:    paint_progress(win, w, ax, ay, cx0, cy0, cx1, cy1); break;
                case TTUI_CANVAS:      paint_canvas(win, w, ax, ay, cx0, cy0, cx1, cy1); break;
                case TTUI_LIST:        paint_list(win, w, ax, ay, cx0, cy0, cx1, cy1); break;
                case TTUI_TABS:        paint_tabs(win, w, ax, ay, cx0, cy0, cx1, cy1); break;
                case TTUI_SCROLL:      paint_scroll(win, w, ax, ay, cx0, cy0, cx1, cy1); break;
                case TTUI_EDITOR:      ttui_editor_paint(win, w, ax, ay, cx0, cy0, cx1, cy1); break;
                default: break;
            }
        }
    }

    paint_popup_menu(win, rx0, ry0, rx1, ry1);

    ttos_rect_t dirty;
    dirty.x = rx0;
    dirty.y = ry0;
    dirty.w = rx1 - rx0;
    dirty.h = ry1 - ry0;
    ttos_win_present(win->handle, &dirty);
}

void ttui_flush_all_dirty(void) {
    if (g_ttui_in_callback > 0) {
        return;
    }
    for (size_t i = 0; i < TTOS_WIN_MAX_PER_PROC; ++i) {
        if (g_ttui_windows[i] && g_ttui_windows[i]->open) {
            ttui_render_window(g_ttui_windows[i]);
        }
    }
}
