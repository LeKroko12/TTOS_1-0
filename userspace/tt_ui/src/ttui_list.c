/*
 * TTOS 1.0 - TT-UI list/table, tabs & scroll area widgets (spec rev 9 §7.24)
 */
#include "ttui_internal.h"

static void copy_cell_text(char dst[TTUI_CELL_MAX + 1], const char* src) {
    if (!src) {
        dst[0] = '\0';
        return;
    }
    size_t slen = strlen(src);
    size_t n = ttui_utf8_truncate_boundary(src, slen, TTUI_CELL_MAX);
    if (n > 0) {
        memcpy(dst, src, n);
    }
    dst[n] = '\0';
}

static void copy_short_label(char dst[64], const char* src) {
    if (!src) {
        dst[0] = '\0';
        return;
    }
    size_t slen = strlen(src);
    size_t n = ttui_utf8_truncate_boundary(src, slen, 63);
    if (n > 0) {
        memcpy(dst, src, n);
    }
    dst[n] = '\0';
}

void ttui_list_free(ttui_list_data_t* ld) {
    if (!ld) {
        return;
    }
    if (ld->rows) {
        free(ld->rows);
        ld->rows = NULL;
    }
    free(ld);
}

int32_t ttui_list_visible_rows(const ttui_widget_t* w) {
    if (!w || !w->list) {
        return 1;
    }
    int32_t header_h = (w->list->col_count > 0) ? TTUI_LIST_HEADER_H : 0;
    int32_t avail_h = w->h - 2 - header_h;
    int32_t vis = avail_h / TTUI_LIST_ROW_H;
    return (vis < 1) ? 1 : vis;
}

void ttui_list_clamp_scroll(const ttui_widget_t* w) {
    if (!w || !w->list) {
        return;
    }
    int32_t vis = ttui_list_visible_rows(w);
    int32_t max_scroll = (w->list->row_count > vis) ? (w->list->row_count - vis) : 0;
    if (w->list->scroll_row < 0) {
        w->list->scroll_row = 0;
    }
    if (w->list->scroll_row > max_scroll) {
        w->list->scroll_row = max_scroll;
    }
}

void ttui_list_ensure_visible(ttui_widget_t* w, int32_t row) {
    if (!w || !w->list || row < 0 || row >= w->list->row_count) {
        return;
    }
    int32_t vis = ttui_list_visible_rows(w);
    if (row < w->list->scroll_row) {
        w->list->scroll_row = row;
    } else if (row >= w->list->scroll_row + vis) {
        w->list->scroll_row = row - vis + 1;
    }
    ttui_list_clamp_scroll(w);
}

