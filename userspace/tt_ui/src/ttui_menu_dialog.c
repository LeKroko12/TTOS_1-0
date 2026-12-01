/*
 * TTOS 1.0 - TT-UI popup menus, menu buttons & modal dialogs (spec rev 9 §7.24)
 */
#include "ttui_internal.h"

static void copy_menu_item(char dst[64], const char* src) {
    if (!src) {
        dst[0] = '\0';
        return;
    }
    size_t slen = strlen(src);
    size_t n = ttui_utf8_truncate_boundary(src, slen, 63);
    if (n > 0) memcpy(dst, src, n);
    dst[n] = '\0';
}

/* ---- popup menu --------------------------------------------------------- */

static int32_t menu_item_y(const ttui_menu_state_t* m, int32_t idx) {
    int32_t y = m->y + 4;
    for (int32_t i = 0; i < idx; ++i) {
        y += m->sep[i] ? TTUI_MENU_SEP_H : TTUI_MENU_ROW_H;
    }
    return y;
}

static int32_t menu_hit_item(const ttui_menu_state_t* m, int32_t px, int32_t py) {
    if (px < m->x || px >= m->x + m->w || py < m->y + 4 || py >= m->y + m->h - 4) {
        return -1;
    }
    int32_t y = m->y + 4;
    for (int32_t i = 0; i < m->count; ++i) {
        int32_t rh = m->sep[i] ? TTUI_MENU_SEP_H : TTUI_MENU_ROW_H;
        if (py >= y && py < y + rh) {
            return (m->sep[i] || m->disabled[i]) ? -1 : i;
        }
        y += rh;
    }
    return -1;
}

static int32_t menu_next_enabled(const ttui_menu_state_t* m, int32_t from, int32_t dir) {
    if (!m || m->count <= 0) return -1;
    for (int32_t step = 0; step < m->count; ++step) {
        int32_t idx;
        if (from < 0) {
            idx = (dir > 0) ? step : (m->count - 1 - step);
        } else {
            idx = (from + dir * (step + 1)) % m->count;
            if (idx < 0) idx += m->count;
        }
        if (!m->sep[idx] && !m->disabled[idx]) {
            return idx;
        }
    }
    return -1;
}

void ttui_menu_close(ttui_window_t* win, bool notify_cancel) {
    if (!win || !win->popup_menu || !win->popup_menu->active) {
        return;
    }
    ttui_menu_state_t* m = win->popup_menu;
    ttui_menu_fn fn = m->on_pick;
    void* user = m->user;
    m->active = false;
    m->on_pick = NULL;
    m->user = NULL;
    ttui_mark_full_dirty(win);
    if (notify_cancel && fn) {
        g_ttui_in_callback++;
        fn(win, -1, user);
        g_ttui_in_callback--;
        ttui_finalize_deferred();
    }
}

static void menu_pick(ttui_window_t* win, int32_t item) {
    if (!win || !win->popup_menu || !win->popup_menu->active) {
        return;
    }
    ttui_menu_state_t* m = win->popup_menu;
    ttui_menu_fn fn = m->on_pick;
    void* user = m->user;
    m->active = false;
    m->on_pick = NULL;
    m->user = NULL;
    ttui_mark_full_dirty(win);
    if (fn) {
        g_ttui_in_callback++;
        fn(win, item, user);
        g_ttui_in_callback--;
        ttui_finalize_deferred();
    }
}

