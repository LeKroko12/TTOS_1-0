/*
 * TTOS 1.0 - TT-UI window lifecycle, theme colors & timers
 */
#include "ttui_internal.h"

ttui_window_t* g_ttui_windows[TTOS_WIN_MAX_PER_PROC] = { NULL, NULL, NULL, NULL };
int            g_ttui_in_callback = 0;
int64_t        g_ttui_last_error  = TTOS_OK;

/* Theme palettes copied from kernel/gui/theme.hpp (0xRRGGBB) */
static const uint32_t PALETTE_LIGHT[8] = {
    0xFFFFFFu, /* TTUI_COLOR_BG     */
    0x1D1D1Fu, /* TTUI_COLOR_FG     */
    0x57606Au, /* TTUI_COLOR_MUTED  */
    0x007AFFu, /* TTUI_COLOR_ACCENT */
    0xF3F6FAu, /* TTUI_COLOR_PANEL  */
    0x28CD41u, /* TTUI_COLOR_OK     */
    0xFF9F0Au, /* TTUI_COLOR_WARN   */
    0xFF5F56u, /* TTUI_COLOR_DANGER */
};

static const uint32_t PALETTE_DARK[8] = {
    0x1E222Du, /* TTUI_COLOR_BG     */
    0xF5F5F7u, /* TTUI_COLOR_FG     */
    0x8B949Eu, /* TTUI_COLOR_MUTED  */
    0x0A84FFu, /* TTUI_COLOR_ACCENT */
    0x262B38u, /* TTUI_COLOR_PANEL  */
    0x28CD41u, /* TTUI_COLOR_OK     */
    0xFF9F0Au, /* TTUI_COLOR_WARN   */
    0xFF5F56u, /* TTUI_COLOR_DANGER */
};

void ttui_registry_add(ttui_window_t* win) {
    for (size_t i = 0; i < TTOS_WIN_MAX_PER_PROC; ++i) {
        if (g_ttui_windows[i] == NULL) {
            g_ttui_windows[i] = win;
            return;
        }
    }
}

void ttui_registry_remove(ttui_window_t* win) {
    for (size_t i = 0; i < TTOS_WIN_MAX_PER_PROC; ++i) {
        if (g_ttui_windows[i] == win) {
            g_ttui_windows[i] = NULL;
        }
    }
}

static bool query_system_dark(bool fallback) {
    ttos_sysinfo_t si;
    memset(&si, 0, sizeof(si));
    if (ttos_sysinfo(&si) == TTOS_OK) {
        return si.theme_dark != 0;
    }
    return fallback;
}

void ttui_refresh_theme(ttui_window_t* win) {
    if (!win || !win->open) {
        return;
    }
    bool dark = query_system_dark(win->is_dark);
    if (dark != win->is_dark) {
        win->is_dark = dark;
        ttui_mark_full_dirty(win);
    }
}

uint32_t ttui_border_color(const ttui_window_t* win) {
    return (win && win->is_dark) ? 0x363D4Eu : 0xD0D7DEu;
}

uint32_t ttui_darken_rgb(uint32_t rgb, int delta) {
    int r = (int)((rgb >> 16) & 0xFFu) - delta;
    int g = (int)((rgb >> 8)  & 0xFFu) - delta;
    int b = (int)(rgb & 0xFFu) - delta;
    if (r < 0) r = 0;
    if (g < 0) g = 0;
    if (b < 0) b = 0;
    return ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
}

uint32_t ttui_blend_rgb(uint32_t bg_rgb, uint32_t fg_rgb, uint32_t alpha_255) {
    uint32_t inv = 255u - alpha_255;
    uint32_t br = (bg_rgb >> 16) & 0xFFu;
    uint32_t bg = (bg_rgb >> 8)  & 0xFFu;
    uint32_t bb = bg_rgb & 0xFFu;
    uint32_t fr = (fg_rgb >> 16) & 0xFFu;
    uint32_t fg = (fg_rgb >> 8)  & 0xFFu;
    uint32_t fb = fg_rgb & 0xFFu;
    uint32_t r = (br * inv + fr * alpha_255 + 127u) / 255u;
    uint32_t g = (bg * inv + fg * alpha_255 + 127u) / 255u;
    uint32_t b = (bb * inv + fb * alpha_255 + 127u) / 255u;
    return (r << 16) | (g << 8) | b;
}

void ttui_mark_rect_dirty(ttui_window_t* win, int32_t x, int32_t y, int32_t w, int32_t h) {
    if (!win || !win->open || w <= 0 || h <= 0) {
        return;
    }
    int32_t x0 = x;
    int32_t y0 = y;
    int32_t x1 = x + w;
    int32_t y1 = y + h;
    if (!win->dirty_valid) {
        win->dirty_valid = true;
        win->dirty_x0 = x0;
        win->dirty_y0 = y0;
        win->dirty_x1 = x1;
        win->dirty_y1 = y1;
    } else {
        if (x0 < win->dirty_x0) win->dirty_x0 = x0;
        if (y0 < win->dirty_y0) win->dirty_y0 = y0;
        if (x1 > win->dirty_x1) win->dirty_x1 = x1;
        if (y1 > win->dirty_y1) win->dirty_y1 = y1;
    }
}