void ttui_list_thumb_rect(const ttui_window_t* win, const ttui_widget_t* w,
                          int32_t* out_track_y, int32_t* out_track_h,
                          int32_t* out_thumb_y, int32_t* out_thumb_h) {
    int32_t ax = 0, ay = 0;
    ttui_widget_abs_rect(win, w, &ax, &ay, NULL, NULL, NULL, NULL);
    int32_t header_h = (w->list && w->list->col_count > 0) ? TTUI_LIST_HEADER_H : 0;
    int32_t track_y = ay + 1 + header_h + 1;
    int32_t track_h = w->h - 2 - header_h - 2;
    if (track_h < 4) track_h = 4;

    int32_t vis = ttui_list_visible_rows(w);
    int32_t total = w->list ? w->list->row_count : 0;
    int32_t thumb_h = track_h;
    int32_t thumb_y = track_y;

    if (total > vis && total > 0) {
        thumb_h = (track_h * vis) / total;
        if (thumb_h < 16) thumb_h = 16;
        if (thumb_h > track_h) thumb_h = track_h;
        int32_t max_scroll = total - vis;
        int32_t clamped = w->list->scroll_row;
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

void ttui_list_scroll_to_thumb_y(ttui_window_t* win, ttui_widget_t* w, int32_t desired_thumb_y) {
    if (!win || !w || !w->list) {
        return;
    }
    int32_t vis = ttui_list_visible_rows(w);
    int32_t total = w->list->row_count;
    if (total <= vis) {
        if (w->list->scroll_row != 0) {
            w->list->scroll_row = 0;
            ttui_mark_widget_dirty(win, w);
        }
        return;
    }
    int32_t track_y = 0, track_h = 0, thumb_y = 0, thumb_h = 0;
    ttui_list_thumb_rect(win, w, &track_y, &track_h, &thumb_y, &thumb_h);
    int32_t travel = track_h - thumb_h;
    int32_t max_scroll = total - vis;
    int32_t new_scroll = 0;
    if (travel > 0) {
        int32_t rel = desired_thumb_y - track_y;
        if (rel < 0) rel = 0;
        if (rel > travel) rel = travel;
        new_scroll = (rel * max_scroll + travel / 2) / travel;
    }
    if (new_scroll < 0) new_scroll = 0;
    if (new_scroll > max_scroll) new_scroll = max_scroll;
    if (new_scroll != w->list->scroll_row) {
        w->list->scroll_row = new_scroll;
        ttui_mark_widget_dirty(win, w);
    }
}

static void invoke_list_cb(ttui_window_t* win, ttui_widget_t* w, ttui_list_fn fn, void* user, int32_t row) {
    if (!fn || !win || !w) {
        return;
    }
    ttui_id_t id = w->id;
    g_ttui_in_callback++;
    fn(win, id, row, user);
    g_ttui_in_callback--;
    ttui_finalize_deferred();
}

void ttui_list_handle_mouse_down(ttui_window_t* win, ttui_widget_t* w,
                                 int32_t abs_x, int32_t abs_y, uint16_t buttons) {
    if (!win || !w || !w->list) {
        return;
    }
    ttui_list_data_t* ld = w->list;
    int32_t ax = 0, ay = 0;
    ttui_widget_abs_rect(win, w, &ax, &ay, NULL, NULL, NULL, NULL);

    int32_t header_h = (ld->col_count > 0) ? TTUI_LIST_HEADER_H : 0;
    int32_t sb_x = ax + w->w - TTUI_SCROLLBAR_W - 1;

    /* Scrollbar hit */
    if ((buttons & TTOS_BTN_LEFT) && abs_x >= sb_x && abs_y >= ay + 1 + header_h) {
        int32_t track_y = 0, track_h = 0, thumb_y = 0, thumb_h = 0;
        ttui_list_thumb_rect(win, w, &track_y, &track_h, &thumb_y, &thumb_h);
        if (abs_y >= thumb_y && abs_y < thumb_y + thumb_h) {
            win->sb_drag_id = w->id;
            win->sb_drag_offset = abs_y - thumb_y;
        } else {
            win->sb_drag_id = w->id;
            win->sb_drag_offset = thumb_h / 2;
            ttui_list_scroll_to_thumb_y(win, w, abs_y - win->sb_drag_offset);
        }
        return;
    }

    /* Header click -> sort by column */
    if ((buttons & TTOS_BTN_LEFT) && header_h > 0 &&
        abs_y >= ay + 1 && abs_y < ay + 1 + header_h) {
        int32_t cx = ax + 1;
        int32_t body_w = w->w - 2 - TTUI_SCROLLBAR_W;
        for (int32_t c = 0; c < ld->col_count; ++c) {
            int32_t cw = ld->col_widths[c];
            if (cw <= 0 || c == ld->col_count - 1) {
                int32_t rem = (ax + 1 + body_w) - cx;
                if (cw <= 0 || c == ld->col_count - 1) {
                    cw = (rem > 0) ? rem : 0;
                }
            }
            if (abs_x >= cx && abs_x < cx + cw) {
                bool asc = (ld->sort_col == c) ? !ld->sort_asc : true;
                ttui_list_sort(win, w->id, c, asc);
                return;
            }
            cx += cw;
        }
        return;
    }

    /* Row hit */
    int32_t body_y = ay + 1 + header_h;
    if (abs_y < body_y) {
        return;
    }
    int32_t row = ld->scroll_row + (abs_y - body_y) / TTUI_LIST_ROW_H;
    if (row < 0 || row >= ld->row_count) {
        return;
    }

    bool changed = (ld->selected != row);
    ld->selected = row;
    ttui_mark_widget_dirty(win, w);

    if (buttons & TTOS_BTN_RIGHT) {
        if (changed && ld->on_select) {
            invoke_list_cb(win, w, ld->on_select, ld->user, row);
        }
        if (win->open && ld->on_context) {
            invoke_list_cb(win, w, ld->on_context, ld->context_user, row);
        }
        return;
    }

    if (buttons & TTOS_BTN_LEFT) {
        uint64_t now = ttos_uptime_ms();
        bool dbl = (ld->last_click_row == row &&
                    ld->last_click_ms != 0 &&
                    now >= ld->last_click_ms &&
                    (now - ld->last_click_ms) <= 400u);
        ld->last_click_ms = dbl ? 0u : now;
        ld->last_click_row = row;

        if (changed && ld->on_select) {
            invoke_list_cb(win, w, ld->on_select, ld->user, row);
        }
        if (dbl && win->open && ld->on_activate) {
            invoke_list_cb(win, w, ld->on_activate, ld->user, row);
        }
    }
}

bool ttui_list_handle_key(ttui_window_t* win, ttui_widget_t* w, const ttos_event_t* ev) {
    if (!win || !w || !w->list || !ev) {
        return false;
    }
    ttui_list_data_t* ld = w->list;
    if (ld->row_count == 0) {
        return false;
    }

    int32_t vis = ttui_list_visible_rows(w);
    int32_t next = ld->selected;
    bool nav = false;

    if (ev->key == TTOS_KEY_UP) {
        next = (next <= 0) ? 0 : (next - 1);
        nav = true;
    } else if (ev->key == TTOS_KEY_DOWN) {
        next = (next < 0) ? 0 : (next + 1);
        if (next >= ld->row_count) next = ld->row_count - 1;
        nav = true;
    } else if (ev->key == TTOS_KEY_PAGE_UP) {
        next = (next < 0) ? 0 : (next - vis);
        if (next < 0) next = 0;
        nav = true;
    } else if (ev->key == TTOS_KEY_PAGE_DOWN) {
        next = (next < 0) ? 0 : (next + vis);
        if (next >= ld->row_count) next = ld->row_count - 1;
        nav = true;
    } else if (ev->key == TTOS_KEY_HOME) {
        next = 0;
        nav = true;
    } else if (ev->key == TTOS_KEY_END) {
        next = ld->row_count - 1;
        nav = true;
    } else if (ev->key == TTOS_KEY_ENTER) {
        if (ld->selected >= 0 && ld->selected < ld->row_count && ld->on_activate) {
            invoke_list_cb(win, w, ld->on_activate, ld->user, ld->selected);
            return true;
        }
        return false;
    }

    if (nav) {
        if (next != ld->selected) {
            ld->selected = next;
            ttui_list_ensure_visible(w, next);
            ttui_mark_widget_dirty(win, w);
            if (ld->on_select) {
                invoke_list_cb(win, w, ld->on_select, ld->user, next);
            }
        }
        return true;
    }
    return false;
}

void ttui_list_handle_wheel(ttui_window_t* win, ttui_widget_t* w, int32_t steps) {
    if (!win || !w || !w->list || steps == 0) {
        return;
    }
    int32_t old = w->list->scroll_row;
    w->list->scroll_row -= steps * 3;
    ttui_list_clamp_scroll(w);
    if (w->list->scroll_row != old) {
        ttui_mark_widget_dirty(win, w);
    }
}

/* ---- numeric/case-insensitive comparison for ttui_list_sort ------------- */

typedef struct parsed_num {
    bool     neg;
    uint64_t int_part;
    uint64_t frac_part;
    int      frac_digits;
} parsed_num_t;

static bool parse_decimal_cell(const char* s, parsed_num_t* out) {
    if (!s || !*s) {
        return false;
    }
    while (*s == ' ') s++;
    bool neg = false;
    if (*s == '-') {
        neg = true;
        s++;
    } else if (*s == '+') {
        s++;
    }
    if (*s < '0' || *s > '9') {
        return false;
    }
    uint64_t ip = 0;
    while (*s >= '0' && *s <= '9') {
        ip = ip * 10u + (uint64_t)(*s - '0');
        s++;
    }
    uint64_t fp = 0;
    int fd = 0;
    if (*s == '.') {
        s++;
        if (*s < '0' || *s > '9') {
            return false;
        }
        while (*s >= '0' && *s <= '9') {
            if (fd < 9) {
                fp = fp * 10u + (uint64_t)(*s - '0');
                fd++;
            }
            s++;
        }
    }
    /* Must end at NUL or space (optional unit after space) */
    if (*s != '\0' && *s != ' ') {
        return false;
    }
    while (fd < 9) {
        fp *= 10u;
        fd++;
    }
    if (ip == 0 && fp == 0) {
        neg = false;
    }
    out->neg = neg;
    out->int_part = ip;
    out->frac_part = fp;
    out->frac_digits = fd;
    return true;
}

static int compare_cells(const char* a, const char* b) {
    parsed_num_t na, nb;
    if (parse_decimal_cell(a, &na) && parse_decimal_cell(b, &nb)) {
        if (na.neg != nb.neg) {
            return na.neg ? -1 : 1;
        }
        int cmp = 0;
        if (na.int_part < nb.int_part) cmp = -1;
        else if (na.int_part > nb.int_part) cmp = 1;
        else if (na.frac_part < nb.frac_part) cmp = -1;
        else if (na.frac_part > nb.frac_part) cmp = 1;
        return na.neg ? -cmp : cmp;
    }

    while (*a && *b) {
        unsigned char ca = (unsigned char)*a++;
        unsigned char cb = (unsigned char)*b++;
        if (ca >= 'A' && ca <= 'Z') ca = (unsigned char)(ca - 'A' + 'a');
        if (cb >= 'A' && cb <= 'Z') cb = (unsigned char)(cb - 'A' + 'a');
        if (ca != cb) {
            return (ca < cb) ? -1 : 1;
        }
    }
    if (*a == *b) return 0;
    return (*a == '\0') ? -1 : 1;
}

/* ---- public List API ---------------------------------------------------- */

static ttui_widget_t* find_list_widget(ttui_window_t* win, ttui_id_t id, int64_t* err) {
    if (!win || !win->open) {
        *err = TTOS_ERR_BADF;
        return NULL;
    }
    ttui_widget_t* w = ttui_find_widget(win, id);
    if (!w) {
        *err = TTOS_ERR_BADF;
        return NULL;
    }
    if (w->kind != TTUI_LIST || !w->list) {
        *err = TTOS_ERR_INVAL;
        return NULL;
    }
    return w;
}

static const ttui_widget_t* find_list_widget_const(const ttui_window_t* win, ttui_id_t id, int64_t* err) {
    if (!win || !win->open) {
        *err = TTOS_ERR_BADF;
        return NULL;
    }
    const ttui_widget_t* w = ttui_find_widget_const(win, id);
    if (!w) {
        *err = TTOS_ERR_BADF;
        return NULL;
    }
    if (w->kind != TTUI_LIST || !w->list) {
        *err = TTOS_ERR_INVAL;
        return NULL;
    }
    return w;
}

ttui_id_t ttui_add_list(ttui_window_t* win, int32_t x, int32_t y, int32_t width, int32_t height,
                        ttui_list_fn on_select, ttui_list_fn on_activate, void* user) {
    if (width <= 0 || height <= 0) {
        return TTOS_ERR_INVAL;
    }
    if (!win || !win->open) {
        return TTOS_ERR_BADF;
    }
    if (win->widget_count >= TTUI_MAX_WIDGETS) {
        return TTOS_ERR_LIMIT;
    }
    ttui_list_data_t* ld = (ttui_list_data_t*)calloc(1, sizeof(ttui_list_data_t));
    if (!ld) {
        return TTOS_ERR_NOMEM;
    }
    ld->selected = -1;
    ld->sort_col = -1;
    ld->sort_asc = true;
    ld->on_select = on_select;
    ld->on_activate = on_activate;
    ld->user = user;
    ld->last_click_row = -1;

    ttui_id_t err = TTOS_OK;
    ttui_widget_t* w = ttui_alloc_widget_internal(win, TTUI_LIST, x, y, width, height, &err);
    if (!w) {
        free(ld);
        return err;
    }
    w->list = ld;
    ttui_mark_widget_dirty(win, w);
    return w->id;
}

int64_t ttui_list_set_columns(ttui_window_t* win, ttui_id_t id, const char* const* titles,
                              const int32_t* widths, int32_t count) {
    int64_t err = TTOS_OK;
    ttui_widget_t* w = find_list_widget(win, id, &err);
    if (!w) return err;
    if (count < 0 || count > TTUI_LIST_MAX_COLS) {
        return TTOS_ERR_INVAL;
    }
    ttui_list_data_t* ld = w->list;
    ld->col_count = count;
    for (int32_t i = 0; i < count; ++i) {
        copy_short_label(ld->col_titles[i], (titles && titles[i]) ? titles[i] : "");
        ld->col_widths[i] = (widths && widths[i] > 0) ? widths[i] : 0;
    }
    ld->sort_col = -1;
    ttui_list_clamp_scroll(w);
    ttui_mark_widget_dirty(win, w);
    return TTOS_OK;
}

int64_t ttui_list_add_row(ttui_window_t* win, ttui_id_t id, const char* const* cells, int64_t data) {
    int64_t err = TTOS_OK;
    ttui_widget_t* w = find_list_widget(win, id, &err);
    if (!w) return err;
    ttui_list_data_t* ld = w->list;
    if (ld->row_count >= TTUI_LIST_MAX_ROWS) {
        return TTOS_ERR_LIMIT;
    }
    if (ld->row_count >= ld->row_cap) {
        int32_t new_cap = (ld->row_cap == 0) ? 32 : (ld->row_cap * 2);
        if (new_cap > TTUI_LIST_MAX_ROWS) {
            new_cap = TTUI_LIST_MAX_ROWS;
        }
        ttui_list_row_t* nr = (ttui_list_row_t*)realloc(ld->rows, (size_t)new_cap * sizeof(ttui_list_row_t));
        if (!nr) {
            return TTOS_ERR_NOMEM;
        }
        ld->rows = nr;
        ld->row_cap = new_cap;
    }

    int32_t idx = ld->row_count++;
    ttui_list_row_t* r = &ld->rows[idx];
    memset(r, 0, sizeof(*r));
    r->data = data;

    int32_t cols = (ld->col_count > 0) ? ld->col_count : 1;
    if (cells) {
        for (int32_t c = 0; c < cols; ++c) {
            copy_cell_text(r->cells[c], cells[c]);
        }
    }
    ttui_mark_widget_dirty(win, w);
    return idx;
}

int64_t ttui_list_set_cell(ttui_window_t* win, ttui_id_t id, int32_t row, int32_t col, const char* text) {
    int64_t err = TTOS_OK;
    ttui_widget_t* w = find_list_widget(win, id, &err);
    if (!w) return err;
    ttui_list_data_t* ld = w->list;
    int32_t cols = (ld->col_count > 0) ? ld->col_count : 1;
    if (row < 0 || row >= ld->row_count || col < 0 || col >= cols) {
        return TTOS_ERR_INVAL;
    }
    copy_cell_text(ld->rows[row].cells[col], text);
    ttui_mark_widget_dirty(win, w);
    return TTOS_OK;
}

int64_t ttui_list_get_cell(const ttui_window_t* win, ttui_id_t id, int32_t row, int32_t col,
                           char* buf, size_t cap) {
    int64_t err = TTOS_OK;
    const ttui_widget_t* w = find_list_widget_const(win, id, &err);
    if (!w) return err;
    const ttui_list_data_t* ld = w->list;
    int32_t cols = (ld->col_count > 0) ? ld->col_count : 1;
    if (row < 0 || row >= ld->row_count || col < 0 || col >= cols) {
        return TTOS_ERR_INVAL;
    }
    if (!buf && cap > 0) {
        return TTOS_ERR_INVAL;
    }
    const char* src = ld->rows[row].cells[col];
    size_t len = strlen(src);
    if (buf && cap > 0) {
        size_t cn = (len < cap - 1) ? len : (cap - 1);
        if (cn > 0) memcpy(buf, src, cn);
        buf[cn] = '\0';
    }
    return (int64_t)len;
}

int64_t ttui_list_get_data(const ttui_window_t* win, ttui_id_t id, int32_t row, int64_t* out) {
    int64_t err = TTOS_OK;
    const ttui_widget_t* w = find_list_widget_const(win, id, &err);
    if (!w) return err;
    if (!out || row < 0 || row >= w->list->row_count) {
        return TTOS_ERR_INVAL;
    }
    *out = w->list->rows[row].data;
    return TTOS_OK;
}

int64_t ttui_list_remove_row(ttui_window_t* win, ttui_id_t id, int32_t row) {
    int64_t err = TTOS_OK;
    ttui_widget_t* w = find_list_widget(win, id, &err);
    if (!w) return err;
    ttui_list_data_t* ld = w->list;
    if (row < 0 || row >= ld->row_count) {
        return TTOS_ERR_INVAL;
    }
    if (row + 1 < ld->row_count) {
        memmove(&ld->rows[row], &ld->rows[row + 1],
                (size_t)(ld->row_count - row - 1) * sizeof(ttui_list_row_t));
    }
    ld->row_count--;
    if (ld->selected == row) {
        ld->selected = -1;
    } else if (ld->selected > row) {
        ld->selected--;
    }
    ttui_list_clamp_scroll(w);
    ttui_mark_widget_dirty(win, w);
    return TTOS_OK;
}

int64_t ttui_list_clear(ttui_window_t* win, ttui_id_t id) {
    int64_t err = TTOS_OK;
    ttui_widget_t* w = find_list_widget(win, id, &err);
    if (!w) return err;
    w->list->row_count = 0;
    w->list->selected = -1;
    w->list->scroll_row = 0;
    w->list->last_click_row = -1;
    ttui_mark_widget_dirty(win, w);
    return TTOS_OK;
}

int64_t ttui_list_count(const ttui_window_t* win, ttui_id_t id) {
    int64_t err = TTOS_OK;
    const ttui_widget_t* w = find_list_widget_const(win, id, &err);
    if (!w) return err;
    return w->list->row_count;
}

int64_t ttui_list_selected(const ttui_window_t* win, ttui_id_t id) {
    int64_t err = TTOS_OK;
    const ttui_widget_t* w = find_list_widget_const(win, id, &err);
    if (!w) return err;
    if (w->list->selected < 0 || w->list->selected >= w->list->row_count) {
        return TTOS_ERR_NOENT;
    }
    return w->list->selected;
}

int64_t ttui_list_select(ttui_window_t* win, ttui_id_t id, int32_t row) {
    int64_t err = TTOS_OK;
    ttui_widget_t* w = find_list_widget(win, id, &err);
    if (!w) return err;
    if (row < -1 || row >= w->list->row_count) {
        return TTOS_ERR_INVAL;
    }
    w->list->selected = row;
    if (row >= 0) {
        ttui_list_ensure_visible(w, row);
    }
    ttui_mark_widget_dirty(win, w);
    return TTOS_OK;
}

int64_t ttui_list_sort(ttui_window_t* win, ttui_id_t id, int32_t col, bool ascending) {
    int64_t err = TTOS_OK;
    ttui_widget_t* w = find_list_widget(win, id, &err);
    if (!w) return err;
    ttui_list_data_t* ld = w->list;
    int32_t cols = (ld->col_count > 0) ? ld->col_count : 1;
    if (col < 0 || col >= cols) {
        return TTOS_ERR_INVAL;
    }
    ld->sort_col = col;
    ld->sort_asc = ascending;

    if (ld->row_count > 1) {
        /* Insertion/shell sort using heap temp row (avoid putting 1KB row on stack) */
        ttui_list_row_t* tmp = (ttui_list_row_t*)malloc(sizeof(ttui_list_row_t));
        if (!tmp) {
            return TTOS_ERR_NOMEM;
        }
        int32_t sel_idx = ld->selected;
        for (int32_t i = 1; i < ld->row_count; ++i) {
            *tmp = ld->rows[i];
            bool moving_sel = (i == sel_idx);
            int32_t j = i - 1;
            while (j >= 0) {
                int cmp = compare_cells(ld->rows[j].cells[col], tmp->cells[col]);
                if (!ascending) cmp = -cmp;
                if (cmp <= 0) {
                    break;
                }
                ld->rows[j + 1] = ld->rows[j];
                if (j == sel_idx) {
                    sel_idx = j + 1;
                }
                j--;
            }
            ld->rows[j + 1] = *tmp;
            if (moving_sel) {
                sel_idx = j + 1;
            }
        }
        ld->selected = sel_idx;
        free(tmp);
    }

    ttui_mark_widget_dirty(win, w);
    return TTOS_OK;
}

int64_t ttui_list_on_context(ttui_window_t* win, ttui_id_t id, ttui_list_fn fn, void* user) {
    int64_t err = TTOS_OK;
    ttui_widget_t* w = find_list_widget(win, id, &err);
    if (!w) return err;
    w->list->on_context = fn;
    w->list->context_user = user;
    return TTOS_OK;
}

/* ---- public Tabs & Scroll API ------------------------------------------- */

ttui_id_t ttui_add_tabs(ttui_window_t* win, int32_t x, int32_t y, int32_t width, int32_t height,
                        const char* const* labels, int32_t count, ttui_event_fn on_change, void* user) {
    if (width <= 0 || height <= TTUI_TABS_BAR_H || count <= 0 || count > TTUI_TABS_MAX) {
        return TTOS_ERR_INVAL;
    }
    if (!win || !win->open) {
        return TTOS_ERR_BADF;
    }
    if (win->widget_count >= TTUI_MAX_WIDGETS) {
        return TTOS_ERR_LIMIT;
    }
    ttui_tabs_data_t* td = (ttui_tabs_data_t*)calloc(1, sizeof(ttui_tabs_data_t));
    if (!td) {
        return TTOS_ERR_NOMEM;
    }
    td->count = count;
    for (int32_t i = 0; i < count; ++i) {
        copy_short_label(td->labels[i], (labels && labels[i]) ? labels[i] : "");
    }

    ttui_id_t err = TTOS_OK;
    ttui_widget_t* w = ttui_alloc_widget_internal(win, TTUI_TABS, x, y, width, height, &err);
    if (!w) {
        free(td);
        return err;
    }
    w->tabs = td;
    w->value = 0;
    w->on_event = on_change;
    w->user = user;
    ttui_mark_widget_dirty(win, w);
    return w->id;
}

ttui_id_t ttui_add_scroll(ttui_window_t* win, int32_t x, int32_t y, int32_t width, int32_t height) {
    if (width <= TTUI_SCROLLBAR_W + 4 || height <= 4) {
        return TTOS_ERR_INVAL;
    }
    ttui_id_t err = TTOS_OK;
    ttui_widget_t* w = ttui_alloc_widget_internal(win, TTUI_SCROLL, x, y, width, height, &err);
    if (!w) {
        return err;
    }
    w->value = 0;
    w->scroll_content_h = height - 2;
    ttui_mark_widget_dirty(win, w);
    return w->id;
}

int64_t ttui_scroll_set_content(ttui_window_t* win, ttui_id_t id, int32_t content_height) {
    if (!win || !win->open) {
        return TTOS_ERR_BADF;
    }
    ttui_widget_t* w = ttui_find_widget(win, id);
    if (!w) {
        return TTOS_ERR_BADF;
    }
    if (w->kind != TTUI_SCROLL || content_height < 0) {
        return TTOS_ERR_INVAL;
    }
    w->scroll_content_h = content_height;
    int32_t vis_h = w->h - 2;
    int32_t max_off = (content_height > vis_h) ? (content_height - vis_h) : 0;
    if (w->value > max_off) {
        w->value = max_off;
    }
    ttui_mark_full_dirty(win);
    return TTOS_OK;
}

int64_t ttui_scroll_to(ttui_window_t* win, ttui_id_t id, int32_t offset) {
    if (!win || !win->open) {
        return TTOS_ERR_BADF;
    }
    ttui_widget_t* w = ttui_find_widget(win, id);
    if (!w) {
        return TTOS_ERR_BADF;
    }
    if (w->kind != TTUI_SCROLL) {
        return TTOS_ERR_INVAL;
    }
    int32_t vis_h = w->h - 2;
    int32_t max_off = (w->scroll_content_h > vis_h) ? (w->scroll_content_h - vis_h) : 0;
    int32_t clamped = offset;
    if (clamped < 0) clamped = 0;
    if (clamped > max_off) clamped = max_off;
    if (clamped != w->value) {
        w->value = clamped;
        ttui_mark_full_dirty(win);
    }
    return TTOS_OK;
}

void ttui_scroll_thumb_rect(const ttui_window_t* win, const ttui_widget_t* w,
                            int32_t* out_track_y, int32_t* out_track_h,
                            int32_t* out_thumb_y, int32_t* out_thumb_h) {
    int32_t ax = 0, ay = 0;
    ttui_widget_abs_rect(win, w, &ax, &ay, NULL, NULL, NULL, NULL);
    int32_t track_y = ay + 2;
    int32_t track_h = w->h - 4;
    if (track_h < 4) track_h = 4;

    int32_t vis_h = w->h - 2;
    int32_t total = w->scroll_content_h;
    int32_t thumb_h = track_h;
    int32_t thumb_y = track_y;

    if (total > vis_h && total > 0) {
        thumb_h = (track_h * vis_h) / total;
        if (thumb_h < 16) thumb_h = 16;
        if (thumb_h > track_h) thumb_h = track_h;
        int32_t max_off = total - vis_h;
        int32_t clamped = w->value;
        if (clamped < 0) clamped = 0;
        if (clamped > max_off) clamped = max_off;
        int32_t travel = track_h - thumb_h;
        thumb_y = track_y + (max_off > 0 ? (travel * clamped) / max_off : 0);
    }

    if (out_track_y) *out_track_y = track_y;
    if (out_track_h) *out_track_h = track_h;
    if (out_thumb_y) *out_thumb_y = thumb_y;
    if (out_thumb_h) *out_thumb_h = thumb_h;
}

void ttui_scroll_to_thumb_y(ttui_window_t* win, ttui_widget_t* w, int32_t desired_thumb_y) {
    if (!win || !w || w->kind != TTUI_SCROLL) {
        return;
    }
    int32_t vis_h = w->h - 2;
    if (w->scroll_content_h <= vis_h) {
        ttui_scroll_to(win, w->id, 0);
        return;
    }
    int32_t track_y = 0, track_h = 0, thumb_y = 0, thumb_h = 0;
    ttui_scroll_thumb_rect(win, w, &track_y, &track_h, &thumb_y, &thumb_h);
    int32_t travel = track_h - thumb_h;
    int32_t max_off = w->scroll_content_h - vis_h;
    int32_t new_off = 0;
    if (travel > 0) {
        int32_t rel = desired_thumb_y - track_y;
        if (rel < 0) rel = 0;
        if (rel > travel) rel = travel;
        new_off = (rel * max_off + travel / 2) / travel;
    }
    ttui_scroll_to(win, w->id, new_off);
}
