/*
 * TTOS 1.0 - TT-UI event dispatch, focus, timers & main loop
 */
#include "ttui_internal.h"

static bool point_in_widget(const ttui_widget_t* w, int32_t x, int32_t y) {
    return (x >= w->x && y >= w->y && x < w->x + w->w && y < w->y + w->h);
}

static ttui_widget_t* hit_test(ttui_window_t* win, int32_t x, int32_t y) {
    for (size_t i = win->widget_count; i > 0; --i) {
        ttui_widget_t* w = &win->widgets[i - 1];
        if (w->visible && point_in_widget(w, x, y)) {
            return w;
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
        if (ttui_widget_is_focusable(&win->widgets[i])) {
            if (win->widgets[i].id == win->focused_id) {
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

static size_t input_cursor_from_x(const ttui_widget_t* w, int32_t click_x) {
    int32_t rel_px = (click_x - (w->x + 6)) + w->scroll_x;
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
    ttui_textbox_thumb_rect(w, &track_y, &track_h, &thumb_y, &thumb_h);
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
    if (!w || !w->on_mouse || !w->visible || !w->enabled) {
        return;
    }
    ttos_event_t cev = *ev;
    cev.x -= w->x;
    cev.y -= w->y;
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

    if (ev->key == TTOS_KEY_LEFT) {
        size_t np = ttui_utf8_prev_char(w->text, w->cursor);
        if (np != w->cursor) {
            w->cursor = np;
            ttui_input_ensure_visible(w);
            ttui_mark_widget_dirty(win, w);
        }
        return true;
    }
    if (ev->key == TTOS_KEY_RIGHT) {
        size_t np = ttui_utf8_next_char(w->text, len, w->cursor);
        if (np != w->cursor) {
            w->cursor = np;
            ttui_input_ensure_visible(w);
            ttui_mark_widget_dirty(win, w);
        }
        return true;
    }
    if (ev->key == TTOS_KEY_HOME) {
        if (w->cursor != 0) {
            w->cursor = 0;
            ttui_input_ensure_visible(w);
            ttui_mark_widget_dirty(win, w);
        }
        return true;
    }
    if (ev->key == TTOS_KEY_END) {
        if (w->cursor != len) {
            w->cursor = len;
            ttui_input_ensure_visible(w);
            ttui_mark_widget_dirty(win, w);
        }
        return true;
    }
    if (ev->key == TTOS_KEY_BACKSPACE) {
        if (w->cursor > 0) {
            size_t prev = ttui_utf8_prev_char(w->text, w->cursor);
            memmove(w->text + prev, w->text + w->cursor, len - w->cursor + 1);
            w->cursor = prev;
            ttui_input_ensure_visible(w);
            ttui_mark_widget_dirty(win, w);
        }
        return true;
    }
    if (ev->key == TTOS_KEY_DELETE) {
        if (w->cursor < len) {
            size_t next = ttui_utf8_next_char(w->text, len, w->cursor);
            memmove(w->text + w->cursor, w->text + next, len - next + 1);
            ttui_input_ensure_visible(w);
            ttui_mark_widget_dirty(win, w);
        }
        return true;
    }
    if (ev->key == TTOS_KEY_ENTER) {
        invoke_event_cb(win, w);
        return true;
    }
    if (ev->ch >= 0x20 && ev->ch <= 0x7E &&
        (ev->mods & (TTOS_MOD_CTRL | TTOS_MOD_ALT)) == 0) {
        if (len < TTUI_TEXT_MAX) {
            memmove(w->text + w->cursor + 1, w->text + w->cursor, len - w->cursor + 1);
            w->text[w->cursor] = (char)ev->ch;
            w->cursor++;
            ttui_input_ensure_visible(w);
            ttui_mark_widget_dirty(win, w);
        }
        return true;
    }
    return false;
}

static void dispatch_event(ttui_window_t* win, const ttos_event_t* ev) {
    if (!win || !win->open || !ev) {
        return;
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
            break;

        case TTOS_EV_MOUSE_DOWN: {
            ttui_widget_t* hit = hit_test(win, ev->x, ev->y);
            if (!hit) {
                set_focus_internal(win, 0);
                break;
            }
            if (!hit->enabled) {
                set_focus_internal(win, 0);
                break;
            }

            if (hit->kind == TTUI_BUTTON) {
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
                    hit->cursor = input_cursor_from_x(hit, ev->x);
                    ttui_input_ensure_visible(hit);
                    ttui_mark_widget_dirty(win, hit);
                }
            } else if (hit->kind == TTUI_TEXTBOX) {
                set_focus_internal(win, 0);
                int32_t sb_x = hit->x + hit->w - TTUI_SCROLLBAR_W - 1;
                if ((ev->buttons & TTOS_BTN_LEFT) && ev->x >= sb_x) {
                    int32_t track_y = 0, track_h = 0, thumb_y = 0, thumb_h = 0;
                    ttui_textbox_thumb_rect(hit, &track_y, &track_h, &thumb_y, &thumb_h);
                    if (ev->y >= thumb_y && ev->y < thumb_y + thumb_h) {
                        win->sb_drag_id = hit->id;
                        win->sb_drag_offset = ev->y - thumb_y;
                    } else {
                        /* Click on track jumps thumb center to click y and starts dragging */
                        win->sb_drag_id = hit->id;
                        win->sb_drag_offset = thumb_h / 2;
                        textbox_scroll_to_thumb_y(win, hit, ev->y - win->sb_drag_offset);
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
                    ttui_widget_t* tb = ttui_find_widget(win, win->sb_drag_id);
                    if (tb && tb->visible && tb->enabled) {
                        textbox_scroll_to_thumb_y(win, tb, ev->y - win->sb_drag_offset);
                    }
                } else {
                    win->sb_drag_id = 0;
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
            if (win->pressed_id != 0) {
                ttui_id_t pid = win->pressed_id;
                win->pressed_id = 0;
                ttui_widget_t* pw = ttui_find_widget(win, pid);
                if (pw) {
                    ttui_mark_widget_dirty(win, pw);
                    if (pw->visible && pw->enabled && point_in_widget(pw, ev->x, ev->y)) {
                        if (pw->kind == TTUI_BUTTON) {
                            invoke_event_cb(win, pw);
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
            if (ev->key == TTOS_KEY_TAB) {
                if (cycle_focus(win, (ev->mods & TTOS_MOD_SHIFT) != 0)) {
                    break;
                }
            }

            bool consumed = false;
            if (win->focused_id != 0) {
                ttui_widget_t* fw = ttui_find_widget(win, win->focused_id);
                if (fw && fw->visible && fw->enabled) {
                    if (fw->kind == TTUI_BUTTON) {
                        if (ev->key == TTOS_KEY_ENTER || ev->ch == ' ') {
                            invoke_event_cb(win, fw);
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
        /* Bound per-window drain to queue capacity to avoid starvation */
        for (int n = 0; n < TTOS_WIN_EVENT_QUEUE && win->open; ++n) {
            ttos_event_t ev;
            memset(&ev, 0, sizeof(ev));
            int64_t rc = ttos_win_poll(win->handle, &ev, TTOS_POLL_NONBLOCK);
            if (rc <= 0) {
                break;
            }
            dispatch_event(win, &ev);
            handled++;
            /* Re-validate slot in case callback destroyed the window */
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
                /* Skip missed periods: schedule next fire relative to now */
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

/* Returns ms until next active timer across all open windows, or TTOS_POLL_INFINITE if none. */
static int64_t next_timer_wait_ms(uint64_t now) {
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
        return TTOS_POLL_INFINITE;
    }
    if (earliest <= now) {
        return 0;
    }
    return (int64_t)(earliest - now);
}

static size_t count_open_windows(ttui_window_t** out_single) {
    size_t count = 0;
    ttui_window_t* first = NULL;
    for (size_t i = 0; i < TTOS_WIN_MAX_PER_PROC; ++i) {
        if (g_ttui_windows[i] && g_ttui_windows[i]->open) {
            if (!first) {
                first = g_ttui_windows[i];
            }
            count++;
        }
    }
    if (out_single) {
        *out_single = first;
    }
    return count;
}

/* ---- public event loop API ---------------------------------------------- */

int64_t ttui_pump(int64_t timeout_ms) {
    if (g_ttui_in_callback > 0) {
        return TTOS_ERR_INVAL;
    }

    /* Flush any pending initial/dirty rendering before polling/waiting */
    ttui_flush_all_dirty();

    int64_t handled = drain_all_events();
    handled += fire_due_timers();
    ttui_flush_all_dirty();

    if (handled > 0 || timeout_ms == 0) {
        return handled;
    }

    uint64_t start_ms = ttos_uptime_ms();
    bool has_deadline = (timeout_ms > 0);
    uint64_t deadline_ms = has_deadline ? (start_ms + (uint64_t)timeout_ms) : 0;

    for (;;) {
        ttui_window_t* single = NULL;
        size_t open_count = count_open_windows(&single);
        if (open_count == 0) {
            break;
        }

        uint64_t now = ttos_uptime_ms();
        int64_t wait_ms = next_timer_wait_ms(now);

        if (has_deadline) {
            if (now >= deadline_ms) {
                break;
            }
            int64_t rem = (int64_t)(deadline_ms - now);
            if (wait_ms == TTOS_POLL_INFINITE || rem < wait_ms) {
                wait_ms = rem;
            }
        }

        if (wait_ms == 0) {
            handled += drain_all_events();
            handled += fire_due_timers();
            ttui_flush_all_dirty();
            break;
        }

        if (open_count == 1 && single) {
            ttos_event_t ev;
            memset(&ev, 0, sizeof(ev));
            int64_t rc = ttos_win_poll(single->handle, &ev, wait_ms);
            if (rc == 1) {
                dispatch_event(single, &ev);
                handled++;
            }
            handled += drain_all_events();
            handled += fire_due_timers();
            ttui_flush_all_dirty();
            break;
        } else {
            /* Multiple open windows: sleep in <= 10 ms slices without busy-wait */
            uint64_t step = (wait_ms == TTOS_POLL_INFINITE || wait_ms > 10) ? 10u : (uint64_t)wait_ms;
            ttos_sleep_ms(step);
            handled += drain_all_events();
            handled += fire_due_timers();
            ttui_flush_all_dirty();
            if (handled > 0) {
                break;
            }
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
        uint64_t now = ttos_uptime_ms();
        int64_t wait_ms = next_timer_wait_ms(now);
        int64_t r = ttui_pump(wait_ms);
        if (r < 0) {
            return r;
        }
    }
    return TTOS_OK;
}