void ttui_mark_widget_dirty(ttui_window_t* win, const ttui_widget_t* w) {
    if (!win || !w) {
        return;
    }
    int32_t ax = 0, ay = 0, cx0 = 0, cy0 = 0, cx1 = 0, cy1 = 0;
    ttui_widget_abs_rect(win, w, &ax, &ay, &cx0, &cy0, &cx1, &cy1);
    ttui_mark_rect_dirty(win,
                         ax - TTUI_FOCUS_PAD,
                         ay - TTUI_FOCUS_PAD,
                         w->w + TTUI_FOCUS_PAD * 2,
                         w->h + TTUI_FOCUS_PAD * 2);
}

void ttui_mark_full_dirty(ttui_window_t* win) {
    if (!win || !win->open) {
        return;
    }
    win->full_dirty = true;
}

static void close_window_now(ttui_window_t* win) {
    if (win->modal_parent && win->modal_parent->modal_child == win) {
        win->modal_parent->modal_child = NULL;
    }
    win->modal_parent = NULL;
    if (win->modal_child) {
        win->modal_child->modal_parent = NULL;
        win->modal_child = NULL;
    }
    if (win->handle >= 0) {
        ttos_win_destroy(win->handle);
        win->handle = -1;
    }
    win->surface = NULL;
    win->open = false;
    win->close_pending = false;
    ttui_registry_remove(win);
}

static void free_window_now(ttui_window_t* win) {
    for (size_t i = 0; i < win->widget_count; ++i) {
        if (win->widgets[i].tb_buf) {
            free(win->widgets[i].tb_buf);
            win->widgets[i].tb_buf = NULL;
        }
        if (win->widgets[i].canvas_px) {
            free(win->widgets[i].canvas_px);
            win->widgets[i].canvas_px = NULL;
        }
        if (win->widgets[i].list) {
            ttui_list_free(win->widgets[i].list);
            win->widgets[i].list = NULL;
        }
        if (win->widgets[i].tabs) {
            free(win->widgets[i].tabs);
            win->widgets[i].tabs = NULL;
        }
        if (win->widgets[i].menu_btn) {
            free(win->widgets[i].menu_btn);
            win->widgets[i].menu_btn = NULL;
        }
        if (win->widgets[i].editor) {
            ttui_editor_free(win->widgets[i].editor);
            win->widgets[i].editor = NULL;
        }
    }
    if (win->popup_menu) {
        free(win->popup_menu);
        win->popup_menu = NULL;
    }
    free(win);
}

void ttui_finalize_deferred(void) {
    if (g_ttui_in_callback > 0) {
        return;
    }
    for (size_t i = 0; i < TTOS_WIN_MAX_PER_PROC; ++i) {
        ttui_window_t* win = g_ttui_windows[i];
        if (!win) {
            continue;
        }
        if (win->close_pending) {
            close_window_now(win);
        }
        if (win->destroy_pending) {
            win->destroy_pending = false;
            free_window_now(win);
        }
    }
}

/* ---- public API --------------------------------------------------------- */

ttui_window_t* ttui_window_create_ex(const char* title, int32_t width, int32_t height, uint32_t flags) {
    if ((flags & ~TTUI_WIN_RESIZABLE) != 0u) {
        g_ttui_last_error = TTOS_ERR_INVAL;
        return NULL;
    }

    /* Verify free local slot (max 4 per process) */
    bool has_slot = false;
    for (size_t i = 0; i < TTOS_WIN_MAX_PER_PROC; ++i) {
        if (g_ttui_windows[i] == NULL) {
            has_slot = true;
            break;
        }
    }
    if (!has_slot) {
        g_ttui_last_error = TTOS_ERR_LIMIT;
        return NULL;
    }

    ttos_win_desc_t desc;
    memset(&desc, 0, sizeof(desc));
    desc.width  = width;
    desc.height = height;
    desc.flags  = (flags & TTUI_WIN_RESIZABLE) ? TTOS_WIN_F_RESIZABLE : 0u;
    if (title) {
        strlcpy(desc.title, title, sizeof(desc.title));
    }

    ttos_win_info_t info;
    memset(&info, 0, sizeof(info));
    int64_t handle = ttos_win_create(&desc, &info);
    if (handle < 0) {
        g_ttui_last_error = handle;
        return NULL;
    }
    if (info.surface == 0 || info.width <= 0 || info.height <= 0 || info.stride_px < info.width) {
        ttos_win_destroy(handle);
        g_ttui_last_error = TTOS_ERR_NOMEM;
        return NULL;
    }

    ttui_window_t* win = (ttui_window_t*)calloc(1, sizeof(ttui_window_t));
    if (!win) {
        ttos_win_destroy(handle);
        g_ttui_last_error = TTOS_ERR_NOMEM;
        return NULL;
    }

    win->handle         = handle;
    win->open           = true;
    win->is_dark        = query_system_dark(false);
    win->flags          = flags;
    win->surface        = (uint32_t*)(uintptr_t)info.surface;
    win->width          = info.width;
    win->height         = info.height;
    win->stride_px      = info.stride_px;
    win->full_dirty     = true;
    win->next_widget_id = 1;
    win->next_timer_id  = 1;

    ttui_registry_add(win);
    g_ttui_last_error = TTOS_OK;

    if (g_ttui_in_callback == 0) {
        ttui_render_window(win);
    }
    return win;
}