bool ttui_menu_handle_event(ttui_window_t* win, const ttos_event_t* ev) {
    if (!win || !win->popup_menu || !win->popup_menu->active || !ev) {
        return false;
    }
    ttui_menu_state_t* m = win->popup_menu;
    switch (ev->type) {
        case TTOS_EV_MOUSE_MOVE: {
            int32_t nh = menu_hit_item(m, ev->x, ev->y);
            if (nh != m->hover) {
                m->hover = nh;
                ttui_mark_rect_dirty(win, m->x - 2, m->y - 2, m->w + 4, m->h + 4);
            }
            return true;
        }
        case TTOS_EV_MOUSE_DOWN: {
            if (ev->x < m->x || ev->x >= m->x + m->w ||
                ev->y < m->y || ev->y >= m->y + m->h) {
                menu_pick(win, -1);
                return true;
            }
            int32_t hit = menu_hit_item(m, ev->x, ev->y);
            if (hit >= 0) {
                menu_pick(win, hit);
            }
            return true;
        }
        case TTOS_EV_MOUSE_UP:
        case TTOS_EV_WHEEL:
            return true;
        case TTOS_EV_KEY_DOWN: {
            if (ev->key == TTOS_KEY_ESCAPE) {
                menu_pick(win, -1);
            } else if (ev->key == TTOS_KEY_UP) {
                m->hover = menu_next_enabled(m, m->hover, -1);
                ttui_mark_rect_dirty(win, m->x - 2, m->y - 2, m->w + 4, m->h + 4);
            } else if (ev->key == TTOS_KEY_DOWN) {
                m->hover = menu_next_enabled(m, m->hover, 1);
                ttui_mark_rect_dirty(win, m->x - 2, m->y - 2, m->w + 4, m->h + 4);
            } else if (ev->key == TTOS_KEY_ENTER) {
                if (m->hover >= 0 && m->hover < m->count && !m->sep[m->hover] && !m->disabled[m->hover]) {
                    menu_pick(win, m->hover);
                } else {
                    menu_pick(win, -1);
                }
            }
            return true;
        }
        case TTOS_EV_FOCUS_OUT:
            menu_pick(win, -1);
            return false;
        default:
            return false;
    }
}

int64_t ttui_popup_menu(ttui_window_t* win, int32_t x, int32_t y, const char* const* items,
                        int32_t count, ttui_menu_fn on_pick, void* user) {
    if (!win || !win->open) {
        return TTOS_ERR_BADF;
    }
    if (!items || count <= 0 || count > TTUI_MENU_MAX_ITEMS) {
        return TTOS_ERR_INVAL;
    }
    if (!win->popup_menu) {
        win->popup_menu = (ttui_menu_state_t*)calloc(1, sizeof(ttui_menu_state_t));
        if (!win->popup_menu) {
            return TTOS_ERR_NOMEM;
        }
    }
    ttui_menu_state_t* m = win->popup_menu;
    memset(m, 0, sizeof(*m));
    m->active = true;
    m->count = count;
    m->hover = -1;
    m->on_pick = on_pick;
    m->user = user;

    int32_t max_w = 120;
    int32_t total_h = 8;
    for (int32_t i = 0; i < count; ++i) {
        const char* s = items[i] ? items[i] : "";
        if (strcmp(s, "-") == 0) {
            m->sep[i] = true;
            m->items[i][0] = '\0';
            total_h += TTUI_MENU_SEP_H;
        } else {
            if (s[0] == '!') {
                m->disabled[i] = true;
                s++;
            }
            copy_menu_item(m->items[i], s);
            int32_t tw = ttui_measure_utf8_px(m->items[i]) + 24;
            if (tw > max_w) max_w = tw;
            total_h += TTUI_MENU_ROW_H;
        }
    }

    if (max_w > win->width - 8) max_w = win->width - 8;
    if (max_w < 60) max_w = 60;
    int32_t mx = x;
    int32_t my = y;
    if (mx + max_w > win->width - 2) mx = win->width - 2 - max_w;
    if (my + total_h > win->height - 2) my = win->height - 2 - total_h;
    if (mx < 2) mx = 2;
    if (my < 2) my = 2;

    m->x = mx;
    m->y = my;
    m->w = max_w;
    m->h = total_h;
    (void)menu_item_y;
    ttui_mark_full_dirty(win);
    return TTOS_OK;
}

ttui_id_t ttui_add_menu_button(ttui_window_t* win, const char* text, int32_t x, int32_t y, int32_t width,
                               const char* const* items, int32_t count, ttui_menu_fn on_pick, void* user) {
    if (width < 0 || !items || count <= 0 || count > TTUI_MENU_MAX_ITEMS) {
        return TTOS_ERR_INVAL;
    }
    if (!win || !win->open) {
        return TTOS_ERR_BADF;
    }
    if (win->widget_count >= TTUI_MAX_WIDGETS) {
        return TTOS_ERR_LIMIT;
    }
    ttui_menu_btn_data_t* mb = (ttui_menu_btn_data_t*)calloc(1, sizeof(ttui_menu_btn_data_t));
    if (!mb) {
        return TTOS_ERR_NOMEM;
    }
    mb->count = count;
    mb->on_pick = on_pick;
    mb->user = user;
    for (int32_t i = 0; i < count; ++i) {
        copy_menu_item(mb->items[i], items[i] ? items[i] : "");
    }

    bool auto_w = (width == 0);
    int32_t w_px = auto_w ? (ttui_measure_utf8_px(text) + 36) : width;
    ttui_id_t err = TTOS_OK;
    ttui_widget_t* w = ttui_alloc_widget_internal(win, TTUI_MENU_BUTTON, x, y, w_px, TTUI_ROW_H, &err);
    if (!w) {
        free(mb);
        return err;
    }
    w->auto_width = auto_w;
    w->menu_btn = mb;
    if (text) {
        size_t slen = strlen(text);
        size_t n = ttui_utf8_truncate_boundary(text, slen, TTUI_TEXT_MAX);
        if (n > 0) memcpy(w->text, text, n);
        w->text[n] = '\0';
    }
    ttui_mark_widget_dirty(win, w);
    return w->id;
}

