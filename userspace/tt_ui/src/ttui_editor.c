/*
 * TTOS 1.0 - TT-UI multi-line code & text editor widget (spec rev 10 §7.26)
 */
#include "ttui_internal.h"
#include <stdio.h>

static inline uint32_t ed_rgb_to_argb(uint32_t rgb) {
    return 0xFF000000u | (rgb & 0x00FFFFFFu);
}

static bool ed_flags_valid(uint32_t flags) {
    if ((flags & ~(TTUI_ED_READONLY | TTUI_ED_WRAP | TTUI_ED_NO_GUTTER)) != 0u) {
        return false;
    }
    if ((flags & TTUI_ED_WRAP) != 0u && (flags & TTUI_ED_READONLY) == 0u) {
        return false;
    }
    return true;
}

static bool ed_is_word_byte(uint8_t c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9') || c == '_' || c >= 0x80u;
}

static void ed_invoke_change(ttui_window_t* win, ttui_widget_t* w) {
    if (!win || !w || !w->on_event) {
        return;
    }
    ttui_event_fn fn = w->on_event;
    void* user = w->user;
    ttui_id_t id = w->id;
    g_ttui_in_callback++;
    fn(win, id, user);
    g_ttui_in_callback--;
    ttui_finalize_deferred();
}

static void ed_line_bounds(const ttui_editor_data_t* ed, int32_t line, size_t* out_s, size_t* out_e) {
    if (!ed || ed->line_count <= 0) {
        *out_s = 0;
        *out_e = 0;
        return;
    }
    if (line < 0) line = 0;
    if (line >= ed->line_count) line = ed->line_count - 1;
    size_t ls = ed->line_starts[line];
    size_t le = (line + 1 < ed->line_count) ? (ed->line_starts[line + 1] - 1) : ed->len;
    if (le < ls) le = ls;
    *out_s = ls;
    *out_e = le;
}

static bool ed_rebuild_lines(ttui_editor_data_t* ed) {
    if (!ed || !ed->buf) {
        return false;
    }
    int32_t count = 1;
    for (size_t i = 0; i < ed->len; ++i) {
        if (ed->buf[i] == '\n') {
            count++;
        }
    }
    if (count > ed->line_cap) {
        int32_t ncap = ed->line_cap > 0 ? ed->line_cap : 64;
        while (ncap < count) {
            ncap *= 2;
        }
        size_t* nl = (size_t*)realloc(ed->line_starts, (size_t)ncap * sizeof(size_t));
        if (!nl) {
            return false;
        }
        ed->line_starts = nl;
        ed->line_cap = ncap;
    }
    int32_t idx = 0;
    ed->line_starts[idx++] = 0;
    for (size_t i = 0; i < ed->len; ++i) {
        if (ed->buf[i] == '\n') {
            ed->line_starts[idx++] = i + 1;
        }
    }
    ed->line_count = idx;
    ed->vrows_dirty = true;
    return true;
}

static int32_t ed_gutter_width(const ttui_editor_data_t* ed) {
    if (!ed || (ed->flags & TTUI_ED_NO_GUTTER) != 0u) {
        return 0;
    }
    int32_t digits = 1;
    int32_t n = ed->line_count;
    while (n >= 10) {
        n /= 10;
        digits++;
    }
    return digits * TTUI_FONT_W + 12;
}

static void ed_metrics(const ttui_widget_t* w, int32_t* out_gutter_w,
                       int32_t* out_vis_rows, int32_t* out_vis_cols) {
    int32_t gw = (w && w->editor) ? ed_gutter_width(w->editor) : 0;
    int32_t text_w = w->w - 2 - gw - TTUI_SCROLLBAR_W - TTUI_ED_PAD * 2;
    int32_t cols = text_w / TTUI_FONT_W;
    if (cols < 1) cols = 1;
    int32_t inner_h = w->h - 2 - TTUI_ED_PAD * 2;
    int32_t rows = inner_h / TTUI_ED_LINE_H;
    if (rows < 1) rows = 1;
    if (out_gutter_w) *out_gutter_w = gw;
    if (out_vis_rows) *out_vis_rows = rows;
    if (out_vis_cols) *out_vis_cols = cols;
}

static bool ed_push_vrow(ttui_editor_data_t* ed, int32_t line, size_t s, size_t e) {
    if (ed->vrow_count >= ed->vrow_cap) {
        int32_t ncap = ed->vrow_cap > 0 ? ed->vrow_cap * 2 : 128;
        ttui_ed_vrow_t* nv = (ttui_ed_vrow_t*)realloc(ed->vrows, (size_t)ncap * sizeof(ttui_ed_vrow_t));
        if (!nv) {
            return false;
        }
        ed->vrows = nv;
        ed->vrow_cap = ncap;
    }
    ed->vrows[ed->vrow_count].line  = line;
    ed->vrows[ed->vrow_count].start = (uint32_t)s;
    ed->vrows[ed->vrow_count].end   = (uint32_t)e;
    ed->vrow_count++;
    return true;
}

static void ed_ensure_vrows(const ttui_widget_t* w) {
    ttui_editor_data_t* ed = w ? w->editor : NULL;
    if (!ed || (ed->flags & TTUI_ED_WRAP) == 0u) {
        return;
    }
    int32_t cols = 1;
    ed_metrics(w, NULL, NULL, &cols);
    if (!ed->vrows_dirty && ed->vrow_cols == cols && ed->vrows != NULL) {
        return;
    }
    ed->vrow_count = 0;
    ed->vrow_cols = cols;
    ed->vrows_dirty = false;

    for (int32_t l = 0; l < ed->line_count; ++l) {
        size_t ls = 0, le = 0;
        ed_line_bounds(ed, l, &ls, &le);
        if (ls == le) {
            if (!ed_push_vrow(ed, l, ls, ls)) break;
            continue;
        }
        size_t pos = ls;
        while (pos < le) {
            size_t scan = pos;
            int32_t c = 0;
            size_t last_space_end = 0;
            while (scan < le && c < cols) {
                size_t next = ttui_utf8_next_char(ed->buf, le, scan);
                if (ed->buf[scan] == ' ' || ed->buf[scan] == '\t') {
                    last_space_end = next;
                }
                scan = next;
                c++;
            }
            if (scan >= le) {
                if (!ed_push_vrow(ed, l, pos, le)) return;
                break;
            }
            size_t brk = (last_space_end > pos) ? last_space_end : scan;
            if (brk <= pos) brk = ttui_utf8_next_char(ed->buf, le, pos);
            if (!ed_push_vrow(ed, l, pos, brk)) return;
            pos = brk;
        }
    }
    if (ed->vrow_count == 0) {
        (void)ed_push_vrow(ed, 0, 0, 0);
    }
}

static int32_t ed_total_rows(const ttui_widget_t* w) {
    if (!w || !w->editor) return 1;
    if ((w->editor->flags & TTUI_ED_WRAP) != 0u) {
        ed_ensure_vrows(w);
        return w->editor->vrow_count > 0 ? w->editor->vrow_count : 1;
    }
    return w->editor->line_count > 0 ? w->editor->line_count : 1;
}

