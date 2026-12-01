/*
 * TTOS 1.0 - TT-UI event dispatch, focus, timers & NET_POLL main loop (rev 9 §7.24)
 */
#include "ttui_internal.h"

static bool point_in_widget_abs(const ttui_window_t* win, const ttui_widget_t* w, int32_t x, int32_t y) {
    int32_t ax = 0, ay = 0, cx0 = 0, cy0 = 0, cx1 = 0, cy1 = 0;
    ttui_widget_abs_rect(win, w, &ax, &ay, &cx0, &cy0, &cx1, &cy1);
    if (x < cx0 || x >= cx1 || y < cy0 || y >= cy1) {
        return false;
    }
    return (x >= ax && y >= ay && x < ax + w->w && y < ay + w->h);
}

static ttui_widget_t* hit_test(ttui_window_t* win, int32_t x, int32_t y) {
    /* Search deepest nesting level first, reverse creation order within each level */
    for (int depth = TTUI_MAX_DEPTH; depth >= 0; --depth) {
        for (size_t i = win->widget_count; i > 0; --i) {
            ttui_widget_t* w = &win->widgets[i - 1];
            if (!ttui_widget_effective_visible(win, w)) {
                continue;
            }
            if (ttui_widget_depth(win, w) != depth) {
                continue;
            }
            if (point_in_widget_abs(win, w, x, y)) {
                return w;
            }
        }
    }
    return NULL;
}

static void set_focus_internal(ttui_window_t* win, ttui_id_t new_id) {
    if (win->focused_id == new_id) {
        return;
    }
    ttui_widget_t* prev = ttui_find_widget(win, win->focused_id);
    if (prev) {
        ttui_mark_widget_dirty(win, prev);
    }
    win->focused_id = new_id;
    ttui_widget_t* cur = ttui_find_widget(win, new_id);
    if (cur) {
        ttui_mark_widget_dirty(win, cur);
    }
}

static bool cycle_focus(ttui_window_t* win, bool reverse) {
    size_t focusable_indices[TTUI_MAX_WIDGETS];
    size_t count = 0;
    int cur_pos = -1;

    for (size_t i = 0; i < win->widget_count; ++i) {
        const ttui_widget_t* w = &win->widgets[i];
        if (ttui_widget_is_focusable(w) &&
            ttui_widget_effective_visible(win, w) &&
            ttui_widget_effective_enabled(win, w)) {
            if (w->id == win->focused_id) {
                cur_pos = (int)count;
            }
            focusable_indices[count++] = i;
        }
    }
    if (count == 0) {
        return false;
    }

    size_t next_pos;
    if (cur_pos < 0) {
        next_pos = reverse ? (count - 1) : 0;
    } else if (reverse) {
        next_pos = (cur_pos == 0) ? (count - 1) : (size_t)(cur_pos - 1);
    } else {
        next_pos = ((size_t)cur_pos + 1) % count;
    }

    set_focus_internal(win, win->widgets[focusable_indices[next_pos]].id);
    return true;
}

static bool is_word_byte(uint8_t c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9') || c == '_' || c >= 0x80u;
}

static void select_word_at(const char* buf, size_t len, size_t pos, size_t* out_s, size_t* out_e) {
    if (!buf || len == 0) {
        *out_s = 0;
        *out_e = 0;
        return;
    }
    if (pos >= len) {
        pos = ttui_utf8_prev_char(buf, len);
    }
    bool want_word = is_word_byte((uint8_t)buf[pos]);
    size_t s = pos;
    while (s > 0) {
        size_t p = ttui_utf8_prev_char(buf, s);
        if (is_word_byte((uint8_t)buf[p]) != want_word) {
            break;
        }
        s = p;
    }
    size_t e = pos;
    while (e < len) {
        if (is_word_byte((uint8_t)buf[e]) != want_word) {
            break;
        }
        e = ttui_utf8_next_char(buf, len, e);
    }
    *out_s = s;
    *out_e = e;
}

static size_t input_cursor_from_x(const ttui_window_t* win, const ttui_widget_t* w, int32_t click_x) {
    int32_t ax = 0, ay = 0;
    ttui_widget_abs_rect(win, w, &ax, &ay, NULL, NULL, NULL, NULL);
    int32_t rel_px = (click_x - (ax + 6)) + w->scroll_x;
    if (rel_px <= 0) {
        return 0;
    }
    size_t len = strlen(w->text);
    size_t pos = 0;
    while (pos < len) {
        size_t next = ttui_utf8_next_char(w->text, len, pos);
        int32_t px_cur  = ttui_measure_utf8_prefix_px(w->text, pos);
        int32_t px_next = ttui_measure_utf8_prefix_px(w->text, next);
        if (rel_px < (px_cur + px_next) / 2) {
            return pos;
        }
        pos = next;
    }
    return len;
}