void ttui_menu_button_activate(ttui_window_t* win, ttui_widget_t* w) {
    if (!win || !w || w->kind != TTUI_MENU_BUTTON || !w->menu_btn) {
        return;
    }
    const char* ptrs[TTUI_MENU_MAX_ITEMS];
    for (int32_t i = 0; i < w->menu_btn->count; ++i) {
        ptrs[i] = w->menu_btn->items[i];
    }
    int32_t ax = 0, ay = 0;
    ttui_widget_abs_rect(win, w, &ax, &ay, NULL, NULL, NULL, NULL);
    ttui_popup_menu(win, ax, ay + w->h + 2, ptrs, w->menu_btn->count,
                    w->menu_btn->on_pick, w->menu_btn->user);
}

/* ---- modal dialog: ttui_confirm ----------------------------------------- */

typedef struct confirm_ctx {
    ttui_window_t* parent;
    ttui_window_t* dlg;
    ttui_choice_fn on_done;
    void*          user;
    ttui_id_t      btn_ids[3];
    int32_t        btn_count;
    bool           finished;
} confirm_ctx_t;

static void confirm_finish(confirm_ctx_t* ctx, int32_t choice) {
    if (!ctx || ctx->finished) return;
    ctx->finished = true;
    ttui_window_t* parent = ctx->parent;
    ttui_window_t* dlg = ctx->dlg;
    ttui_choice_fn fn = ctx->on_done;
    void* user = ctx->user;
    if (parent && parent->modal_child == dlg) {
        parent->modal_child = NULL;
    }
    if (dlg) {
        dlg->modal_parent = NULL;
        ttui_window_destroy(dlg);
    }
    free(ctx);
    if (fn) {
        fn(parent, choice, user);
    }
}

static void confirm_on_btn(ttui_window_t* win, ttui_id_t id, void* user) {
    (void)win;
    confirm_ctx_t* ctx = (confirm_ctx_t*)user;
    int32_t idx = -1;
    for (int32_t i = 0; i < ctx->btn_count; ++i) {
        if (ctx->btn_ids[i] == id) {
            idx = i;
            break;
        }
    }
    confirm_finish(ctx, idx);
}

static void confirm_on_key(ttui_window_t* win, const ttos_event_t* ev, void* user) {
    (void)win;
    confirm_ctx_t* ctx = (confirm_ctx_t*)user;
    if (ev->key == TTOS_KEY_ESCAPE) {
        confirm_finish(ctx, -1);
    } else if (ev->key == TTOS_KEY_ENTER) {
        confirm_finish(ctx, ctx->btn_count - 1);
    }
}

static bool confirm_on_close(ttui_window_t* win, void* user) {
    (void)win;
    confirm_ctx_t* ctx = (confirm_ctx_t*)user;
    confirm_finish(ctx, -1);
    return false;
}