static void ed_clamp_scroll(const ttui_widget_t* w) {
    ttui_editor_data_t* ed = w ? w->editor : NULL;
    if (!ed) return;
    int32_t vis_rows = 1;
    ed_metrics(w, NULL, &vis_rows, NULL);
    int32_t total = ed_total_rows(w);
    int32_t max_y = (total > vis_rows) ? (total - vis_rows) : 0;
    if (ed->scroll_y > max_y) ed->scroll_y = max_y;
    if (ed->scroll_y < 0) ed->scroll_y = 0;
    if ((ed->flags & TTUI_ED_WRAP) != 0u) {
        ed->scroll_x = 0;
    } else if (ed->scroll_x < 0) {
        ed->scroll_x = 0;
    }
}

static size_t ed_line_col_to_offset(const ttui_editor_data_t* ed, int32_t line, int32_t col, int32_t* out_actual_col) {
    size_t ls = 0, le = 0;
    ed_line_bounds(ed, line, &ls, &le);
    if (col < 0) col = 0;
    size_t pos = ls;
    int32_t c = 0;
    while (pos < le && c < col) {
        pos = ttui_utf8_next_char(ed->buf, le, pos);
        c++;
    }
    if (out_actual_col) *out_actual_col = c;
    return pos;
}

void ttui_editor_sync_from_offset(ttui_widget_t* w) {
    if (!w || !w->editor) return;
    ttui_editor_data_t* ed = w->editor;
    if (w->cursor > ed->len) {
        w->cursor = ed->len;
    }
    w->cursor = ttui_utf8_snap_boundary(ed->buf, ed->len, w->cursor);

    /* Binary search logical line */
    int32_t lo = 0;
    int32_t hi = ed->line_count - 1;
    while (lo < hi) {
        int32_t mid = lo + (hi - lo + 1) / 2;
        if (ed->line_starts[mid] <= w->cursor) {
            lo = mid;
        } else {
            hi = mid - 1;
        }
    }
    ed->cursor_line = lo;

    size_t ls = 0, le = 0;
    ed_line_bounds(ed, lo, &ls, &le);
    size_t target = (w->cursor > le) ? le : w->cursor;
    int32_t col = 0;
    size_t pos = ls;
    while (pos < target) {
        pos = ttui_utf8_next_char(ed->buf, le, pos);
        col++;
    }
    ed->cursor_col = col;
}

static void ed_ensure_cursor_visible(ttui_widget_t* w) {
    ttui_editor_data_t* ed = w ? w->editor : NULL;
    if (!ed) return;
    int32_t vis_rows = 1, vis_cols = 1;
    ed_metrics(w, NULL, &vis_rows, &vis_cols);

    if ((ed->flags & TTUI_ED_WRAP) != 0u) {
        ed_ensure_vrows(w);
        int32_t cur_vr = 0;
        for (int32_t i = 0; i < ed->vrow_count; ++i) {
            if (ed->vrows[i].line == ed->cursor_line) {
                cur_vr = i;
                if (w->cursor >= ed->vrows[i].start && w->cursor <= ed->vrows[i].end) {
                    break;
                }
            }
        }
        if (cur_vr < ed->scroll_y) ed->scroll_y = cur_vr;
        if (cur_vr >= ed->scroll_y + vis_rows) ed->scroll_y = cur_vr - vis_rows + 1;
        ed->scroll_x = 0;
    } else {
        if (ed->cursor_line < ed->scroll_y) {
            ed->scroll_y = ed->cursor_line;
        } else if (ed->cursor_line >= ed->scroll_y + vis_rows) {
            ed->scroll_y = ed->cursor_line - vis_rows + 1;
        }
        if (ed->cursor_col < ed->scroll_x) {
            ed->scroll_x = ed->cursor_col;
        } else if (ed->cursor_col >= ed->scroll_x + vis_cols) {
            ed->scroll_x = ed->cursor_col - vis_cols + 1;
        }
    }
    ed_clamp_scroll(w);
}

void ttui_editor_free(ttui_editor_data_t* ed) {
    if (!ed) return;
    free(ed->buf);
    free(ed->line_starts);
    free(ed->vrows);
    free(ed);
}

void ttui_editor_on_resize(ttui_widget_t* w) {
    if (!w || !w->editor) return;
    w->editor->vrows_dirty = true;
    ed_clamp_scroll(w);
}

/* ---- Highlight colour mapping (spec rev 10 §7.26 no. 7) ----------------- */

static uint32_t ed_hl_color(const ttui_window_t* win, uint8_t cls) {
    bool dark = win && win->is_dark;
    switch (cls) {
        case TTUI_HL_KEYWORD: return dark ? 0xFFC792EAu : 0xFF7C3AEDu;
        case TTUI_HL_STRING:  return dark ? 0xFFA5E844u : 0xFF15803Du;
        case TTUI_HL_COMMENT: return ed_rgb_to_argb(ttui_color(win, TTUI_COLOR_MUTED));
        case TTUI_HL_NUMBER:  return dark ? 0xFFF78C6Cu : 0xFFB45309u;
        case TTUI_HL_PREPROC: return dark ? 0xFF82AAFFu : ed_rgb_to_argb(ttui_color(win, TTUI_COLOR_ACCENT));
        case TTUI_HL_ACCENT:  return ed_rgb_to_argb(ttui_color(win, TTUI_COLOR_ACCENT));
        case TTUI_HL_TEXT:
        default:              return ed_rgb_to_argb(ttui_color(win, TTUI_COLOR_FG));
    }
}

/* ---- Drawing primitives (local minimal helpers matching ttui_draw.c) ---- */

static void ed_fill_rect(ttui_window_t* win, int32_t x, int32_t y, int32_t w, int32_t h,
                         int32_t cx0, int32_t cy0, int32_t cx1, int32_t cy1, uint32_t argb) {
    int32_t x0 = (x < cx0) ? cx0 : x;
    int32_t y0 = (y < cy0) ? cy0 : y;
    int32_t x1 = (x + w > cx1) ? cx1 : (x + w);
    int32_t y1 = (y + h > cy1) ? cy1 : (y + h);
    if (x0 >= x1 || y0 >= y1) return;
    for (int32_t py = y0; py < y1; ++py) {
        uint32_t* row = win->surface + py * win->stride_px;
        for (int32_t px = x0; px < x1; ++px) {
            row[px] = argb;
        }
    }
}

static void ed_draw_outline(ttui_window_t* win, int32_t x, int32_t y, int32_t w, int32_t h,
                            int32_t thick, int32_t cx0, int32_t cy0, int32_t cx1, int32_t cy1,
                            uint32_t argb) {
    if (w <= 0 || h <= 0 || thick <= 0) return;
    ed_fill_rect(win, x, y, w, thick, cx0, cy0, cx1, cy1, argb);
    ed_fill_rect(win, x, y + h - thick, w, thick, cx0, cy0, cx1, cy1, argb);
    ed_fill_rect(win, x, y, thick, h, cx0, cy0, cx1, cy1, argb);
    ed_fill_rect(win, x + w - thick, y, thick, h, cx0, cy0, cx1, cy1, argb);
}

