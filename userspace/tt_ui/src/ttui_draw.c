/*
 * TTOS 1.0 - TT-UI rendering primitives, widget painters & dirty presentation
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

static void draw_focus_ring(ttui_window_t* win, const ttui_widget_t* w,
                            int32_t cx0, int32_t cy0, int32_t cx1, int32_t cy1) {
    uint32_t accent = rgb_to_argb(ttui_color(win, TTUI_COLOR_ACCENT));
    /* 2-px focus frame in ACCENT with 1-px offset so it is clearly visible on ACCENT buttons too */
    draw_rect_outline(win, w->x - 3, w->y - 3, w->w + 6, w->h + 6, 2, cx0, cy0, cx1, cy1, accent);
}

static void paint_label(ttui_window_t* win, const ttui_widget_t* w,
                        int32_t cx0, int32_t cy0, int32_t cx1, int32_t cy1) {
    uint32_t fg = rgb_to_argb(ttui_color(win, w->enabled ? TTUI_COLOR_FG : TTUI_COLOR_MUTED));
    ttui_draw_utf8_buf(win->surface, win->stride_px, win->width, win->height,
                       cx0, cy0, cx1, cy1, w->x, w->y, w->text, fg);
}

static void paint_button(ttui_window_t* win, const ttui_widget_t* w,
                         int32_t cx0, int32_t cy0, int32_t cx1, int32_t cy1) {
    bool pressed = (win->pressed_id == w->id) && w->enabled;
    uint32_t fill_rgb;
    uint32_t text_rgb;

    if (!w->enabled) {
        fill_rgb = ttui_color(win, TTUI_COLOR_PANEL);
        text_rgb = ttui_color(win, TTUI_COLOR_MUTED);
    } else {
        fill_rgb = ttui_color(win, TTUI_COLOR_ACCENT);
        if (pressed) {
            fill_rgb = ttui_darken_rgb(fill_rgb, 36);
        }
        text_rgb = 0xFFFFFFu;
    }

    fill_rounded_rect(win, w->x, w->y, w->w, w->h, TTUI_BTN_RADIUS,
                      cx0, cy0, cx1, cy1, rgb_to_argb(fill_rgb));
    if (!w->enabled) {
        draw_rounded_outline(win, w->x, w->y, w->w, w->h, TTUI_BTN_RADIUS,
                             cx0, cy0, cx1, cy1, rgb_to_argb(ttui_border_color(win)));
    }

    int32_t tw = ttui_measure_utf8_px(w->text);
    int32_t tx = w->x + (w->w - tw) / 2;
    int32_t ty = w->y + (w->h - TTUI_FONT_H) / 2;
    int32_t icx0 = (w->x + 4 > cx0) ? (w->x + 4) : cx0;
    int32_t icy0 = (w->y > cy0) ? w->y : cy0;
    int32_t icx1 = (w->x + w->w - 4 < cx1) ? (w->x + w->w - 4) : cx1;
    int32_t icy1 = (w->y + w->h < cy1) ? (w->y + w->h) : cy1;

    ttui_draw_utf8_buf(win->surface, win->stride_px, win->width, win->height,
                       icx0, icy0, icx1, icy1, tx, ty, w->text, rgb_to_argb(text_rgb));

    if (win->focused_id == w->id && w->enabled) {
        draw_focus_ring(win, w, cx0, cy0, cx1, cy1);
    }
}

static void paint_input(ttui_window_t* win, const ttui_widget_t* w,
                        int32_t cx0, int32_t cy0, int32_t cx1, int32_t cy1) {
    uint32_t panel  = rgb_to_argb(ttui_color(win, TTUI_COLOR_PANEL));
    uint32_t border = rgb_to_argb(ttui_border_color(win));
    uint32_t fg     = rgb_to_argb(ttui_color(win, w->enabled ? TTUI_COLOR_FG : TTUI_COLOR_MUTED));
    uint32_t muted  = rgb_to_argb(ttui_color(win, TTUI_COLOR_MUTED));

    fill_rect(win, w->x, w->y, w->w, w->h, cx0, cy0, cx1, cy1, panel);
    draw_rect_outline(win, w->x, w->y, w->w, w->h, 1, cx0, cy0, cx1, cy1, border);

    int32_t pad = 6;
    int32_t icx0 = (w->x + pad > cx0) ? (w->x + pad) : cx0;
    int32_t icy0 = (w->y + 2 > cy0) ? (w->y + 2) : cy0;
    int32_t icx1 = (w->x + w->w - pad < cx1) ? (w->x + w->w - pad) : cx1;
    int32_t icy1 = (w->y + w->h - 2 < cy1) ? (w->y + w->h - 2) : cy1;
    int32_t ty = w->y + (w->h - TTUI_FONT_H) / 2;

    if (w->text[0] == '\0') {
        if (w->placeholder[0] != '\0') {
            ttui_draw_utf8_buf(win->surface, win->stride_px, win->width, win->height,
                               icx0, icy0, icx1, icy1, w->x + pad, ty, w->placeholder, muted);
        }
    } else {
        ttui_draw_utf8_buf(win->surface, win->stride_px, win->width, win->height,
                           icx0, icy0, icx1, icy1, w->x + pad - w->scroll_x, ty, w->text, fg);
    }

    if (win->focused_id == w->id && w->enabled) {
        int32_t caret_px = ttui_measure_utf8_prefix_px(w->text, w->cursor);
        int32_t caret_x = w->x + pad + caret_px - w->scroll_x;
        if (caret_x >= w->x + pad && caret_x < w->x + w->w - pad) {
            fill_rect(win, caret_x, w->y + 5, 1, w->h - 10, icx0, icy0, icx1, icy1, fg);
        }
        draw_focus_ring(win, w, cx0, cy0, cx1, cy1);
    }
}