int64_t ttui_confirm(ttui_window_t* win, const char* title, const char* text,
                     const char* const* buttons, int32_t count, ttui_choice_fn on_done, void* user) {
    if (!win || !win->open) {
        return TTOS_ERR_BADF;
    }
    if (win->modal_child != NULL) {
        return TTOS_ERR_LIMIT;
    }
    if (!buttons || count < 1 || count > 3) {
        return TTOS_ERR_INVAL;
    }

    confirm_ctx_t* ctx = (confirm_ctx_t*)calloc(1, sizeof(confirm_ctx_t));
    if (!ctx) {
        return TTOS_ERR_NOMEM;
    }

    int32_t dw = 420;
    int32_t dh = 152;
    ttui_window_t* dlg = ttui_window_create_ex(title ? title : "Bestaetigen", dw, dh, 0u);
    if (!dlg) {
        int64_t err = ttui_last_error();
        free(ctx);
        return (err < 0) ? err : TTOS_ERR_LIMIT;
    }

    ctx->parent = win;
    ctx->dlg = dlg;
    ctx->on_done = on_done;
    ctx->user = user;
    ctx->btn_count = count;

    win->modal_child = dlg;
    dlg->modal_parent = win;

    ttui_add_label(dlg, text ? text : "", 20, 28);

    int32_t gap = 10;
    int32_t bw = (dw - 40 - gap * (count - 1)) / count;
    for (int32_t i = 0; i < count; ++i) {
        int32_t bx = 20 + i * (bw + gap);
        ctx->btn_ids[i] = ttui_add_button(dlg, buttons[i] ? buttons[i] : "OK",
                                          bx, dh - 48, bw, confirm_on_btn, ctx);
    }

    ttui_on_key(dlg, confirm_on_key, ctx);
    ttui_on_close(dlg, confirm_on_close, ctx);
    return TTOS_OK;
}

/* ---- modal dialog: ttui_input_dialog ------------------------------------ */

typedef struct input_dlg_ctx {
    ttui_window_t* parent;
    ttui_window_t* dlg;
    ttui_text_fn   on_done;
    void*          user;
    ttui_id_t      input_id;
    ttui_id_t      ok_id;
    ttui_id_t      cancel_id;
    bool           finished;
} input_dlg_ctx_t;

static void input_dlg_finish(input_dlg_ctx_t* ctx, bool accepted) {
    if (!ctx || ctx->finished) return;
    ctx->finished = true;
    ttui_window_t* parent = ctx->parent;
    ttui_window_t* dlg = ctx->dlg;
    ttui_text_fn fn = ctx->on_done;
    void* user = ctx->user;

    char* result = NULL;
    if (accepted && dlg) {
        result = (char*)malloc(TTUI_TEXT_MAX + 1);
        if (result) {
            result[0] = '\0';
            ttui_get_text(dlg, ctx->input_id, result, TTUI_TEXT_MAX + 1);
        }
    }

    if (parent && parent->modal_child == dlg) {
        parent->modal_child = NULL;
    }
    if (dlg) {
        dlg->modal_parent = NULL;
        ttui_window_destroy(dlg);
    }
    free(ctx);
    if (fn) {
        fn(parent, accepted ? (result ? result : "") : NULL, user);
    }
    if (result) {
        free(result);
    }
}

static void input_dlg_on_submit(ttui_window_t* win, ttui_id_t id, void* user) {
    (void)win;
    (void)id;
    input_dlg_finish((input_dlg_ctx_t*)user, true);
}

static void input_dlg_on_btn(ttui_window_t* win, ttui_id_t id, void* user) {
    (void)win;
    input_dlg_ctx_t* ctx = (input_dlg_ctx_t*)user;
    input_dlg_finish(ctx, id == ctx->ok_id);
}

static void input_dlg_on_key(ttui_window_t* win, const ttos_event_t* ev, void* user) {
    (void)win;
    if (ev->key == TTOS_KEY_ESCAPE) {
        input_dlg_finish((input_dlg_ctx_t*)user, false);
    }
}

static bool input_dlg_on_close(ttui_window_t* win, void* user) {
    (void)win;
    input_dlg_finish((input_dlg_ctx_t*)user, false);
    return false;
}

int64_t ttui_input_dialog(ttui_window_t* win, const char* title, const char* label,
                          const char* initial, ttui_text_fn on_done, void* user) {
    if (!win || !win->open) {
        return TTOS_ERR_BADF;
    }
    if (win->modal_child != NULL) {
        return TTOS_ERR_LIMIT;
    }

    input_dlg_ctx_t* ctx = (input_dlg_ctx_t*)calloc(1, sizeof(input_dlg_ctx_t));
    if (!ctx) {
        return TTOS_ERR_NOMEM;
    }

    int32_t dw = 420;
    int32_t dh = 160;
    ttui_window_t* dlg = ttui_window_create_ex(title ? title : "Eingabe", dw, dh, 0u);
    if (!dlg) {
        int64_t err = ttui_last_error();
        free(ctx);
        return (err < 0) ? err : TTOS_ERR_LIMIT;
    }

    ctx->parent = win;
    ctx->dlg = dlg;
    ctx->on_done = on_done;
    ctx->user = user;

    win->modal_child = dlg;
    dlg->modal_parent = win;

    ttui_add_label(dlg, label ? label : "Wert:", 20, 20);
    ctx->input_id = ttui_add_input(dlg, "", 20, 46, dw - 40, input_dlg_on_submit, ctx);
    if (initial && initial[0] != '\0') {
        ttui_set_text(dlg, ctx->input_id, initial);
    }
    ctx->cancel_id = ttui_add_button(dlg, "Abbrechen", 20, dh - 48, 180, input_dlg_on_btn, ctx);
    ctx->ok_id = ttui_add_button(dlg, "OK", dw - 200, dh - 48, 180, input_dlg_on_btn, ctx);
    ttui_focus(dlg, ctx->input_id);

    ttui_on_key(dlg, input_dlg_on_key, ctx);
    ttui_on_close(dlg, input_dlg_on_close, ctx);
    return TTOS_OK;
}