void ttui_editor_thumb_rect(const ttui_window_t* win, const ttui_widget_t* w,
                            int32_t* out_track_y, int32_t* out_track_h,
                            int32_t* out_thumb_y, int32_t* out_thumb_h) {
    int32_t ax = 0, ay = 0;
    ttui_widget_abs_rect(win, w, &ax, &ay, NULL, NULL, NULL, NULL);
    int32_t track_y = ay + 1;
    int32_t track_h = w->h - 2;
    if (track_h < 1) track_h = 1;

    int32_t vis_rows = 1;
    ed_metrics(w, NULL, &vis_rows, NULL);
    int32_t total = ed_total_rows(w);
    int32_t thumb_h = track_h;
    int32_t thumb_y = track_y;
    if (total > vis_rows && w->editor) {
        thumb_h = (track_h * vis_rows) / total;
        if (thumb_h < 20) thumb_h = 20;
        if (thumb_h > track_h) thumb_h = track_h;
        int32_t max_scroll = total - vis_rows;
        int32_t travel = track_h - thumb_h;
        int32_t sc = w->editor->scroll_y;
        if (sc < 0) sc = 0;
        if (sc > max_scroll) sc = max_scroll;
        thumb_y = track_y + (max_scroll > 0 ? (travel * sc) / max_scroll : 0);
    }
    if (out_track_y) *out_track_y = track_y;
    if (out_track_h) *out_track_h = track_h;
    if (out_thumb_y) *out_thumb_y = thumb_y;
    if (out_thumb_h) *out_thumb_h = thumb_h;
}

void ttui_editor_scroll_to_thumb_y(ttui_window_t* win, ttui_widget_t* w, int32_t desired_thumb_y) {
    if (!win || !w || !w->editor) return;
    int32_t vis_rows = 1;
    ed_metrics(w, NULL, &vis_rows, NULL);
    int32_t total = ed_total_rows(w);
    if (total <= vis_rows) {
        if (w->editor->scroll_y != 0) {
            w->editor->scroll_y = 0;
            ttui_mark_widget_dirty(win, w);
        }
        return;
    }
    int32_t track_y = 0, track_h = 0, thumb_y = 0, thumb_h = 0;
    ttui_editor_thumb_rect(win, w, &track_y, &track_h, &thumb_y, &thumb_h);
    int32_t travel = track_h - thumb_h;
    int32_t max_scroll = total - vis_rows;
    int32_t ns = 0;
    if (travel > 0) {
        int32_t rel = desired_thumb_y - track_y;
        if (rel < 0) rel = 0;
        if (rel > travel) rel = travel;
        ns = (rel * max_scroll + travel / 2) / travel;
    }
    if (ns < 0) ns = 0;
    if (ns > max_scroll) ns = max_scroll;
    if (ns != w->editor->scroll_y) {
        w->editor->scroll_y = ns;
        ttui_mark_widget_dirty(win, w);
    }
}