static void paint_checkbox(ttui_window_t* win, const ttui_widget_t* w,
                           int32_t cx0, int32_t cy0, int32_t cx1, int32_t cy1) {
    int32_t bx = w->x;
    int32_t by = w->y + (w->h - 16) / 2;

    if (w->value != 0) {
        uint32_t fill = rgb_to_argb(ttui_color(win, w->enabled ? TTUI_COLOR_ACCENT : TTUI_COLOR_MUTED));
        fill_rounded_rect(win, bx, by, 16, 16, 3, cx0, cy0, cx1, cy1, fill);
        /* Crisp checkmark inside 16x16 box */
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

    uint32_t fg = rgb_to_argb(ttui_color(win, w->enabled ? TTUI_COLOR_FG : TTUI_COLOR_MUTED));
    int32_t tx = w->x + 16 + 8;
    int32_t ty = w->y + (w->h - TTUI_FONT_H) / 2;
    ttui_draw_utf8_buf(win->surface, win->stride_px, win->width, win->height,
                       cx0, cy0, cx1, cy1, tx, ty, w->text, fg);

    if (win->focused_id == w->id && w->enabled) {
        draw_focus_ring(win, w, cx0, cy0, cx1, cy1);
    }
}

/* Iterate wrapped visual lines of a textbox's transcoded ASCII content.
 * Returns total line count. If draw_win != NULL, draws visible lines. */
static int32_t textbox_layout_or_draw(ttui_window_t* draw_win, const ttui_widget_t* w,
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

    uint32_t fg = draw_win ? rgb_to_argb(ttui_color(draw_win, w->enabled ? TTUI_COLOR_FG : TTUI_COLOR_MUTED)) : 0;
    int32_t icx0 = draw_win ? ((w->x + pad_x > cx0) ? (w->x + pad_x) : cx0) : 0;
    int32_t icy0 = draw_win ? ((w->y + pad_y > cy0) ? (w->y + pad_y) : cy0) : 0;
    int32_t icx1 = draw_win ? ((w->x + w->w - TTUI_SCROLLBAR_W - 2 < cx1) ? (w->x + w->w - TTUI_SCROLLBAR_W - 2) : cx1) : 0;
    int32_t icy1 = draw_win ? ((w->y + w->h - pad_y < cy1) ? (w->y + w->h - pad_y) : cy1) : 0;

    int32_t line_idx = 0;
    size_t i = 0;
    while (i < w->tb_len) {
        /* Transcode one logical line up to '\n' into chunks of width `cols` */
        char line_ascii[256];
        int32_t col = 0;
        int32_t py = w->y + pad_y + (line_idx - w->tb_scroll) * TTUI_FONT_H;
        bool visible_line = (draw_win != NULL && line_idx >= w->tb_scroll && line_idx < w->tb_scroll + vis_rows);

        while (i < w->tb_len) {
            uint8_t b = (uint8_t)w->tb_buf[i];
            if (b == '\n') {
                i++;
                break;
            }
            if (b == '\r') {
                i++;
                continue;
            }
            /* Decode one UTF-8 codepoint into 1 or 2 ASCII chars */
            char tmp[2];
            int tmp_n = 1;
            if (b >= 0x20 && b <= 0x7E) {
                tmp[0] = (char)b;
                i++;
            } else if (b == '\t') {
                tmp[0] = ' ';
                i++;
            } else if (b < 0x80) {
                tmp[0] = '?';
                i++;
            } else if ((b & 0xE0) == 0xC0 && i + 1 < w->tb_len && (((uint8_t)w->tb_buf[i + 1] & 0xC0) == 0x80)) {
                uint8_t b2 = (uint8_t)w->tb_buf[i + 1];
                if (b == 0xC3) {
                    switch (b2) {
                        case 0xA4: tmp[0] = 'a'; tmp[1] = 'e'; tmp_n = 2; break;
                        case 0xB6: tmp[0] = 'o'; tmp[1] = 'e'; tmp_n = 2; break;
                        case 0xBC: tmp[0] = 'u'; tmp[1] = 'e'; tmp_n = 2; break;
                        case 0x84: tmp[0] = 'A'; tmp[1] = 'e'; tmp_n = 2; break;
                        case 0x96: tmp[0] = 'O'; tmp[1] = 'e'; tmp_n = 2; break;
                        case 0x9C: tmp[0] = 'U'; tmp[1] = 'e'; tmp_n = 2; break;
                        case 0x9F: tmp[0] = 's'; tmp[1] = 's'; tmp_n = 2; break;
                        default:   tmp[0] = '?'; break;
                    }
                } else {
                    tmp[0] = '?';
                }
                i += 2;
            } else if ((b & 0xF0) == 0xE0 && i + 2 < w->tb_len &&
                       (((uint8_t)w->tb_buf[i + 1] & 0xC0) == 0x80) &&
                       (((uint8_t)w->tb_buf[i + 2] & 0xC0) == 0x80)) {
                tmp[0] = '?';
                i += 3;
            } else if ((b & 0xF8) == 0xF0 && i + 3 < w->tb_len &&
                       (((uint8_t)w->tb_buf[i + 1] & 0xC0) == 0x80) &&
                       (((uint8_t)w->tb_buf[i + 2] & 0xC0) == 0x80) &&
                       (((uint8_t)w->tb_buf[i + 3] & 0xC0) == 0x80)) {
                tmp[0] = '?';
                i += 4;
            } else {
                tmp[0] = '?';
                i++;
            }

            for (int k = 0; k < tmp_n; ++k) {
                if (col >= cols) {
                    if (visible_line) {
                        ttui_draw_ascii_buf(draw_win->surface, draw_win->stride_px,
                                            draw_win->width, draw_win->height,
                                            icx0, icy0, icx1, icy1,
                                            w->x + pad_x, py, line_ascii, (size_t)col, fg);
                    }
                    line_idx++;
                    col = 0;
                    py = w->y + pad_y + (line_idx - w->tb_scroll) * TTUI_FONT_H;
                    visible_line = (draw_win != NULL && line_idx >= w->tb_scroll && line_idx < w->tb_scroll + vis_rows);
                }
                if (visible_line && col < (int32_t)sizeof(line_ascii)) {
                    line_ascii[col] = tmp[k];
                }
                col++;
            }
        }

        if (visible_line && col > 0) {
            int32_t draw_n = (col < (int32_t)sizeof(line_ascii)) ? col : (int32_t)sizeof(line_ascii);
            ttui_draw_ascii_buf(draw_win->surface, draw_win->stride_px,
                                draw_win->width, draw_win->height,
                                icx0, icy0, icx1, icy1,
                                w->x + pad_x, py, line_ascii, (size_t)draw_n, fg);
        }
        line_idx++;
    }

    return line_idx;
}

int32_t ttui_textbox_layout_info(const ttui_widget_t* w, int32_t* out_vis_rows,
                                 int32_t* out_cols, int32_t* out_total_lines) {
    int32_t vis_rows = 1;
    int32_t cols = 1;
    int32_t total = textbox_layout_or_draw(NULL, w, 0, 0, 0, 0, &vis_rows, &cols);
    if (out_vis_rows) *out_vis_rows = vis_rows;
    if (out_cols) *out_cols = cols;
    if (out_total_lines) *out_total_lines = total;
    return total;
}

void ttui_textbox_thumb_rect(const ttui_widget_t* w, int32_t* out_track_y,
                             int32_t* out_track_h, int32_t* out_thumb_y,
                             int32_t* out_thumb_h) {
    int32_t vis_rows = 1;
    int32_t total = 0;
    ttui_textbox_layout_info(w, &vis_rows, NULL, &total);

    int32_t track_y = w->y + 2;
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

static void paint_textbox(ttui_window_t* win, ttui_widget_t* w,
                          int32_t cx0, int32_t cy0, int32_t cx1, int32_t cy1) {
    uint32_t panel  = rgb_to_argb(ttui_color(win, TTUI_COLOR_PANEL));
    uint32_t border = rgb_to_argb(ttui_border_color(win));
    uint32_t bg     = rgb_to_argb(ttui_color(win, TTUI_COLOR_BG));
    uint32_t muted  = rgb_to_argb(ttui_color(win, TTUI_COLOR_MUTED));

    fill_rect(win, w->x, w->y, w->w, w->h, cx0, cy0, cx1, cy1, panel);
    draw_rect_outline(win, w->x, w->y, w->w, w->h, 1, cx0, cy0, cx1, cy1, border);

    int32_t vis_rows = 1;
    int32_t total = textbox_layout_or_draw(win, w, cx0, cy0, cx1, cy1, &vis_rows, NULL);
    w->tb_total_lines = total;

    /* Draw scrollbar on right edge */
    int32_t sb_x = w->x + w->w - TTUI_SCROLLBAR_W - 1;
    int32_t track_y = 0, track_h = 0, thumb_y = 0, thumb_h = 0;
    ttui_textbox_thumb_rect(w, &track_y, &track_h, &thumb_y, &thumb_h);
    fill_rect(win, sb_x, track_y, TTUI_SCROLLBAR_W, track_h, cx0, cy0, cx1, cy1, bg);
    fill_rounded_rect(win, sb_x + 2, thumb_y, TTUI_SCROLLBAR_W - 4, thumb_h, 3,
                      cx0, cy0, cx1, cy1, muted);
}

static void paint_progress(ttui_window_t* win, const ttui_widget_t* w,
                           int32_t cx0, int32_t cy0, int32_t cx1, int32_t cy1) {
    uint32_t panel  = rgb_to_argb(ttui_color(win, TTUI_COLOR_PANEL));
    uint32_t border = rgb_to_argb(ttui_border_color(win));
    uint32_t fill   = rgb_to_argb(ttui_color(win, w->enabled ? TTUI_COLOR_ACCENT : TTUI_COLOR_MUTED));

    fill_rounded_rect(win, w->x, w->y, w->w, w->h, 4, cx0, cy0, cx1, cy1, panel);
    if (w->value > 0) {
        int32_t fw = (w->w * w->value) / 100;
        if (fw > 0) {
            fill_rounded_rect(win, w->x, w->y, fw, w->h, 4, cx0, cy0, cx1, cy1, fill);
        }
    }
    draw_rounded_outline(win, w->x, w->y, w->w, w->h, 4, cx0, cy0, cx1, cy1, border);
}

static void paint_canvas(ttui_window_t* win, const ttui_widget_t* w,
                         int32_t cx0, int32_t cy0, int32_t cx1, int32_t cy1) {
    if (!w->canvas_px) {
        return;
    }
    int32_t x0 = (w->x < cx0) ? cx0 : w->x;
    int32_t y0 = (w->y < cy0) ? cy0 : w->y;
    int32_t x1 = (w->x + w->w > cx1) ? cx1 : (w->x + w->w);
    int32_t y1 = (w->y + w->h > cy1) ? cy1 : (w->y + w->h);
    if (x0 >= x1 || y0 >= y1) {
        return;
    }
    size_t copy_bytes = (size_t)(x1 - x0) * sizeof(uint32_t);
    for (int32_t py = y0; py < y1; ++py) {
        const uint32_t* src = w->canvas_px + (py - w->y) * w->w + (x0 - w->x);
        uint32_t* dst = win->surface + py * win->stride_px + x0;
        memcpy(dst, src, copy_bytes);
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

    /* Clear dirty area with BG first */
    uint32_t bg = rgb_to_argb(ttui_color(win, TTUI_COLOR_BG));
    fill_rect(win, rx0, ry0, rx1 - rx0, ry1 - ry0, rx0, ry0, rx1, ry1, bg);

    /* Paint every visible widget intersecting the dirty rect in creation order */
    for (size_t i = 0; i < win->widget_count; ++i) {
        ttui_widget_t* w = &win->widgets[i];
        if (!w->visible) {
            continue;
        }
        int32_t wx0 = w->x - TTUI_FOCUS_PAD;
        int32_t wy0 = w->y - TTUI_FOCUS_PAD;
        int32_t wx1 = w->x + w->w + TTUI_FOCUS_PAD;
        int32_t wy1 = w->y + w->h + TTUI_FOCUS_PAD;
        if (wx1 <= rx0 || wx0 >= rx1 || wy1 <= ry0 || wy0 >= ry1) {
            continue;
        }

        switch (w->kind) {
            case TTUI_LABEL:    paint_label(win, w, rx0, ry0, rx1, ry1); break;
            case TTUI_BUTTON:   paint_button(win, w, rx0, ry0, rx1, ry1); break;
            case TTUI_INPUT:    paint_input(win, w, rx0, ry0, rx1, ry1); break;
            case TTUI_CHECKBOX: paint_checkbox(win, w, rx0, ry0, rx1, ry1); break;
            case TTUI_TEXTBOX:  paint_textbox(win, w, rx0, ry0, rx1, ry1); break;
            case TTUI_PROGRESS: paint_progress(win, w, rx0, ry0, rx1, ry1); break;
            case TTUI_CANVAS:   paint_canvas(win, w, rx0, ry0, rx1, ry1); break;
            default: break;
        }
    }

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