/* ---- modal dialog: ttui_file_dialog ------------------------------------- */

typedef struct fd_ctx {
    ttui_window_t* parent;
    ttui_window_t* dlg;
    int            mode;
    char           cur_dir[256];
    char           extensions[128];
    char           pending_save[256];
    ttui_text_fn   on_done;
    void*          user;
    ttui_id_t      path_in;
    ttui_id_t      list_id;
    ttui_id_t      name_in;
    ttui_id_t      cancel_btn;
    ttui_id_t      ok_btn;
    bool           finished;
} fd_ctx_t;

static void fd_normalize_path(const char* dir, const char* name, char out[256]) {
    char combined[512];
    if (name && name[0] == '/') {
        strlcpy(combined, name, sizeof(combined));
    } else if (dir && dir[0] != '\0') {
        strlcpy(combined, dir, sizeof(combined));
        size_t dl = strlen(combined);
        if (name && name[0] != '\0') {
            if (dl > 0 && combined[dl - 1] != '/' && dl + 1 < sizeof(combined)) {
                combined[dl++] = '/';
                combined[dl] = '\0';
            }
            strlcpy(combined + dl, name, sizeof(combined) - dl);
        }
    } else {
        strlcpy(combined, "/", sizeof(combined));
    }

    /* Collapse //, ., .. */
    char segs[16][64];
    int nseg = 0;
    const char* p = combined;
    while (*p) {
        while (*p == '/') p++;
        if (!*p) break;
        const char* start = p;
        while (*p && *p != '/') p++;
        size_t slen = (size_t)(p - start);
        if (slen == 1 && start[0] == '.') {
            continue;
        }
        if (slen == 2 && start[0] == '.' && start[1] == '.') {
            if (nseg > 0) nseg--;
            continue;
        }
        if (nseg < 16) {
            size_t cn = (slen < 63) ? slen : 63;
            memcpy(segs[nseg], start, cn);
            segs[nseg][cn] = '\0';
            nseg++;
        }
    }

    if (nseg == 0) {
        out[0] = '/';
        out[1] = '\0';
        return;
    }
    size_t pos = 0;
    for (int i = 0; i < nseg; ++i) {
        if (pos + 1 < 256) out[pos++] = '/';
        size_t sl = strlen(segs[i]);
        for (size_t k = 0; k < sl && pos + 1 < 256; ++k) {
            out[pos++] = segs[i][k];
        }
    }
    out[pos] = '\0';
}

static bool fd_ext_matches(const char* name, const char* exts) {
    if (!exts || exts[0] == '\0') {
        return true;
    }
    const char* dot = strrchr(name, '.');
    if (!dot || dot[1] == '\0') {
        return false;
    }
    const char* ext = dot + 1;
    const char* p = exts;
    while (*p) {
        while (*p == ' ' || *p == ',' || *p == '.') p++;
        if (!*p) break;
        const char* start = p;
        while (*p && *p != ' ' && *p != ',') p++;
        size_t elen = (size_t)(p - start);
        if (strlen(ext) == elen) {
            bool eq = true;
            for (size_t i = 0; i < elen; ++i) {
                char a = ext[i];
                char b = start[i];
                if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
                if (b >= 'A' && b <= 'Z') b = (char)(b - 'A' + 'a');
                if (a != b) { eq = false; break; }
            }
            if (eq) return true;
        }
    }
    return false;
}