void ttui_editor_paint(ttui_window_t* win, const ttui_widget_t* w,
                       int32_t ax, int32_t ay,
                       int32_t cx0, int32_t cy0, int32_t cx1, int32_t cy1) {
    if (!win || !w || !w->editor) return;
    ttui_editor_data_t* ed = w->editor;
    bool en = ttui_widget_effective_enabled(win, w);
    bool wrapped = (ed->flags & TTUI_ED_WRAP) != 0u;
    if (wrapped) {
        ed_ensure_vrows(w);
    }
    ed_clamp_scroll(w);

    uint32_t bg_rgb     = ttui_color(win, TTUI_COLOR_BG);
    uint32_t panel_rgb  = ttui_color(win, TTUI_COLOR_PANEL);
    uint32_t accent_rgb = ttui_color(win, TTUI_COLOR_ACCENT);
    uint32_t panel  = ed_rgb_to_argb(panel_rgb);
    uint32_t bg     = ed_rgb_to_argb(bg_rgb);
    uint32_t border = ed_rgb_to_argb(ttui_border_color(win));
    uint32_t fg     = ed_rgb_to_argb(ttui_color(win, en ? TTUI_COLOR_FG : TTUI_COLOR_MUTED));
    uint32_t muted  = ed_rgb_to_argb(ttui_color(win, TTUI_COLOR_MUTED));
    uint32_t accent = ed_rgb_to_argb(accent_rgb);
    uint32_t cur_bg = ed_rgb_to_argb(ttui_blend_rgb(panel_rgb, accent_rgb, 20u));  /* ~8% */
    uint32_t sel_bg = ed_rgb_to_argb(ttui_blend_rgb(panel_rgb, accent_rgb, 77u));  /* ~30% */

    ed_fill_rect(win, ax, ay, w->w, w->h, cx0, cy0, cx1, cy1, panel);
    ed_draw_outline(win, ax, ay, w->w, w->h, 1, cx0, cy0, cx1, cy1, border);

    int32_t gw = 0, vis_rows = 1, vis_cols = 1;
    ed_metrics(w, &gw, &vis_rows, &vis_cols);
    int32_t total = ed_total_rows(w);

    int32_t sb_x = ax + w->w - TTUI_SCROLLBAR_W - 1;
    if (gw > 0) {
        ed_fill_rect(win, ax + 1, ay + 1, gw, w->h - 2, cx0, cy0, cx1, cy1, bg);
        ed_fill_rect(win, ax + 1 + gw - 1, ay + 1, 1, w->h - 2, cx0, cy0, cx1, cy1, border);
    }

    int32_t tx0 = ax + 1 + gw + TTUI_ED_PAD;
    int32_t ty0 = ay + 1 + TTUI_ED_PAD;
    int32_t tcx0 = (ax + 1 + gw > cx0) ? (ax + 1 + gw) : cx0;
    int32_t tcy0 = (ay + 1 > cy0) ? (ay + 1) : cy0;
    int32_t tcx1 = (sb_x < cx1) ? sb_x : cx1;
    int32_t tcy1 = (ay + w->h - 1 < cy1) ? (ay + w->h - 1) : cy1;

    int32_t gcx0 = (ax + 1 > cx0) ? (ax + 1) : cx0;
    int32_t gcx1 = (ax + 1 + gw - 1 < cx1) ? (ax + 1 + gw - 1) : cx1;

    size_t sel_s = 0, sel_e = 0;
    ttui_sel_ordered(w, &sel_s, &sel_e);
    bool has_sel = (sel_s < sel_e);

    uint8_t classes[1024];
    int32_t last_hl_line = -1;
    size_t  last_hl_ls = 0;
    size_t  last_hl_len = 0;

    int32_t draw_rows = vis_rows + 1;
    for (int32_t r = 0; r < draw_rows; ++r) {
        int32_t row_idx = ed->scroll_y + r;
        if (row_idx >= total) break;
        int32_t ry = ty0 + r * TTUI_ED_LINE_H;
        if (ry >= tcy1) break;

        int32_t l = row_idx;
        size_t seg_s = 0, seg_e = 0;
        if (wrapped) {
            l = ed->vrows[row_idx].line;
            seg_s = ed->vrows[row_idx].start;
            seg_e = ed->vrows[row_idx].end;
        } else {
            ed_line_bounds(ed, l, &seg_s, &seg_e);
        }

        /* Current line highlight */
        if (l == ed->cursor_line && (ed->flags & TTUI_ED_READONLY) == 0u) {
            ed_fill_rect(win, ax + 1 + gw, ry, sb_x - (ax + 1 + gw), TTUI_ED_LINE_H,
                         tcx0, tcy0, tcx1, tcy1, cur_bg);
        } else if (l == ed->cursor_line && win->focused_id == w->id) {
            ed_fill_rect(win, ax + 1 + gw, ry, sb_x - (ax + 1 + gw), TTUI_ED_LINE_H,
                         tcx0, tcy0, tcx1, tcy1, cur_bg);
        }

        /* Gutter line number */
        if (gw > 0 && (!wrapped || seg_s == ed->line_starts[l])) {
            char num[16];
            snprintf(num, sizeof(num), "%d", l + 1);
            int32_t nw = ttui_measure_utf8_px(num);
            int32_t nx = ax + 1 + gw - 7 - nw;
            uint32_t ncol = (l == ed->cursor_line) ? fg : muted;
            ttui_draw_utf8_buf(win->surface, win->stride_px, win->width, win->height,
                               gcx0, tcy0, gcx1, tcy1, nx, ry + 1, num, ncol);
        }

        /* Highlight logical line (once per logical line) */
        if (l != last_hl_line) {
            size_t ls = 0, le = 0;
            ed_line_bounds(ed, l, &ls, &le);
            size_t llen = le - ls;
            size_t hlen = (llen > sizeof(classes)) ? sizeof(classes) : llen;
            if (hlen > 0) {
                memset(classes, TTUI_HL_TEXT, hlen);
            }
            if (ed->hl_fn != NULL) {
                ed->hl_fn(ed->buf + ls, hlen, classes, ed->hl_user);
            } else if (ed->lang != TTUI_LANG_NONE && hlen > 0) {
                ttui_highlight_line(ed->lang, ed->buf + ls, hlen, classes);
            }
            last_hl_line = l;
            last_hl_ls = ls;
            last_hl_len = hlen;
        }

        /* Render glyphs in segment */
        size_t pos = seg_s;
        int32_t col = 0;
        int32_t caret_x = -1;
        bool draw_caret = (win->focused_id == w->id && en && (ed->flags & TTUI_ED_READONLY) == 0u &&
                           l == ed->cursor_line);
        if (draw_caret && w->cursor == seg_s) {
            caret_x = tx0 + (col - ed->scroll_x) * TTUI_FONT_W;
        }

        while (pos < seg_e) {
            size_t char_off = pos;
            uint32_t cp = 0;
            bool trunc = false;
            size_t step = ttui_utf8_decode_next((const uint8_t*)(ed->buf + pos), seg_e - pos, &cp, &trunc);
            if (step == 0) break;
            pos += step;

            int32_t px = tx0 + (col - ed->scroll_x) * TTUI_FONT_W;
            if (px + TTUI_FONT_W > tcx0 && px < tcx1) {
                if (has_sel && char_off >= sel_s && char_off < sel_e) {
                    ed_fill_rect(win, px, ry, TTUI_FONT_W, TTUI_ED_LINE_H,
                                 tcx0, tcy0, tcx1, tcy1, sel_bg);
                }
                uint8_t cls = TTUI_HL_TEXT;
                size_t rel = char_off - last_hl_ls;
                if (rel < last_hl_len) {
                    cls = classes[rel];
                }
                uint32_t col_argb = en ? ed_hl_color(win, cls) : muted;
                if (cp == '\t') cp = ' ';
                if (cp >= 0x20u) {
                    ttui_draw_cp_buf(win->surface, win->stride_px, win->width, win->height,
                                     tcx0, tcy0, tcx1, tcy1, px, ry + 1, cp, col_argb);
                }
            }
            col++;
            if (draw_caret && w->cursor == pos) {
                caret_x = tx0 + (col - ed->scroll_x) * TTUI_FONT_W;
            }
        }

        /* Draw 2-px cursor bar */
        if (caret_x >= 0 && caret_x < tcx1) {
            ed_fill_rect(win, caret_x, ry + 1, 2, TTUI_FONT_H, tcx0, tcy0, tcx1, tcy1, fg);
        }
    }

    /* Scrollbar (12 px) */
    int32_t track_y = 0, track_h = 0, thumb_y = 0, thumb_h = 0;
    ttui_editor_thumb_rect(win, w, &track_y, &track_h, &thumb_y, &thumb_h);
    ed_fill_rect(win, sb_x, track_y, TTUI_SCROLLBAR_W, track_h, cx0, cy0, cx1, cy1, bg);
    ed_fill_rect(win, sb_x + 2, thumb_y, TTUI_SCROLLBAR_W - 4, thumb_h, cx0, cy0, cx1, cy1, muted);

    if (win->focused_id == w->id && en) {
        ed_draw_outline(win, ax - 3, ay - 3, w->w + 6, w->h + 6, 2, cx0, cy0, cx1, cy1, accent);
    }
}

/* ---- Hit testing -------------------------------------------------------- */

static size_t ed_hit_offset(const ttui_window_t* win, const ttui_widget_t* w,
                            int32_t abs_x, int32_t abs_y) {
    if (!win || !w || !w->editor) return 0;
    ttui_editor_data_t* ed = w->editor;
    bool wrapped = (ed->flags & TTUI_ED_WRAP) != 0u;
    if (wrapped) {
        ed_ensure_vrows(w);
    }
    int32_t ax = 0, ay = 0;
    ttui_widget_abs_rect(win, w, &ax, &ay, NULL, NULL, NULL, NULL);
    int32_t gw = ed_gutter_width(ed);
    int32_t tx0 = ax + 1 + gw + TTUI_ED_PAD;
    int32_t ty0 = ay + 1 + TTUI_ED_PAD;

    int32_t row_off = (abs_y - ty0) / TTUI_ED_LINE_H;
    if (abs_y < ty0) row_off = 0;
    int32_t row_idx = ed->scroll_y + row_off;
    int32_t total = ed_total_rows(w);
    if (row_idx < 0) row_idx = 0;
    if (row_idx >= total) row_idx = total - 1;

    size_t seg_s = 0, seg_e = 0;
    if (wrapped) {
        seg_s = ed->vrows[row_idx].start;
        seg_e = ed->vrows[row_idx].end;
    } else {
        ed_line_bounds(ed, row_idx, &seg_s, &seg_e);
    }

    int32_t rel_px = abs_x - tx0;
    int32_t target_col = ed->scroll_x + (rel_px + TTUI_FONT_W / 2) / TTUI_FONT_W;
    if (rel_px < 0) target_col = ed->scroll_x;
    if (target_col < 0) target_col = 0;

    size_t pos = seg_s;
    int32_t col = 0;
    while (pos < seg_e && col < target_col) {
        pos = ttui_utf8_next_char(ed->buf, seg_e, pos);
        col++;
    }
    return pos;
}