ttui_window_t* ttui_window_create(const char* title, int32_t width, int32_t height) {
    return ttui_window_create_ex(title, width, height, 0u);
}

int64_t ttui_last_error(void) {
    return g_ttui_last_error;
}

void ttui_close(ttui_window_t* win) {
    if (!win || !win->open) {
        return;
    }
    /* Spec rev 10 §7.26 no. 13: close open modal dialog & notify callback with NULL / -1 */
    ttui_window_t* child = win->modal_child;
    if (child) {
        win->modal_child = NULL;
        child->modal_parent = NULL;
        if (child->on_close) {
            ttui_close_fn fn = child->on_close;
            void* user = child->on_close_user;
            g_ttui_in_callback++;
            (void)fn(child, user);
            g_ttui_in_callback--;
        } else {
            ttui_window_destroy(child);
        }
    }
    if (!win->open) {
        if (g_ttui_in_callback == 0) {
            ttui_finalize_deferred();
        }
        return;
    }
    win->open = false;
    if (g_ttui_in_callback > 0) {
        win->close_pending = true;
    } else {
        close_window_now(win);
        ttui_finalize_deferred();
    }
}

void ttui_window_destroy(ttui_window_t* win) {
    if (!win) {
        return;
    }
    if (win->open) {
        ttui_close(win);
    }
    if (g_ttui_in_callback > 0 && win->close_pending) {
        win->destroy_pending = true;
    } else {
        if (win->close_pending) {
            close_window_now(win);
        }
        ttui_registry_remove(win);
        free_window_now(win);
    }
}

bool ttui_is_open(const ttui_window_t* win) {
    return win != NULL && win->open;
}

int64_t ttui_set_title(ttui_window_t* win, const char* title) {
    if (!win || !win->open) {
        return TTOS_ERR_BADF;
    }
    if (!title) {
        return TTOS_ERR_INVAL;
    }
    return ttos_win_set_title(win->handle, title);
}

int32_t ttui_width(const ttui_window_t* win) {
    return win ? win->width : 0;
}

int32_t ttui_height(const ttui_window_t* win) {
    return win ? win->height : 0;
}

bool ttui_is_dark(const ttui_window_t* win) {
    return win ? win->is_dark : false;
}

uint32_t ttui_color(const ttui_window_t* win, int role) {
    if (role < 0 || role > TTUI_COLOR_DANGER) {
        return 0;
    }
    bool dark = (win != NULL) && win->is_dark;
    return dark ? PALETTE_DARK[role] : PALETTE_LIGHT[role];
}

int64_t ttui_on_key(ttui_window_t* win, ttui_key_fn fn, void* user) {
    if (!win || !win->open) {
        return TTOS_ERR_BADF;
    }
    win->on_key = fn;
    win->on_key_user = user;
    return TTOS_OK;
}

int64_t ttui_on_close(ttui_window_t* win, ttui_close_fn fn, void* user) {
    if (!win || !win->open) {
        return TTOS_ERR_BADF;
    }
    win->on_close = fn;
    win->on_close_user = user;
    return TTOS_OK;
}

int64_t ttui_on_resize(ttui_window_t* win, ttui_resize_fn fn, void* user) {
    if (!win || !win->open) {
        return TTOS_ERR_BADF;
    }
    win->on_resize = fn;
    win->on_resize_user = user;
    return TTOS_OK;
}

int64_t ttui_add_timer(ttui_window_t* win, uint32_t interval_ms, ttui_timer_fn fn, void* user) {
    if (!win || !win->open) {
        return TTOS_ERR_BADF;
    }
    if (interval_ms < 10 || !fn) {
        return TTOS_ERR_INVAL;
    }
    for (size_t i = 0; i < TTUI_MAX_TIMERS; ++i) {
        if (!win->timers[i].active) {
            int64_t tid = win->next_timer_id++;
            win->timers[i].active       = true;
            win->timers[i].id           = tid;
            win->timers[i].interval_ms  = interval_ms;
            win->timers[i].next_fire_ms = ttos_uptime_ms() + interval_ms;
            win->timers[i].fn           = fn;
            win->timers[i].user         = user;
            return tid;
        }
    }
    return TTOS_ERR_LIMIT;
}

int64_t ttui_remove_timer(ttui_window_t* win, int64_t timer_id) {
    if (!win || !win->open) {
        return TTOS_ERR_BADF;
    }
    for (size_t i = 0; i < TTUI_MAX_TIMERS; ++i) {
        if (win->timers[i].active && win->timers[i].id == timer_id) {
            win->timers[i].active = false;
            return TTOS_OK;
        }
    }
    return TTOS_ERR_BADF;
}