static void fd_populate(fd_ctx_t* ctx) {
    ttui_list_clear(ctx->dlg, ctx->list_id);
    ttui_set_text(ctx->dlg, ctx->path_in, ctx->cur_dir);

    if (strcmp(ctx->cur_dir, "/") != 0) {
        const char* cells[3] = { "..", "Ordner", "" };
        ttui_list_add_row(ctx->dlg, ctx->list_id, cells, 1);
    }

    ttos_dirent_t* ents = (ttos_dirent_t*)malloc(64 * sizeof(ttos_dirent_t));
    if (!ents) {
        return;
    }
    int64_t n = ttos_readdir(ctx->cur_dir, ents, 64, 0);
    if (n > 0) {
        /* Directories first */
        for (int pass = 0; pass < 2; ++pass) {
            for (int64_t i = 0; i < n; ++i) {
                bool is_dir = (ents[i].type == TTOS_FT_DIR);
                if (pass == 0 && !is_dir) continue;
                if (pass == 1 && is_dir) continue;
                if (pass == 1 && ctx->mode == TTUI_FD_DIR) continue;
                if (pass == 1 && !fd_ext_matches(ents[i].name, ctx->extensions)) continue;

                char sz[32];
                if (is_dir) {
                    sz[0] = '\0';
                } else {
                    uint64_t v = ents[i].size;
                    char rev[24];
                    int rl = 0;
                    if (v == 0) rev[rl++] = '0';
                    else {
                        while (v > 0 && rl < 23) {
                            rev[rl++] = (char)('0' + (v % 10u));
                            v /= 10u;
                        }
                    }
                    int p = 0;
                    for (int k = rl - 1; k >= 0; --k) sz[p++] = rev[k];
                    sz[p++] = ' ';
                    sz[p++] = 'B';
                    sz[p] = '\0';
                }
                const char* cells[3] = { ents[i].name, is_dir ? "Ordner" : "Datei", sz };
                ttui_list_add_row(ctx->dlg, ctx->list_id, cells, is_dir ? 1 : 0);
            }
        }
    }
    free(ents);
}

static void fd_finish(fd_ctx_t* ctx, const char* result_or_null) {
    if (!ctx || ctx->finished) return;
    ctx->finished = true;
    ttui_window_t* parent = ctx->parent;
    ttui_window_t* dlg = ctx->dlg;
    ttui_text_fn fn = ctx->on_done;
    void* user = ctx->user;

    char* copy = NULL;
    if (result_or_null) {
        copy = (char*)malloc(256);
        if (copy) strlcpy(copy, result_or_null, 256);
    }

    if (parent && parent->modal_child == dlg) {
        parent->modal_child = NULL;
    }
    if (dlg) {
        dlg->modal_parent = NULL;
        ttui_window_destroy(dlg);
    }
    free(ctx);
    if (fn) {
        fn(parent, copy, user);
    }
    if (copy) free(copy);
}

static void fd_on_overwrite_confirm(ttui_window_t* win, int32_t button, void* user) {
    (void)win;
    fd_ctx_t* ctx = (fd_ctx_t*)user;
    if (button == 1) {
        fd_finish(ctx, ctx->pending_save);
    }
}

static void fd_try_accept(fd_ctx_t* ctx) {
    if (ctx->mode == TTUI_FD_DIR) {
        int64_t sel = ttui_list_selected(ctx->dlg, ctx->list_id);
        if (sel >= 0) {
            int64_t is_dir = 0;
            ttui_list_get_data(ctx->dlg, ctx->list_id, (int32_t)sel, &is_dir);
            char name[128];
            ttui_list_get_cell(ctx->dlg, ctx->list_id, (int32_t)sel, 0, name, sizeof(name));
            if (is_dir && strcmp(name, "..") != 0) {
                char full[256];
                fd_normalize_path(ctx->cur_dir, name, full);
                fd_finish(ctx, full);
                return;
            }
        }
        fd_finish(ctx, ctx->cur_dir);
        return;
    }

    if (ctx->mode == TTUI_FD_SAVE) {
        char fname[256];
        fname[0] = '\0';
        ttui_get_text(ctx->dlg, ctx->name_in, fname, sizeof(fname));
        if (fname[0] == '\0') {
            return;
        }
        char full[256];
        fd_normalize_path(ctx->cur_dir, fname, full);
        ttos_stat_t st;
        memset(&st, 0, sizeof(st));
        if (ttos_stat(full, &st) == TTOS_OK && st.type != TTOS_FT_DIR) {
            strlcpy(ctx->pending_save, full, sizeof(ctx->pending_save));
            const char* btns[2] = { "Abbrechen", "Ersetzen" };
            ttui_confirm(ctx->dlg, "Ersetzen?", "Datei existiert bereits. Ersetzen?",
                         btns, 2, fd_on_overwrite_confirm, ctx);
            return;
        }
        fd_finish(ctx, full);
        return;
    }

    /* TTUI_FD_OPEN */
    int64_t sel = ttui_list_selected(ctx->dlg, ctx->list_id);
    if (sel < 0) return;
    int64_t is_dir = 0;
    ttui_list_get_data(ctx->dlg, ctx->list_id, (int32_t)sel, &is_dir);
    char name[128];
    ttui_list_get_cell(ctx->dlg, ctx->list_id, (int32_t)sel, 0, name, sizeof(name));
    char full[256];
    fd_normalize_path(ctx->cur_dir, name, full);
    if (is_dir) {
        strlcpy(ctx->cur_dir, full, sizeof(ctx->cur_dir));
        fd_populate(ctx);
        return;
    }
    fd_finish(ctx, full);
}