static void ed_select_word_at(const char* buf, size_t len, size_t pos, size_t* out_s, size_t* out_e) {
    if (!buf || len == 0) {
        *out_s = 0;
        *out_e = 0;
        return;
    }
    if (pos >= len) pos = ttui_utf8_prev_char(buf, len);
    if (buf[pos] == '\n') {
        *out_s = pos;
        *out_e = pos;
        return;
    }
    bool want_word = ed_is_word_byte((uint8_t)buf[pos]);
    size_t s = pos;
    while (s > 0) {
        size_t p = ttui_utf8_prev_char(buf, s);
        if (buf[p] == '\n' || ed_is_word_byte((uint8_t)buf[p]) != want_word) break;
        s = p;
    }
    size_t e = pos;
    while (e < len) {
        if (buf[e] == '\n' || ed_is_word_byte((uint8_t)buf[e]) != want_word) break;
        e = ttui_utf8_next_char(buf, len, e);
    }
    *out_s = s;
    *out_e = e;
}

/* ---- Mouse & Wheel ------------------------------------------------------ */

void ttui_editor_handle_mouse_down(ttui_window_t* win, ttui_widget_t* w,
                                   int32_t abs_x, int32_t abs_y, uint16_t buttons) {
    if (!win || !w || !w->editor || !(buttons & TTOS_BTN_LEFT)) return;
    int32_t ax = 0, ay = 0;
    ttui_widget_abs_rect(win, w, &ax, &ay, NULL, NULL, NULL, NULL);
    int32_t sb_x = ax + w->w - TTUI_SCROLLBAR_W - 1;
    if (abs_x >= sb_x) {
        int32_t track_y = 0, track_h = 0, thumb_y = 0, thumb_h = 0;
        ttui_editor_thumb_rect(win, w, &track_y, &track_h, &thumb_y, &thumb_h);
        if (abs_y >= thumb_y && abs_y < thumb_y + thumb_h) {
            win->sb_drag_id = w->id;
            win->sb_drag_offset = abs_y - thumb_y;
        } else {
            win->sb_drag_id = w->id;
            win->sb_drag_offset = thumb_h / 2;
            ttui_editor_scroll_to_thumb_y(win, w, abs_y - win->sb_drag_offset);
        }
        return;
    }

    size_t pos = ed_hit_offset(win, w, abs_x, abs_y);
    uint64_t now = ttos_uptime_ms();
    bool dbl = (w->last_click_ms != 0 && now >= w->last_click_ms && (now - w->last_click_ms) <= 400u);
    w->last_click_ms = dbl ? 0u : now;
    if (dbl) {
        size_t s = 0, e = 0;
        ed_select_word_at(w->editor->buf, w->editor->len, pos, &s, &e);
        w->sel_anchor = s;
        w->sel_end = e;
        w->cursor = e;
    } else {
        w->cursor = pos;
        w->sel_anchor = pos;
        w->sel_end = pos;
        win->sel_drag_id = w->id;
    }
    ttui_editor_sync_from_offset(w);
    w->editor->pref_col = w->editor->cursor_col;
    ed_ensure_cursor_visible(w);
    ttui_mark_widget_dirty(win, w);
}

void ttui_editor_handle_mouse_drag(ttui_window_t* win, ttui_widget_t* w,
                                   int32_t abs_x, int32_t abs_y) {
    if (!win || !w || !w->editor) return;
    size_t pos = ed_hit_offset(win, w, abs_x, abs_y);
    if (pos != w->sel_end || pos != w->cursor) {
        w->sel_end = pos;
        w->cursor = pos;
        ttui_editor_sync_from_offset(w);
        w->editor->pref_col = w->editor->cursor_col;
        ed_ensure_cursor_visible(w);
        ttui_mark_widget_dirty(win, w);
    }
}

void ttui_editor_handle_wheel(ttui_window_t* win, ttui_widget_t* w, int32_t steps) {
    if (!win || !w || !w->editor || steps == 0) return;
    ttui_editor_data_t* ed = w->editor;
    int32_t vis_rows = 1;
    ed_metrics(w, NULL, &vis_rows, NULL);
    int32_t total = ed_total_rows(w);
    int32_t max_y = (total > vis_rows) ? (total - vis_rows) : 0;
    int32_t ns = ed->scroll_y - steps * 3;
    if (ns < 0) ns = 0;
    if (ns > max_y) ns = max_y;
    if (ns != ed->scroll_y) {
        ed->scroll_y = ns;
        ttui_mark_widget_dirty(win, w);
    }
}

/* ---- Editing core ------------------------------------------------------- */

static int64_t ed_replace_range(ttui_window_t* win, ttui_widget_t* w,
                                size_t s, size_t e, const char* text, size_t tlen,
                                bool notify_change) {
    ttui_editor_data_t* ed = w->editor;
    if (s > ed->len) s = ed->len;
    if (e > ed->len) e = ed->len;
    if (s > e) { size_t tmp = s; s = e; e = tmp; }

    size_t del_len = e - s;
    if (ed->len - del_len + tlen > TTUI_EDITOR_MAX) {
        return TTOS_ERR_TOOBIG;
    }

    size_t tail = ed->len - e;
    if (tlen != del_len && tail > 0) {
        memmove(ed->buf + s + tlen, ed->buf + e, tail);
    }
    if (tlen > 0 && text) {
        memcpy(ed->buf + s, text, tlen);
    }
    ed->len = ed->len - del_len + tlen;
    ed->buf[ed->len] = '\0';

    w->cursor = s + tlen;
    w->sel_anchor = w->cursor;
    w->sel_end = w->cursor;
    ed->modified = true;
    (void)ed_rebuild_lines(ed);
    ttui_editor_sync_from_offset(w);
    ed->pref_col = ed->cursor_col;
    ed_ensure_cursor_visible(w);
    ttui_mark_widget_dirty(win, w);

    if (notify_change) {
        ed_invoke_change(win, w);
    }
    return TTOS_OK;
}

static void ed_move_cursor(ttui_window_t* win, ttui_widget_t* w, size_t new_pos, bool shift, bool keep_pref) {
    ttui_editor_data_t* ed = w->editor;
    w->cursor = ttui_utf8_snap_boundary(ed->buf, ed->len, new_pos);
    if (shift) {
        w->sel_end = w->cursor;
    } else {
        w->sel_anchor = w->cursor;
        w->sel_end = w->cursor;
    }
    ttui_editor_sync_from_offset(w);
    if (!keep_pref) {
        ed->pref_col = ed->cursor_col;
    }
    ed_ensure_cursor_visible(w);
    ttui_mark_widget_dirty(win, w);
}

static size_t ed_word_left(const char* buf, size_t pos) {
    if (pos == 0) return 0;
    size_t p = ttui_utf8_prev_char(buf, pos);
    while (p > 0 && !ed_is_word_byte((uint8_t)buf[p])) {
        size_t prev = ttui_utf8_prev_char(buf, p);
        if (buf[p] == '\n') return p;
        p = prev;
    }
    while (p > 0) {
        size_t prev = ttui_utf8_prev_char(buf, p);
        if (!ed_is_word_byte((uint8_t)buf[prev])) break;
        p = prev;
    }
    return p;
}