static void textbox_scroll_to_thumb_y(ttui_window_t* win, ttui_widget_t* w, int32_t desired_thumb_y) {
    int32_t vis_rows = 1, total = 0;
    ttui_textbox_layout_info(w, &vis_rows, NULL, &total);
    if (total <= vis_rows) {
        if (w->tb_scroll != 0) {
            w->tb_scroll = 0;
            ttui_mark_widget_dirty(win, w);
        }
        return;
    }

    int32_t track_y = 0, track_h = 0, thumb_y = 0, thumb_h = 0;
    ttui_textbox_thumb_rect(win, w, &track_y, &track_h, &thumb_y, &thumb_h);
    int32_t travel = track_h - thumb_h;
    int32_t max_scroll = total - vis_rows;
    int32_t new_scroll = 0;
    if (travel > 0) {
        int32_t rel = desired_thumb_y - track_y;
        if (rel < 0) rel = 0;
        if (rel > travel) rel = travel;
        new_scroll = (rel * max_scroll + travel / 2) / travel;
    }
    if (new_scroll < 0) new_scroll = 0;
    if (new_scroll > max_scroll) new_scroll = max_scroll;
    if (new_scroll != w->tb_scroll) {
        w->tb_scroll = new_scroll;
        ttui_mark_widget_dirty(win, w);
    }
}