static void fd_on_list_select(ttui_window_t* win, ttui_id_t id, int32_t row, void* user) {
    (void)win;
    (void)id;
    fd_ctx_t* ctx = (fd_ctx_t*)user;
    if (ctx->mode == TTUI_FD_SAVE && row >= 0) {
        int64_t is_dir = 0;
        ttui_list_get_data(ctx->dlg, ctx->list_id, row, &is_dir);
        if (!is_dir) {
            char name[128];
            ttui_list_get_cell(ctx->dlg, ctx->list_id, row, 0, name, sizeof(name));
            ttui_set_text(ctx->dlg, ctx->name_in, name);
        }
    }
}

static void fd_on_list_activate(ttui_window_t* win, ttui_id_t id, int32_t row, void* user) {
    (void)win;
    (void)id;
    fd_ctx_t* ctx = (fd_ctx_t*)user;
    if (row < 0) return;
    int64_t is_dir = 0;
    ttui_list_get_data(ctx->dlg, ctx->list_id, row, &is_dir);
    char name[128];
    ttui_list_get_cell(ctx->dlg, ctx->list_id, row, 0, name, sizeof(name));
    char full[256];
    fd_normalize_path(ctx->cur_dir, name, full);
    if (is_dir) {
        strlcpy(ctx->cur_dir, full, sizeof(ctx->cur_dir));
        fd_populate(ctx);
    } else if (ctx->mode == TTUI_FD_OPEN) {
        fd_finish(ctx, full);
    } else if (ctx->mode == TTUI_FD_SAVE) {
        ttui_set_text(ctx->dlg, ctx->name_in, name);
        fd_try_accept(ctx);
    }
}

static void fd_on_path_submit(ttui_window_t* win, ttui_id_t id, void* user) {
    (void)win;
    (void)id;
    fd_ctx_t* ctx = (fd_ctx_t*)user;
    char p[256];
    p[0] = '\0';
    ttui_get_text(ctx->dlg, ctx->path_in, p, sizeof(p));
    char norm[256];
    fd_normalize_path("/", p, norm);
    ttos_stat_t st;
    memset(&st, 0, sizeof(st));
    if (ttos_stat(norm, &st) == TTOS_OK && st.type == TTOS_FT_DIR) {
        strlcpy(ctx->cur_dir, norm, sizeof(ctx->cur_dir));
        fd_populate(ctx);
    }
}

static void fd_on_name_submit(ttui_window_t* win, ttui_id_t id, void* user) {
    (void)win;
    (void)id;
    fd_try_accept((fd_ctx_t*)user);
}

static void fd_on_btn(ttui_window_t* win, ttui_id_t id, void* user) {
    (void)win;
    fd_ctx_t* ctx = (fd_ctx_t*)user;
    if (id == ctx->cancel_btn) {
        fd_finish(ctx, NULL);
    } else if (id == ctx->ok_btn) {
        fd_try_accept(ctx);
    }
}

static void fd_on_key(ttui_window_t* win, const ttos_event_t* ev, void* user) {
    (void)win;
    if (ev->key == TTOS_KEY_ESCAPE) {
        fd_finish((fd_ctx_t*)user, NULL);
    }
}

static bool fd_on_close(ttui_window_t* win, void* user) {
    (void)win;
    fd_finish((fd_ctx_t*)user, NULL);
    return false;
}