static size_t ed_word_right(const char* buf, size_t len, size_t pos) {
    if (pos >= len) return len;
    size_t p = pos;
    if (buf[p] == '\n') return ttui_utf8_next_char(buf, len, p);
    if (ed_is_word_byte((uint8_t)buf[p])) {
        while (p < len && ed_is_word_byte((uint8_t)buf[p])) {
            p = ttui_utf8_next_char(buf, len, p);
        }
    }
    while (p < len && buf[p] != '\n' && !ed_is_word_byte((uint8_t)buf[p])) {
        p = ttui_utf8_next_char(buf, len, p);
    }
    return p;
}

bool ttui_editor_handle_key(ttui_window_t* win, ttui_widget_t* w, const ttos_event_t* ev) {
    if (!win || !w || !w->editor || !ev) return false;
    ttui_editor_data_t* ed = w->editor;
    bool ro    = (ed->flags & TTUI_ED_READONLY) != 0u;
    bool shift = (ev->mods & TTOS_MOD_SHIFT) != 0u;
    bool ctrl  = (ev->mods & TTOS_MOD_CTRL) != 0u;
    bool alt   = (ev->mods & TTOS_MOD_ALT) != 0u;

    /* Ctrl shortcuts */
    if (ctrl && !alt) {
        uint32_t lc = (ev->ch >= 'A' && ev->ch <= 'Z') ? (ev->ch - 'A' + 'a') : ev->ch;
        if (lc == 'a') {
            w->sel_anchor = 0;
            w->sel_end = ed->len;
            w->cursor = ed->len;
            ttui_editor_sync_from_offset(w);
            ttui_mark_widget_dirty(win, w);
            return true;
        }
        if (lc == 'c') {
            (void)ttui_copy(win, w->id);
            return true;
        }
        if (lc == 'x') {
            if (ro) return false;
            (void)ttui_cut(win, w->id);
            return true;
        }
        if (lc == 'v') {
            if (ro) return false;
            (void)ttui_paste(win, w->id);
            return true;
        }
        if (ev->key == TTOS_KEY_HOME) {
            ed_move_cursor(win, w, 0, shift, false);
            return true;
        }
        if (ev->key == TTOS_KEY_END) {
            ed_move_cursor(win, w, ed->len, shift, false);
            return true;
        }
        if (ev->key == TTOS_KEY_LEFT) {
            ed_move_cursor(win, w, ed_word_left(ed->buf, w->cursor), shift, false);
            return true;
        }
        if (ev->key == TTOS_KEY_RIGHT) {
            ed_move_cursor(win, w, ed_word_right(ed->buf, ed->len, w->cursor), shift, false);
            return true;
        }
        /* All other Ctrl+* keys (Ctrl+S/O/N/R, etc.) are NOT consumed */
        return false;
    }

    if (alt) {
        return false;
    }

    /* Navigation keys (allowed in both editable and readonly modes) */
    if (ev->key == TTOS_KEY_LEFT) {
        size_t np = ttui_utf8_prev_char(ed->buf, w->cursor);
        ed_move_cursor(win, w, np, shift, false);
        return true;
    }
    if (ev->key == TTOS_KEY_RIGHT) {
        size_t np = ttui_utf8_next_char(ed->buf, ed->len, w->cursor);
        ed_move_cursor(win, w, np, shift, false);
        return true;
    }
    if (ev->key == TTOS_KEY_UP) {
        int32_t nl = (ed->cursor_line > 0) ? (ed->cursor_line - 1) : 0;
        size_t np = ed_line_col_to_offset(ed, nl, ed->pref_col, NULL);
        ed_move_cursor(win, w, np, shift, true);
        return true;
    }
    if (ev->key == TTOS_KEY_DOWN) {
        int32_t nl = (ed->cursor_line + 1 < ed->line_count) ? (ed->cursor_line + 1) : (ed->line_count - 1);
        size_t np = ed_line_col_to_offset(ed, nl, ed->pref_col, NULL);
        ed_move_cursor(win, w, np, shift, true);
        return true;
    }
    if (ev->key == TTOS_KEY_HOME) {
        size_t ls = 0, le = 0;
        ed_line_bounds(ed, ed->cursor_line, &ls, &le);
        ed_move_cursor(win, w, ls, shift, false);
        return true;
    }
    if (ev->key == TTOS_KEY_END) {
        size_t ls = 0, le = 0;
        ed_line_bounds(ed, ed->cursor_line, &ls, &le);
        ed_move_cursor(win, w, le, shift, false);
        return true;
    }
    if (ev->key == TTOS_KEY_PAGE_UP || ev->key == TTOS_KEY_PAGE_DOWN) {
        int32_t vis_rows = 1;
        ed_metrics(w, NULL, &vis_rows, NULL);
        int32_t nl = ed->cursor_line + (ev->key == TTOS_KEY_PAGE_DOWN ? vis_rows : -vis_rows);
        if (nl < 0) nl = 0;
        if (nl >= ed->line_count) nl = ed->line_count - 1;
        size_t np = ed_line_col_to_offset(ed, nl, ed->pref_col, NULL);
        ed_move_cursor(win, w, np, shift, true);
        return true;
    }

    if (ro) {
        return false;
    }

    /* Editing keys */
    if (ev->key == TTOS_KEY_ENTER) {
        size_t s = 0, e = 0;
        ttui_sel_ordered(w, &s, &e);
        size_t pos = (s < e) ? s : w->cursor;
        /* Determine leading whitespace (spaces/tabs) of the line containing pos */
        int32_t line = ed->cursor_line;
        if (s < e) {
            /* Find line of s */
            int32_t lo = 0, hi = ed->line_count - 1;
            while (lo < hi) {
                int32_t mid = lo + (hi - lo + 1) / 2;
                if (ed->line_starts[mid] <= s) lo = mid; else hi = mid - 1;
            }
            line = lo;
        }
        size_t ls = 0, le = 0;
        ed_line_bounds(ed, line, &ls, &le);
        size_t ind_end = ls;
        while (ind_end < pos && ind_end < le && (ed->buf[ind_end] == ' ' || ed->buf[ind_end] == '\t')) {
            ind_end++;
        }
        size_t ind_len = ind_end - ls;
        if (ind_len > 128) ind_len = 128;
        char ins[130];
        ins[0] = '\n';
        if (ind_len > 0) {
            memcpy(ins + 1, ed->buf + ls, ind_len);
        }
        (void)ed_replace_range(win, w, pos, (s < e) ? e : pos, ins, 1 + ind_len, true);
        return true;
    }

    if (ev->key == TTOS_KEY_TAB && !shift) {
        size_t s = 0, e = 0;
        ttui_sel_ordered(w, &s, &e);
        size_t p0 = (s < e) ? s : w->cursor;
        size_t p1 = (s < e) ? e : w->cursor;
        (void)ed_replace_range(win, w, p0, p1, "    ", 4, true);
        return true;
    }

    if (ev->key == TTOS_KEY_BACKSPACE) {
        size_t s = 0, e = 0;
        ttui_sel_ordered(w, &s, &e);
        if (s < e) {
            (void)ed_replace_range(win, w, s, e, NULL, 0, true);
        } else if (w->cursor > 0) {
            size_t prev = ttui_utf8_prev_char(ed->buf, w->cursor);
            (void)ed_replace_range(win, w, prev, w->cursor, NULL, 0, true);
        }
        return true;
    }

    if (ev->key == TTOS_KEY_DELETE) {
        size_t s = 0, e = 0;
        ttui_sel_ordered(w, &s, &e);
        if (s < e) {
            (void)ed_replace_range(win, w, s, e, NULL, 0, true);
        } else if (w->cursor < ed->len) {
            size_t next = ttui_utf8_next_char(ed->buf, ed->len, w->cursor);
            (void)ed_replace_range(win, w, w->cursor, next, NULL, 0, true);
        }
        return true;
    }

    /* Printable UTF-8 character */
    if (ev->ch >= 0x20u && ev->ch <= 0x10FFFFu &&
        !(ev->ch >= 0xD800u && ev->ch <= 0xDFFFu)) {
        char enc[4];
        size_t n = ttui_utf8_encode_cp(ev->ch, enc);
        if (n > 0) {
            size_t s = 0, e = 0;
            ttui_sel_ordered(w, &s, &e);
            size_t p0 = (s < e) ? s : w->cursor;
            size_t p1 = (s < e) ? e : w->cursor;
            (void)ed_replace_range(win, w, p0, p1, enc, n, true);
        }
        return true;
    }

    return false;
}