static void invoke_event_cb(ttui_window_t* win, ttui_widget_t* w) {
    if (!w || !w->on_event) {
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

static void invoke_canvas_mouse(ttui_window_t* win, ttui_widget_t* w, const ttos_event_t* ev) {
    if (!w || !w->on_mouse ||
        !ttui_widget_effective_visible(win, w) ||
        !ttui_widget_effective_enabled(win, w)) {
        return;
    }
    int32_t ax = 0, ay = 0;
    ttui_widget_abs_rect(win, w, &ax, &ay, NULL, NULL, NULL, NULL);
    ttos_event_t cev = *ev;
    cev.x -= ax;
    cev.y -= ay;
    ttui_mouse_fn fn = w->on_mouse;
    void* user = w->user;
    ttui_id_t id = w->id;
    g_ttui_in_callback++;
    fn(win, id, &cev, user);
    g_ttui_in_callback--;
    ttui_finalize_deferred();
}

static bool handle_input_key(ttui_window_t* win, ttui_widget_t* w, const ttos_event_t* ev) {
    size_t len = strlen(w->text);
    bool shift = (ev->mods & TTOS_MOD_SHIFT) != 0;

    /* Clipboard & select-all shortcuts */
    if ((ev->mods & TTOS_MOD_CTRL) != 0 && (ev->mods & TTOS_MOD_ALT) == 0) {
        uint32_t lc = (ev->ch >= 'A' && ev->ch <= 'Z') ? (ev->ch - 'A' + 'a') : ev->ch;
        if (lc == 'a') {
            w->sel_anchor = 0;
            w->sel_end = len;
            w->cursor = len;
            ttui_input_ensure_visible(w);
            ttui_mark_widget_dirty(win, w);
            return true;
        }
        if (lc == 'c') {
            (void)ttui_copy(win, w->id);
            return true;
        }
        if (lc == 'x') {
            (void)ttui_cut(win, w->id);
            return true;
        }
        if (lc == 'v') {
            (void)ttui_paste(win, w->id);
            return true;
        }
    }

    if (ev->key == TTOS_KEY_LEFT) {
        size_t np = ttui_utf8_prev_char(w->text, w->cursor);
        w->cursor = np;
        if (shift) {
            w->sel_end = np;
        } else {
            w->sel_anchor = np;
            w->sel_end = np;
        }
        ttui_input_ensure_visible(w);
        ttui_mark_widget_dirty(win, w);
        return true;
    }
    if (ev->key == TTOS_KEY_RIGHT) {
        size_t np = ttui_utf8_next_char(w->text, len, w->cursor);
        w->cursor = np;
        if (shift) {
            w->sel_end = np;
        } else {
            w->sel_anchor = np;
            w->sel_end = np;
        }
        ttui_input_ensure_visible(w);
        ttui_mark_widget_dirty(win, w);
        return true;
    }
    if (ev->key == TTOS_KEY_HOME) {
        w->cursor = 0;
        if (shift) {
            w->sel_end = 0;
        } else {
            w->sel_anchor = 0;
            w->sel_end = 0;
        }
        ttui_input_ensure_visible(w);
        ttui_mark_widget_dirty(win, w);
        return true;
    }
    if (ev->key == TTOS_KEY_END) {
        w->cursor = len;
        if (shift) {
            w->sel_end = len;
        } else {
            w->sel_anchor = len;
            w->sel_end = len;
        }
        ttui_input_ensure_visible(w);
        ttui_mark_widget_dirty(win, w);
        return true;
    }
    if (ev->key == TTOS_KEY_BACKSPACE) {
        if (ttui_input_delete_selection(w)) {
            ttui_mark_widget_dirty(win, w);
            return true;
        }
        if (w->cursor > 0) {
            size_t prev = ttui_utf8_prev_char(w->text, w->cursor);
            memmove(w->text + prev, w->text + w->cursor, len - w->cursor + 1);
            w->cursor = prev;
            w->sel_anchor = prev;
            w->sel_end = prev;
            ttui_input_ensure_visible(w);
            ttui_mark_widget_dirty(win, w);
        }
        return true;
    }
    if (ev->key == TTOS_KEY_DELETE) {
        if (ttui_input_delete_selection(w)) {
            ttui_mark_widget_dirty(win, w);
            return true;
        }
        if (w->cursor < len) {
            size_t next = ttui_utf8_next_char(w->text, len, w->cursor);
            memmove(w->text + w->cursor, w->text + next, len - next + 1);
            w->sel_anchor = w->cursor;
            w->sel_end = w->cursor;
            ttui_input_ensure_visible(w);
            ttui_mark_widget_dirty(win, w);
        }
        return true;
    }
    if (ev->key == TTOS_KEY_ENTER) {
        invoke_event_cb(win, w);
        return true;
    }
    /* UTF-8 input: any Unicode codepoint >= 0x20 without Ctrl/Alt (spec rev 9 §7.24) */
    if (ev->ch >= 0x20u && ev->ch <= 0x10FFFFu &&
        !(ev->ch >= 0xD800u && ev->ch <= 0xDFFFu) &&
        (ev->mods & (TTOS_MOD_CTRL | TTOS_MOD_ALT)) == 0) {
        ttui_input_delete_selection(w);
        len = strlen(w->text);
        char enc[4];
        size_t n = ttui_utf8_encode_cp(ev->ch, enc);
        if (n > 0 && len + n <= TTUI_TEXT_MAX) {
            memmove(w->text + w->cursor + n, w->text + w->cursor, len - w->cursor + 1);
            memcpy(w->text + w->cursor, enc, n);
            w->cursor += n;
            w->sel_anchor = w->cursor;
            w->sel_end = w->cursor;
            ttui_input_ensure_visible(w);
            ttui_mark_widget_dirty(win, w);
        }
        return true;
    }
    return false;
}

static bool handle_textbox_key(ttui_window_t* win, ttui_widget_t* w, const ttos_event_t* ev) {
    if ((ev->mods & TTOS_MOD_CTRL) != 0 && (ev->mods & TTOS_MOD_ALT) == 0) {
        uint32_t lc = (ev->ch >= 'A' && ev->ch <= 'Z') ? (ev->ch - 'A' + 'a') : ev->ch;
        if (lc == 'a') {
            w->sel_anchor = 0;
            w->sel_end = w->tb_len;
            ttui_mark_widget_dirty(win, w);
            return true;
        }
        if (lc == 'c') {
            (void)ttui_copy(win, w->id);
            return true;
        }
    }
    return false;
}

static bool cycle_tabs_shortcut(ttui_window_t* win, bool reverse) {
    for (size_t i = 0; i < win->widget_count; ++i) {
        ttui_widget_t* w = &win->widgets[i];
        if (w->kind == TTUI_TABS && w->tabs && w->tabs->count > 1 &&
            ttui_widget_effective_visible(win, w) &&
            ttui_widget_effective_enabled(win, w)) {
            int32_t nv = reverse ? ((w->value + w->tabs->count - 1) % w->tabs->count)
                                 : ((w->value + 1) % w->tabs->count);
            w->value = nv;
            ttui_mark_full_dirty(win);
            invoke_event_cb(win, w);
            return true;
        }
    }
    return false;
}

static void handle_wheel_event(ttui_window_t* win, const ttos_event_t* ev) {
    int32_t steps = (int32_t)ev->key;
    if (steps == 0) {
        return;
    }
    ttui_widget_t* hit = hit_test(win, ev->x, ev->y);
    if (hit && ttui_widget_effective_enabled(win, hit)) {
        if (hit->kind == TTUI_LIST) {
            ttui_list_handle_wheel(win, hit, steps);
            return;
        }
        if (hit->kind == TTUI_EDITOR) {
            ttui_editor_handle_wheel(win, hit, steps);
            return;
        }
        if (hit->kind == TTUI_TEXTBOX) {
            int32_t vis_rows = 1, total = 0;
            ttui_textbox_layout_info(hit, &vis_rows, NULL, &total);
            int32_t max_scroll = (total > vis_rows) ? (total - vis_rows) : 0;
            int32_t ns = hit->tb_scroll - steps * 3;
            if (ns < 0) ns = 0;
            if (ns > max_scroll) ns = max_scroll;
            if (ns != hit->tb_scroll) {
                hit->tb_scroll = ns;
                ttui_mark_widget_dirty(win, hit);
            }
            return;
        }
        if (hit->kind == TTUI_SCROLL) {
            ttui_scroll_to(win, hit->id, hit->value - steps * 40);
            return;
        }
        if (hit->kind == TTUI_CANVAS) {
            invoke_canvas_mouse(win, hit, ev);
            return;
        }
        /* Walk parent chain for a TTUI_SCROLL ancestor */
        ttui_id_t pid = hit->parent_id;
        for (int d = 0; d < TTUI_MAX_DEPTH && pid != 0; ++d) {
            ttui_widget_t* p = ttui_find_widget(win, pid);
            if (!p) break;
            if (p->kind == TTUI_SCROLL) {
                ttui_scroll_to(win, p->id, p->value - steps * 40);
                return;
            }
            pid = p->parent_id;
        }
    }
}

static void dispatch_event(ttui_window_t* win, const ttos_event_t* ev) {
    if (!win || !win->open || !ev) {
        return;
    }

    /* While a modal dialog is open for this window, ignore mouse & keyboard events */
    if (win->modal_child != NULL && win->modal_child->open) {
        if (ev->type == TTOS_EV_MOUSE_MOVE || ev->type == TTOS_EV_MOUSE_DOWN ||
            ev->type == TTOS_EV_MOUSE_UP || ev->type == TTOS_EV_WHEEL ||
            ev->type == TTOS_EV_KEY_DOWN) {
            return;
        }
    }

    /* Active popup menu intercepts input */
    if (win->popup_menu && win->popup_menu->active) {
        if (ttui_menu_handle_event(win, ev)) {
            return;
        }
    }

    switch (ev->type) {
        case TTOS_EV_CLOSE: {
            bool do_close = true;
            if (win->on_close) {
                ttui_close_fn fn = win->on_close;
                void* user = win->on_close_user;
                g_ttui_in_callback++;
                do_close = fn(win, user);
                g_ttui_in_callback--;
                ttui_finalize_deferred();
            }
            if (do_close && win->open) {
                ttui_close(win);
            }
            break;
        }

        case TTOS_EV_RESIZE: {
            int32_t nw = ev->x;
            int32_t nh = ev->y;
            if (nw > 0 && nh > 0 && nw <= win->stride_px && nh <= TTOS_WIN_MAX_H) {
                ttui_menu_close(win, true);
                win->width = nw;
                win->height = nh;
                ttui_apply_anchors(win);
                if (win->on_resize && win->open) {
                    ttui_resize_fn fn = win->on_resize;
                    void* user = win->on_resize_user;
                    g_ttui_in_callback++;
                    fn(win, nw, nh, user);
                    g_ttui_in_callback--;
                    ttui_finalize_deferred();
                }
                if (win->open) {
                    ttui_mark_full_dirty(win);
                }
            }
            break;
        }

        case TTOS_EV_REDRAW:
            ttui_refresh_theme(win);
            ttui_mark_full_dirty(win);
            break;

        case TTOS_EV_FOCUS_IN:
            ttui_refresh_theme(win);
            break;

        case TTOS_EV_FOCUS_OUT:
            if (win->pressed_id != 0) {
                ttui_widget_t* pw = ttui_find_widget(win, win->pressed_id);
                win->pressed_id = 0;
                if (pw) ttui_mark_widget_dirty(win, pw);
            }
            win->canvas_capture_id = 0;
            win->sb_drag_id = 0;
            win->sel_drag_id = 0;
            break;

        case TTOS_EV_WHEEL:
            handle_wheel_event(win, ev);
            break;

        case TTOS_EV_MOUSE_DOWN: {
            ttui_widget_t* hit = hit_test(win, ev->x, ev->y);
            if (!hit || !ttui_widget_effective_enabled(win, hit)) {
                set_focus_internal(win, 0);
                break;
            }

            if (hit->kind == TTUI_BUTTON || hit->kind == TTUI_MENU_BUTTON) {
                set_focus_internal(win, hit->id);
                if (ev->buttons & TTOS_BTN_LEFT) {
                    win->pressed_id = hit->id;
                    ttui_mark_widget_dirty(win, hit);
                }
            } else if (hit->kind == TTUI_CHECKBOX) {
                set_focus_internal(win, hit->id);
                if (ev->buttons & TTOS_BTN_LEFT) {
                    win->pressed_id = hit->id;
                }
            } else if (hit->kind == TTUI_INPUT) {
                set_focus_internal(win, hit->id);
                if (ev->buttons & TTOS_BTN_LEFT) {
                    size_t pos = input_cursor_from_x(win, hit, ev->x);
                    uint64_t now = ttos_uptime_ms();
                    bool dbl = (hit->last_click_ms != 0 && now >= hit->last_click_ms &&
                                (now - hit->last_click_ms) <= 400u);
                    hit->last_click_ms = dbl ? 0u : now;
                    if (dbl) {
                        size_t s = 0, e = 0;
                        select_word_at(hit->text, strlen(hit->text), pos, &s, &e);
                        hit->sel_anchor = s;
                        hit->sel_end = e;
                        hit->cursor = e;
                    } else {
                        hit->cursor = pos;
                        hit->sel_anchor = pos;
                        hit->sel_end = pos;
                        win->sel_drag_id = hit->id;
                    }
                    ttui_input_ensure_visible(hit);
                    ttui_mark_widget_dirty(win, hit);
                }
            } else if (hit->kind == TTUI_TEXTBOX) {
                set_focus_internal(win, hit->id);
                int32_t ax = 0, ay = 0;
                ttui_widget_abs_rect(win, hit, &ax, &ay, NULL, NULL, NULL, NULL);
                int32_t sb_x = ax + hit->w - TTUI_SCROLLBAR_W - 1;
                if ((ev->buttons & TTOS_BTN_LEFT) && ev->x >= sb_x) {
                    int32_t track_y = 0, track_h = 0, thumb_y = 0, thumb_h = 0;
                    ttui_textbox_thumb_rect(win, hit, &track_y, &track_h, &thumb_y, &thumb_h);
                    if (ev->y >= thumb_y && ev->y < thumb_y + thumb_h) {
                        win->sb_drag_id = hit->id;
                        win->sb_drag_offset = ev->y - thumb_y;
                    } else {
                        win->sb_drag_id = hit->id;
                        win->sb_drag_offset = thumb_h / 2;
                        textbox_scroll_to_thumb_y(win, hit, ev->y - win->sb_drag_offset);
                    }
                } else if (ev->buttons & TTOS_BTN_LEFT) {
                    size_t pos = ttui_textbox_hit_offset(win, hit, ev->x, ev->y);
                    uint64_t now = ttos_uptime_ms();
                    bool dbl = (hit->last_click_ms != 0 && now >= hit->last_click_ms &&
                                (now - hit->last_click_ms) <= 400u);
                    hit->last_click_ms = dbl ? 0u : now;
                    if (dbl) {
                        size_t s = 0, e = 0;
                        select_word_at(hit->tb_buf, hit->tb_len, pos, &s, &e);
                        hit->sel_anchor = s;
                        hit->sel_end = e;
                    } else {
                        hit->sel_anchor = pos;
                        hit->sel_end = pos;
                        win->sel_drag_id = hit->id;
                    }
                    ttui_mark_widget_dirty(win, hit);
                }
            } else if (hit->kind == TTUI_LIST) {
                set_focus_internal(win, hit->id);
                ttui_list_handle_mouse_down(win, hit, ev->x, ev->y, ev->buttons);
            } else if (hit->kind == TTUI_EDITOR) {
                set_focus_internal(win, hit->id);
                ttui_editor_handle_mouse_down(win, hit, ev->x, ev->y, ev->buttons);
            } else if (hit->kind == TTUI_TABS) {
                int32_t ax = 0, ay = 0;
                ttui_widget_abs_rect(win, hit, &ax, &ay, NULL, NULL, NULL, NULL);
                if ((ev->buttons & TTOS_BTN_LEFT) && hit->tabs && hit->tabs->count > 0 &&
                    ev->y >= ay && ev->y < ay + TTUI_TABS_BAR_H) {
                    int32_t idx = ((ev->x - ax) * hit->tabs->count) / hit->w;
                    if (idx < 0) idx = 0;
                    if (idx >= hit->tabs->count) idx = hit->tabs->count - 1;
                    if (idx != hit->value) {
                        hit->value = idx;
                        ttui_mark_full_dirty(win);
                        invoke_event_cb(win, hit);
                    }
                }
            } else if (hit->kind == TTUI_SCROLL) {
                int32_t ax = 0, ay = 0;
                ttui_widget_abs_rect(win, hit, &ax, &ay, NULL, NULL, NULL, NULL);
                int32_t sb_x = ax + hit->w - TTUI_SCROLLBAR_W - 1;
                if ((ev->buttons & TTOS_BTN_LEFT) && ev->x >= sb_x) {
                    int32_t track_y = 0, track_h = 0, thumb_y = 0, thumb_h = 0;
                    ttui_scroll_thumb_rect(win, hit, &track_y, &track_h, &thumb_y, &thumb_h);
                    if (ev->y >= thumb_y && ev->y < thumb_y + thumb_h) {
                        win->sb_drag_id = hit->id;
                        win->sb_drag_offset = ev->y - thumb_y;
                    } else {
                        win->sb_drag_id = hit->id;
                        win->sb_drag_offset = thumb_h / 2;
                        ttui_scroll_to_thumb_y(win, hit, ev->y - win->sb_drag_offset);
                    }
                }
            } else if (hit->kind == TTUI_CANVAS) {
                set_focus_internal(win, 0);
                win->canvas_capture_id = hit->id;
                invoke_canvas_mouse(win, hit, ev);
            } else {
                set_focus_internal(win, 0);
            }
            break;
        }

        case TTOS_EV_MOUSE_MOVE: {
            if (win->sb_drag_id != 0) {
                if (ev->buttons & TTOS_BTN_LEFT) {
                    ttui_widget_t* sb = ttui_find_widget(win, win->sb_drag_id);
                    if (sb && ttui_widget_effective_visible(win, sb) &&
                        ttui_widget_effective_enabled(win, sb)) {
                        if (sb->kind == TTUI_TEXTBOX) {
                            textbox_scroll_to_thumb_y(win, sb, ev->y - win->sb_drag_offset);
                        } else if (sb->kind == TTUI_LIST) {
                            ttui_list_scroll_to_thumb_y(win, sb, ev->y - win->sb_drag_offset);
                        } else if (sb->kind == TTUI_SCROLL) {
                            ttui_scroll_to_thumb_y(win, sb, ev->y - win->sb_drag_offset);
                        } else if (sb->kind == TTUI_EDITOR) {
                            ttui_editor_scroll_to_thumb_y(win, sb, ev->y - win->sb_drag_offset);
                        }
                    }
                } else {
                    win->sb_drag_id = 0;
                }
                break;
            }
            if (win->sel_drag_id != 0) {
                if (ev->buttons & TTOS_BTN_LEFT) {
                    ttui_widget_t* sw = ttui_find_widget(win, win->sel_drag_id);
                    if (sw && sw->kind == TTUI_INPUT) {
                        size_t pos = input_cursor_from_x(win, sw, ev->x);
                        if (pos != sw->sel_end) {
                            sw->sel_end = pos;
                            sw->cursor = pos;
                            ttui_input_ensure_visible(sw);
                            ttui_mark_widget_dirty(win, sw);
                        }
                    } else if (sw && sw->kind == TTUI_TEXTBOX) {
                        size_t pos = ttui_textbox_hit_offset(win, sw, ev->x, ev->y);
                        if (pos != sw->sel_end) {
                            sw->sel_end = pos;
                            ttui_mark_widget_dirty(win, sw);
                        }
                    } else if (sw && sw->kind == TTUI_EDITOR) {
                        ttui_editor_handle_mouse_drag(win, sw, ev->x, ev->y);
                    }
                } else {
                    win->sel_drag_id = 0;
                }
                break;
            }
            if (win->canvas_capture_id != 0) {
                if (ev->buttons != 0) {
                    ttui_widget_t* cv = ttui_find_widget(win, win->canvas_capture_id);
                    if (cv) {
                        invoke_canvas_mouse(win, cv, ev);
                    }
                } else {
                    win->canvas_capture_id = 0;
                }
            }
            break;
        }

        case TTOS_EV_MOUSE_UP: {
            if (win->sb_drag_id != 0) {
                win->sb_drag_id = 0;
            }
            if (win->sel_drag_id != 0) {
                win->sel_drag_id = 0;
            }
            if (win->pressed_id != 0) {
                ttui_id_t pid = win->pressed_id;
                win->pressed_id = 0;
                ttui_widget_t* pw = ttui_find_widget(win, pid);
                if (pw) {
                    ttui_mark_widget_dirty(win, pw);
                    if (ttui_widget_effective_visible(win, pw) &&
                        ttui_widget_effective_enabled(win, pw) &&
                        point_in_widget_abs(win, pw, ev->x, ev->y)) {
                        if (pw->kind == TTUI_BUTTON) {
                            invoke_event_cb(win, pw);
                        } else if (pw->kind == TTUI_MENU_BUTTON) {
                            ttui_menu_button_activate(win, pw);
                        } else if (pw->kind == TTUI_CHECKBOX) {
                            pw->value = (pw->value == 0) ? 1 : 0;
                            ttui_mark_widget_dirty(win, pw);
                            invoke_event_cb(win, pw);
                        }
                    }
                }
            }
            if (win->canvas_capture_id != 0) {
                ttui_id_t cid = win->canvas_capture_id;
                if (ev->buttons == 0) {
                    win->canvas_capture_id = 0;
                }
                ttui_widget_t* cv = ttui_find_widget(win, cid);
                if (cv) {
                    invoke_canvas_mouse(win, cv, ev);
                }
            }
            break;
        }

        case TTOS_EV_KEY_DOWN: {
            if (ev->key == TTOS_KEY_TAB && (ev->mods & TTOS_MOD_CTRL) != 0) {
                if (cycle_tabs_shortcut(win, (ev->mods & TTOS_MOD_SHIFT) != 0)) {
                    break;
                }
            }
            if (ev->key == TTOS_KEY_TAB && (ev->mods & TTOS_MOD_CTRL) == 0) {
                bool editor_tab = false;
                if ((ev->mods & (TTOS_MOD_SHIFT | TTOS_MOD_ALT)) == 0 && win->focused_id != 0) {
                    ttui_widget_t* fw_tab = ttui_find_widget(win, win->focused_id);
                    if (fw_tab && fw_tab->kind == TTUI_EDITOR && fw_tab->editor &&
                        (fw_tab->editor->flags & TTUI_ED_READONLY) == 0u &&
                        ttui_widget_effective_visible(win, fw_tab) &&
                        ttui_widget_effective_enabled(win, fw_tab)) {
                        editor_tab = true;
                    }
                }
                if (!editor_tab && cycle_focus(win, (ev->mods & TTOS_MOD_SHIFT) != 0)) {
                    break;
                }
            }

            bool consumed = false;
            if (win->focused_id != 0) {
                ttui_widget_t* fw = ttui_find_widget(win, win->focused_id);
                if (fw && ttui_widget_effective_visible(win, fw) &&
                    ttui_widget_effective_enabled(win, fw)) {
                    if (fw->kind == TTUI_BUTTON) {
                        if (ev->key == TTOS_KEY_ENTER || ev->ch == ' ') {
                            invoke_event_cb(win, fw);
                            consumed = true;
                        }
                    } else if (fw->kind == TTUI_MENU_BUTTON) {
                        if (ev->key == TTOS_KEY_ENTER || ev->ch == ' ') {
                            ttui_menu_button_activate(win, fw);
                            consumed = true;
                        }
                    } else if (fw->kind == TTUI_CHECKBOX) {
                        if (ev->ch == ' ') {
                            fw->value = (fw->value == 0) ? 1 : 0;
                            ttui_mark_widget_dirty(win, fw);
                            invoke_event_cb(win, fw);
                            consumed = true;
                        }
                    } else if (fw->kind == TTUI_INPUT) {
                        consumed = handle_input_key(win, fw, ev);
                    } else if (fw->kind == TTUI_TEXTBOX) {
                        consumed = handle_textbox_key(win, fw, ev);
                    } else if (fw->kind == TTUI_LIST) {
                        consumed = ttui_list_handle_key(win, fw, ev);
                    } else if (fw->kind == TTUI_EDITOR) {
                        consumed = ttui_editor_handle_key(win, fw, ev);
                    }
                }
            }

            if (!consumed && win->open && win->on_key) {
                ttui_key_fn fn = win->on_key;
                void* user = win->on_key_user;
                g_ttui_in_callback++;
                fn(win, ev, user);
                g_ttui_in_callback--;
                ttui_finalize_deferred();
            }
            break;
        }

        default:
            break;
    }
}

static int64_t drain_all_events(void) {
    int64_t handled = 0;
    for (size_t i = 0; i < TTOS_WIN_MAX_PER_PROC; ++i) {
        ttui_window_t* win = g_ttui_windows[i];
        if (!win || !win->open) {
            continue;
        }
        for (int n = 0; n < TTOS_WIN_EVENT_QUEUE && win->open; ++n) {
            ttos_event_t ev;
            memset(&ev, 0, sizeof(ev));
            int64_t rc = ttos_win_poll(win->handle, &ev, TTOS_POLL_NONBLOCK);
            if (rc <= 0) {
                break;
            }
            dispatch_event(win, &ev);
            handled++;
            if (g_ttui_windows[i] != win) {
                break;
            }
        }
    }
    return handled;
}

static int64_t fire_due_timers(void) {
    int64_t fired = 0;
    uint64_t now = ttos_uptime_ms();

    for (size_t i = 0; i < TTOS_WIN_MAX_PER_PROC; ++i) {
        ttui_window_t* win = g_ttui_windows[i];
        if (!win || !win->open) {
            continue;
        }
        for (size_t t = 0; t < TTUI_MAX_TIMERS; ++t) {
            if (!win->open || g_ttui_windows[i] != win) {
                break;
            }
            ttui_timer_t* tm = &win->timers[t];
            if (tm->active && now >= tm->next_fire_ms) {
                tm->next_fire_ms = now + tm->interval_ms;
                int64_t tid = tm->id;
                ttui_timer_fn fn = tm->fn;
                void* user = tm->user;

                g_ttui_in_callback++;
                fn(win, tid, user);
                g_ttui_in_callback--;
                ttui_finalize_deferred();
                fired++;
            }
        }
    }
    return fired;
}

/* ---- event loop integration (spec rev 9 §7.24, §7.25) ------------------- */

size_t ttui_poll_items(ttos_poll_item_t* out, size_t max) {
    size_t count = 0;
    for (size_t i = 0; i < TTOS_WIN_MAX_PER_PROC; ++i) {
        ttui_window_t* win = g_ttui_windows[i];
        if (win && win->open && win->handle >= 0) {
            if (out && count < max) {
                out[count].handle  = win->handle;
                out[count].kind    = TTOS_POLL_WINDOW;
                out[count].events  = TTOS_POLL_IN;
                out[count].revents = 0;
                out[count]._pad    = 0;
            }
            if (count < max) {
                count++;
            }
        }
    }
    return count;
}

int64_t ttui_next_timer_ms(void) {
    uint64_t now = ttos_uptime_ms();
    bool found = false;
    uint64_t earliest = 0;

    for (size_t i = 0; i < TTOS_WIN_MAX_PER_PROC; ++i) {
        ttui_window_t* win = g_ttui_windows[i];
        if (!win || !win->open) {
            continue;
        }
        for (size_t t = 0; t < TTUI_MAX_TIMERS; ++t) {
            if (win->timers[t].active) {
                uint64_t nf = win->timers[t].next_fire_ms;
                if (!found || nf < earliest) {
                    earliest = nf;
                    found = true;
                }
            }
        }
    }

    if (!found) {
        return -1;
    }
    if (earliest <= now) {
        return 0;
    }
    return (int64_t)(earliest - now);
}

/* ---- watches (spec rev 10 §7.26 no. 9-11) ------------------------------- */

typedef struct ttui_watch_slot {
    bool          active;
    int32_t       id;
    uint32_t      kind;
    int64_t       handle;
    uint32_t      events;
    ttui_watch_fn fn;
    void*         user;
} ttui_watch_slot_t;

static ttui_watch_slot_t g_ttui_watches[TTUI_WATCH_MAX];
static int32_t           g_ttui_next_watch_id = 1;

static bool watch_id_in_use(int32_t id) {
    for (size_t i = 0; i < TTUI_WATCH_MAX; ++i) {
        if (g_ttui_watches[i].active && g_ttui_watches[i].id == id) {
            return true;
        }
    }
    return false;
}

int32_t ttui_watch(uint32_t kind, int64_t handle, uint32_t events, ttui_watch_fn fn, void* user) {
    if (kind != TTOS_POLL_SOCKET && kind != TTOS_POLL_AI) {
        return TTOS_ERR_INVAL;
    }
    if (events == 0u || (events & ~(TTOS_POLL_IN | TTOS_POLL_OUT)) != 0u || !fn) {
        return TTOS_ERR_INVAL;
    }
    for (size_t i = 0; i < TTUI_WATCH_MAX; ++i) {
        if (!g_ttui_watches[i].active) {
            int32_t id = g_ttui_next_watch_id++;
            if (id <= 0) {
                id = 1;
                g_ttui_next_watch_id = 2;
            }
            while (watch_id_in_use(id)) {
                id++;
                if (id <= 0) id = 1;
                g_ttui_next_watch_id = id + 1;
            }
            g_ttui_watches[i].active = true;
            g_ttui_watches[i].id     = id;
            g_ttui_watches[i].kind   = kind;
            g_ttui_watches[i].handle = handle;
            g_ttui_watches[i].events = events;
            g_ttui_watches[i].fn     = fn;
            g_ttui_watches[i].user   = user;
            return id;
        }
    }
    return TTOS_ERR_LIMIT;
}

int64_t ttui_unwatch(int32_t watch_id) {
    if (watch_id <= 0) {
        return TTOS_ERR_NOENT;
    }
    for (size_t i = 0; i < TTUI_WATCH_MAX; ++i) {
        if (g_ttui_watches[i].active && g_ttui_watches[i].id == watch_id) {
            g_ttui_watches[i].active = false;
            return TTOS_OK;
        }
    }
    return TTOS_ERR_NOENT;
}

static size_t collect_watch_poll_items(ttos_poll_item_t* out, int32_t* out_ids, size_t max) {
    size_t count = 0;
    for (size_t i = 0; i < TTUI_WATCH_MAX && count < max; ++i) {
        if (g_ttui_watches[i].active) {
            out[count].handle  = g_ttui_watches[i].handle;
            out[count].kind    = g_ttui_watches[i].kind;
            out[count].events  = g_ttui_watches[i].events;
            out[count].revents = 0;
            out[count]._pad    = 0;
            out_ids[count]     = g_ttui_watches[i].id;
            count++;
        }
    }
    return count;
}

static int64_t dispatch_watch_results(const ttos_poll_item_t* items, const int32_t* wids, size_t wcount) {
    int64_t fired = 0;
    for (size_t k = 0; k < wcount; ++k) {
        uint32_t rev = items[k].revents;
        if (rev == 0u) {
            continue;
        }
        int32_t wid = wids[k];
        ttui_watch_slot_t* slot = NULL;
        for (size_t i = 0; i < TTUI_WATCH_MAX; ++i) {
            if (g_ttui_watches[i].active && g_ttui_watches[i].id == wid) {
                slot = &g_ttui_watches[i];
                break;
            }
        }
        if (!slot) {
            continue;
        }
        ttui_watch_fn fn = slot->fn;
        void* user = slot->user;
        g_ttui_in_callback++;
        fn(wid, rev, user);
        g_ttui_in_callback--;
        ttui_finalize_deferred();
        if ((rev & TTOS_POLL_NVAL) != 0u) {
            if (slot->active && slot->id == wid) {
                slot->active = false;
            }
        }
        fired++;
    }
    return fired;
}

static int64_t poll_watches_nonblock(void) {
    ttos_poll_item_t items[TTUI_WATCH_MAX];
    int32_t wids[TTUI_WATCH_MAX];
    size_t wc = collect_watch_poll_items(items, wids, TTUI_WATCH_MAX);
    if (wc == 0) {
        return 0;
    }
    int64_t pr = ttos_net_poll(items, wc, TTOS_POLL_NONBLOCK);
    if (pr <= 0) {
        return 0;
    }
    return dispatch_watch_results(items, wids, wc);
}

/* ---- public event loop API ---------------------------------------------- */

int64_t ttui_pump(int64_t timeout_ms) {
    if (g_ttui_in_callback > 0) {
        return TTOS_ERR_INVAL;
    }

    ttui_flush_all_dirty();

    int64_t handled = drain_all_events();
    handled += fire_due_timers();
    handled += poll_watches_nonblock();
    ttui_flush_all_dirty();

    if (handled > 0 || timeout_ms == 0) {
        return handled;
    }

    uint64_t start_ms = ttos_uptime_ms();
    bool has_deadline = (timeout_ms > 0);
    uint64_t deadline_ms = has_deadline ? (start_ms + (uint64_t)timeout_ms) : 0;

    for (;;) {
        ttos_poll_item_t items[TTOS_WIN_MAX_PER_PROC + TTUI_WATCH_MAX];
        int32_t wids[TTUI_WATCH_MAX];
        size_t nw = ttui_poll_items(items, TTOS_WIN_MAX_PER_PROC);
        size_t wc = collect_watch_poll_items(items + nw, wids, TTUI_WATCH_MAX);
        size_t n = nw + wc;
        if (n == 0) {
            break;
        }

        int64_t wait_ms = ttui_next_timer_ms();
        if (has_deadline) {
            uint64_t now = ttos_uptime_ms();
            if (now >= deadline_ms) {
                break;
            }
            int64_t rem = (int64_t)(deadline_ms - now);
            if (wait_ms < 0 || rem < wait_ms) {
                wait_ms = rem;
            }
        }

        if (wait_ms == 0) {
            handled += drain_all_events();
            handled += fire_due_timers();
            handled += poll_watches_nonblock();
            ttui_flush_all_dirty();
            break;
        }

        int64_t poll_to = (wait_ms > 600000) ? 600000 : wait_ms;
        int64_t pr = ttos_net_poll(items, n, poll_to);

        handled += drain_all_events();
        handled += fire_due_timers();
        if (pr > 0 && wc > 0) {
            handled += dispatch_watch_results(items + nw, wids, wc);
        }
        ttui_flush_all_dirty();
        if (handled > 0 || wait_ms <= 600000) {
            break;
        }
    }

    return handled;
}

int64_t ttui_run(ttui_window_t* win) {
    if (g_ttui_in_callback > 0) {
        return TTOS_ERR_INVAL;
    }
    if (!win || !win->open) {
        return TTOS_ERR_BADF;
    }

    ttui_flush_all_dirty();

    while (win->open) {
        int64_t wait_ms = ttui_next_timer_ms();
        int64_t r = ttui_pump(wait_ms);
        if (r < 0) {
            return r;
        }
    }
    return TTOS_OK;
}