int64_t ttui_file_dialog(ttui_window_t* win, int mode, const char* title, const char* start_dir,
                         const char* extensions_or_null, ttui_text_fn on_done, void* user) {
    if (!win || !win->open) {
        return TTOS_ERR_BADF;
    }
    if (win->modal_child != NULL) {
        return TTOS_ERR_LIMIT;
    }
    if (mode != TTUI_FD_OPEN && mode != TTUI_FD_SAVE && mode != TTUI_FD_DIR) {
        return TTOS_ERR_INVAL;
    }

    fd_ctx_t* ctx = (fd_ctx_t*)calloc(1, sizeof(fd_ctx_t));
    if (!ctx) {
        return TTOS_ERR_NOMEM;
    }

    int32_t dw = 520;
    int32_t dh = 380;
    const char* def_title = (mode == TTUI_FD_SAVE) ? "Speichern" :
                            (mode == TTUI_FD_DIR)  ? "Ordner waehlen" : "Oeffnen";
    ttui_window_t* dlg = ttui_window_create_ex(title ? title : def_title, dw, dh, TTUI_WIN_RESIZABLE);
    if (!dlg) {
        int64_t err = ttui_last_error();
        free(ctx);
        return (err < 0) ? err : TTOS_ERR_LIMIT;
    }

    ctx->parent = win;
    ctx->dlg = dlg;
    ctx->mode = mode;
    ctx->on_done = on_done;
    ctx->user = user;
    fd_normalize_path("/", (start_dir && start_dir[0]) ? start_dir : "/home", ctx->cur_dir);
    if (extensions_or_null) {
        strlcpy(ctx->extensions, extensions_or_null, sizeof(ctx->extensions));
    }

    win->modal_child = dlg;
    dlg->modal_parent = win;

    ctx->path_in = ttui_add_input(dlg, "/home", 12, 12, dw - 24, fd_on_path_submit, ctx);
    ttui_set_anchor(dlg, ctx->path_in, TTUI_ANCHOR_LEFT | TTUI_ANCHOR_TOP | TTUI_ANCHOR_RIGHT);

    int32_t list_h = (mode == TTUI_FD_SAVE) ? (dh - 134) : (dh - 98);
    ctx->list_id = ttui_add_list(dlg, 12, 48, dw - 24, list_h, fd_on_list_select, fd_on_list_activate, ctx);
    const char* cols[3] = { "Name", "Typ", "Groesse" };
    int32_t widths[3] = { 280, 90, 100 };
    ttui_list_set_columns(dlg, ctx->list_id, cols, widths, 3);
    ttui_set_anchor(dlg, ctx->list_id, TTUI_ANCHOR_LEFT | TTUI_ANCHOR_TOP | TTUI_ANCHOR_RIGHT | TTUI_ANCHOR_BOTTOM);

    if (mode == TTUI_FD_SAVE) {
        ttui_id_t lbl = ttui_add_label(dlg, "Dateiname:", 12, dh - 78);
        ttui_set_anchor(dlg, lbl, TTUI_ANCHOR_LEFT | TTUI_ANCHOR_BOTTOM);
        ctx->name_in = ttui_add_input(dlg, "datei.txt", 104, dh - 84, dw - 116, fd_on_name_submit, ctx);
        ttui_set_anchor(dlg, ctx->name_in, TTUI_ANCHOR_LEFT | TTUI_ANCHOR_RIGHT | TTUI_ANCHOR_BOTTOM);
    }

    const char* ok_lbl = (mode == TTUI_FD_SAVE) ? "Speichern" :
                         (mode == TTUI_FD_DIR)  ? "Waehlen" : "Oeffnen";
    ctx->cancel_btn = ttui_add_button(dlg, "Abbrechen", dw - 224, dh - 40, 100, fd_on_btn, ctx);
    ttui_set_anchor(dlg, ctx->cancel_btn, TTUI_ANCHOR_RIGHT | TTUI_ANCHOR_BOTTOM);
    ctx->ok_btn = ttui_add_button(dlg, ok_lbl, dw - 112, dh - 40, 100, fd_on_btn, ctx);
    ttui_set_anchor(dlg, ctx->ok_btn, TTUI_ANCHOR_RIGHT | TTUI_ANCHOR_BOTTOM);

    fd_populate(ctx);
    ttui_focus(dlg, (mode == TTUI_FD_SAVE) ? ctx->name_in : ctx->list_id);

    ttui_on_key(dlg, fd_on_key, ctx);
    ttui_on_close(dlg, fd_on_close, ctx);
    return TTOS_OK;
}