/* ---- Internal hooks for general ttui_* functions ------------------------ */

int64_t ttui_editor_append_text_internal(ttui_window_t* win, ttui_widget_t* w, const char* text) {
    if (!win || !w || !w->editor) return TTOS_ERR_INVAL;
    if (!text || text[0] == '\0') return TTOS_OK;
    ttui_editor_data_t* ed = w->editor;
    size_t add_len = strlen(text);
    if (ed->len + add_len > TTUI_EDITOR_MAX) {
        return TTOS_ERR_TOOBIG;
    }

    int32_t vis_rows = 1;
    ed_metrics(w, NULL, &vis_rows, NULL);
    int32_t old_total = ed_total_rows(w);
    int32_t old_max_y = (old_total > vis_rows) ? (old_total - vis_rows) : 0;
    bool was_at_end = (ed->scroll_y >= old_max_y);

    memcpy(ed->buf + ed->len, text, add_len);
    ed->len += add_len;
    ed->buf[ed->len] = '\0';
    (void)ed_rebuild_lines(ed);

    if (was_at_end) {
        int32_t new_total = ed_total_rows(w);
        ed->scroll_y = (new_total > vis_rows) ? (new_total - vis_rows) : 0;
    }
    ed_clamp_scroll(w);
    ttui_mark_widget_dirty(win, w);
    return TTOS_OK;
}

int64_t ttui_editor_copy_internal(const ttui_widget_t* w) {
    if (!w || !w->editor) return TTOS_ERR_INVAL;
    const ttui_editor_data_t* ed = w->editor;
    size_t s = 0, e = 0;
    ttui_sel_ordered(w, &s, &e);
    if (e > ed->len) e = ed->len;
    if (s < e) {
        return ttos_clipboard_set(ed->buf + s, e - s);
    }
    return ttos_clipboard_set(ed->buf, ed->len);
}

int64_t ttui_editor_cut_internal(ttui_window_t* win, ttui_widget_t* w) {
    if (!win || !w || !w->editor) return TTOS_ERR_INVAL;
    ttui_editor_data_t* ed = w->editor;
    if ((ed->flags & TTUI_ED_READONLY) != 0u) {
        return TTOS_ERR_INVAL;
    }
    size_t s = 0, e = 0;
    ttui_sel_ordered(w, &s, &e);
    if (e > ed->len) e = ed->len;
    if (s < e) {
        int64_t r = ttos_clipboard_set(ed->buf + s, e - s);
        if (r < 0) return r;
        return ed_replace_range(win, w, s, e, NULL, 0, true);
    }
    return TTOS_OK;
}

int64_t ttui_editor_paste_internal(ttui_window_t* win, ttui_widget_t* w) {
    if (!win || !w || !w->editor) return TTOS_ERR_INVAL;
    ttui_editor_data_t* ed = w->editor;
    if ((ed->flags & TTUI_ED_READONLY) != 0u) {
        return TTOS_ERR_INVAL;
    }

    char* clip = (char*)malloc(TTOS_CLIP_MAX + 1);
    if (!clip) return TTOS_ERR_NOMEM;
    int64_t total = ttos_clipboard_get(clip, TTOS_CLIP_MAX);
    if (total < 0) {
        free(clip);
        return total;
    }
    if (total == 0) {
        free(clip);
        return 0;
    }
    size_t got = ((size_t)total < TTOS_CLIP_MAX) ? (size_t)total : TTOS_CLIP_MAX;

    /* Strip \r and NUL bytes in-place */
    size_t fn = 0;
    for (size_t i = 0; i < got; ++i) {
        if (clip[i] == '\r' || clip[i] == '\0') continue;
        clip[fn++] = clip[i];
    }

    size_t s = 0, e = 0;
    ttui_sel_ordered(w, &s, &e);
    size_t p0 = (s < e) ? s : w->cursor;
    size_t p1 = (s < e) ? e : w->cursor;
    int64_t r = ed_replace_range(win, w, p0, p1, clip, fn, true);
    free(clip);
    if (r < 0) return r;
    return (int64_t)fn;
}

/* ---- Public TT-UI Editor API -------------------------------------------- */

static ttui_widget_t* find_editor(ttui_window_t* win, ttui_id_t id, int64_t* err) {
    if (!win || !win->open) {
        *err = TTOS_ERR_BADF;
        return NULL;
    }
    ttui_widget_t* w = ttui_find_widget(win, id);
    if (!w) {
        *err = TTOS_ERR_BADF;
        return NULL;
    }
    if (w->kind != TTUI_EDITOR || !w->editor) {
        *err = TTOS_ERR_INVAL;
        return NULL;
    }
    *err = TTOS_OK;
    return w;
}

static const ttui_widget_t* find_editor_const(const ttui_window_t* win, ttui_id_t id, int64_t* err) {
    if (!win || !win->open) {
        *err = TTOS_ERR_BADF;
        return NULL;
    }
    const ttui_widget_t* w = ttui_find_widget_const(win, id);
    if (!w) {
        *err = TTOS_ERR_BADF;
        return NULL;
    }
    if (w->kind != TTUI_EDITOR || !w->editor) {
        *err = TTOS_ERR_INVAL;
        return NULL;
    }
    *err = TTOS_OK;
    return w;
}

ttui_id_t ttui_add_editor(ttui_window_t* win, int32_t x, int32_t y, int32_t width, int32_t height,
                          uint32_t flags, ttui_event_fn on_change, void* user) {
    if (!win || !win->open) {
        return TTOS_ERR_BADF;
    }
    if (width <= 0 || height <= 0 || !ed_flags_valid(flags)) {
        return TTOS_ERR_INVAL;
    }
    if (win->widget_count >= TTUI_MAX_WIDGETS) {
        return TTOS_ERR_LIMIT;
    }

    ttui_editor_data_t* ed = (ttui_editor_data_t*)calloc(1, sizeof(ttui_editor_data_t));
    if (!ed) {
        return TTOS_ERR_NOMEM;
    }
    ed->buf = (char*)malloc(TTUI_EDITOR_MAX + 1);
    ed->line_starts = (size_t*)malloc(64 * sizeof(size_t));
    if (!ed->buf || !ed->line_starts) {
        ttui_editor_free(ed);
        return TTOS_ERR_NOMEM;
    }
    ed->buf[0] = '\0';
    ed->len = 0;
    ed->flags = flags;
    ed->lang = TTUI_LANG_NONE;
    ed->line_cap = 64;
    ed->line_starts[0] = 0;
    ed->line_count = 1;
    ed->vrows_dirty = true;

    ttui_id_t err = TTOS_OK;
    ttui_widget_t* w = ttui_alloc_widget_internal(win, TTUI_EDITOR, x, y, width, height, &err);
    if (!w) {
        ttui_editor_free(ed);
        return err;
    }
    w->editor = ed;
    w->on_event = on_change;
    w->user = user;
    ttui_mark_widget_dirty(win, w);
    return w->id;
}

int64_t ttui_editor_set_text(ttui_window_t* win, ttui_id_t id, const char* text, size_t len) {
    int64_t err = TTOS_OK;
    ttui_widget_t* w = find_editor(win, id, &err);
    if (!w) return err;
    if (!text && len > 0) return TTOS_ERR_INVAL;
    if (len > TTUI_EDITOR_MAX) return TTOS_ERR_TOOBIG;

    ttui_editor_data_t* ed = w->editor;
    if (len > 0) {
        memcpy(ed->buf, text, len);
    }
    ed->buf[len] = '\0';
    ed->len = len;
    ed->modified = false;
    ed->scroll_x = 0;
    ed->scroll_y = 0;
    ed->cursor_line = 0;
    ed->cursor_col = 0;
    ed->pref_col = 0;
    w->cursor = 0;
    w->sel_anchor = 0;
    w->sel_end = 0;
    (void)ed_rebuild_lines(ed);
    ttui_mark_widget_dirty(win, w);
    return TTOS_OK;
}

int64_t ttui_editor_get_text(const ttui_window_t* win, ttui_id_t id, char* buf, size_t cap) {
    int64_t err = TTOS_OK;
    const ttui_widget_t* w = find_editor_const(win, id, &err);
    if (!w) return err;
    if (!buf && cap > 0) return TTOS_ERR_INVAL;

    const ttui_editor_data_t* ed = w->editor;
    if (buf && cap > 0) {
        size_t copy_n = (ed->len < cap - 1) ? ed->len : (cap - 1);
        if (copy_n > 0) {
            memcpy(buf, ed->buf, copy_n);
        }
        buf[copy_n] = '\0';
    }
    return (int64_t)ed->len;
}

int64_t ttui_editor_insert(ttui_window_t* win, ttui_id_t id, const char* text, size_t len) {
    int64_t err = TTOS_OK;
    ttui_widget_t* w = find_editor(win, id, &err);
    if (!w) return err;
    if (!text && len > 0) return TTOS_ERR_INVAL;

    size_t s = 0, e = 0;
    ttui_sel_ordered(w, &s, &e);
    size_t p0 = (s < e) ? s : w->cursor;
    size_t p1 = (s < e) ? e : w->cursor;
    return ed_replace_range(win, w, p0, p1, text, len, true);
}

int64_t ttui_editor_set_cursor(ttui_window_t* win, ttui_id_t id, int32_t line, int32_t col) {
    int64_t err = TTOS_OK;
    ttui_widget_t* w = find_editor(win, id, &err);
    if (!w) return err;

    ttui_editor_data_t* ed = w->editor;
    if (line < 0) line = 0;
    if (line >= ed->line_count) line = ed->line_count - 1;
    int32_t actual_col = 0;
    size_t off = ed_line_col_to_offset(ed, line, col, &actual_col);
    w->cursor = off;
    w->sel_anchor = off;
    w->sel_end = off;
    ed->cursor_line = line;
    ed->cursor_col = actual_col;
    ed->pref_col = actual_col;
    ed_ensure_cursor_visible(w);
    ttui_mark_widget_dirty(win, w);
    return TTOS_OK;
}

int64_t ttui_editor_get_cursor(const ttui_window_t* win, ttui_id_t id, int32_t* line, int32_t* col) {
    int64_t err = TTOS_OK;
    const ttui_widget_t* w = find_editor_const(win, id, &err);
    if (!w) return err;
    if (line) *line = w->editor->cursor_line;
    if (col)  *col  = w->editor->cursor_col;
    return TTOS_OK;
}

int64_t ttui_editor_line_count(const ttui_window_t* win, ttui_id_t id) {
    int64_t err = TTOS_OK;
    const ttui_widget_t* w = find_editor_const(win, id, &err);
    if (!w) return err;
    return (int64_t)w->editor->line_count;
}

int64_t ttui_editor_set_flags(ttui_window_t* win, ttui_id_t id, uint32_t flags) {
    int64_t err = TTOS_OK;
    ttui_widget_t* w = find_editor(win, id, &err);
    if (!w) return err;
    if (!ed_flags_valid(flags)) return TTOS_ERR_INVAL;

    w->editor->flags = flags;
    w->editor->vrows_dirty = true;
    ed_clamp_scroll(w);
    ttui_mark_widget_dirty(win, w);
    return TTOS_OK;
}

int64_t ttui_editor_set_language(ttui_window_t* win, ttui_id_t id, uint32_t lang) {
    int64_t err = TTOS_OK;
    ttui_widget_t* w = find_editor(win, id, &err);
    if (!w) return err;
    if (lang > TTUI_LANG_TTSH) return TTOS_ERR_INVAL;
    w->editor->lang = lang;
    ttui_mark_widget_dirty(win, w);
    return TTOS_OK;
}

int64_t ttui_editor_set_highlighter(ttui_window_t* win, ttui_id_t id, ttui_highlight_fn fn, void* user) {
    int64_t err = TTOS_OK;
    ttui_widget_t* w = find_editor(win, id, &err);
    if (!w) return err;
    w->editor->hl_fn = fn;
    w->editor->hl_user = user;
    ttui_mark_widget_dirty(win, w);
    return TTOS_OK;
}

int64_t ttui_editor_modified(const ttui_window_t* win, ttui_id_t id) {
    int64_t err = TTOS_OK;
    const ttui_widget_t* w = find_editor_const(win, id, &err);
    if (!w) return err;
    return w->editor->modified ? 1 : 0;
}

int64_t ttui_editor_set_modified(ttui_window_t* win, ttui_id_t id, bool modified) {
    int64_t err = TTOS_OK;
    ttui_widget_t* w = find_editor(win, id, &err);
    if (!w) return err;
    w->editor->modified = modified;
    return TTOS_OK;
}

int64_t ttui_editor_scroll_to_end(ttui_window_t* win, ttui_id_t id) {
    int64_t err = TTOS_OK;
    ttui_widget_t* w = find_editor(win, id, &err);
    if (!w) return err;
    int32_t vis_rows = 1;
    ed_metrics(w, NULL, &vis_rows, NULL);
    int32_t total = ed_total_rows(w);
    w->editor->scroll_y = (total > vis_rows) ? (total - vis_rows) : 0;
    ttui_mark_widget_dirty(win, w);
    return TTOS_OK;
}
