/* TTOS 1.0 - MicroPython module `tt_ui` binding userspace/tt_ui (spec rev 4 §7.7)
 *
 * GC safety:
 *   - Every open Window is linked into the root-pointer list `ttui_win_head`
 *     until it is closed. Each Window retains references to all its Widgets,
 *     Timers and callbacks so the GC never collects live callback objects.
 * Callback safety:
 *   - Every C->Python callback runs under nlr_push(). Normal exceptions print
 *     their traceback to fd 2 and let the loop continue; SystemExit closes all
 *     open windows and re-raises once ttui_run()/ttui_pump() returns.
 */

#include <stdlib.h>
#include <string.h>
#include "ttos.h"
#include "tt_ui.h"

#include "py/mphal.h"
#include "py/mpstate.h"
#include "py/nlr.h"
#include "py/obj.h"
#include "py/objlist.h"
#include "py/objstr.h"
#include "py/runtime.h"

typedef struct _ttui_py_window_t ttui_py_window_t;

struct _ttui_py_window_t {
    mp_obj_base_t base;
    ttui_window_t *win;
    mp_obj_t widgets;
    mp_obj_t timers;
    mp_obj_t on_key_cb;
    mp_obj_t on_close_cb;
    bool in_list;
    ttui_py_window_t *next;
};

typedef struct _ttui_py_widget_t {
    mp_obj_base_t base;
    ttui_py_window_t *parent;
    ttui_id_t id;
    int kind;
    mp_obj_t callback;
} ttui_py_widget_t;

typedef struct _ttui_py_timer_t {
    mp_obj_base_t base;
    ttui_py_window_t *parent;
    int64_t timer_id;
    mp_obj_t callback;
} ttui_py_timer_t;

MP_REGISTER_ROOT_POINTER(void *ttui_win_head);
MP_REGISTER_ROOT_POINTER(mp_obj_t ttui_pending_sysexit);

/* ---- root list & cleanup ---------------------------------------------------- */

static void win_list_add(ttui_py_window_t *w) {
    if (w->in_list) {
        return;
    }
    w->next = (ttui_py_window_t *)MP_STATE_PORT(ttui_win_head);
    MP_STATE_PORT(ttui_win_head) = w;
    w->in_list = true;
}

static void win_list_remove(ttui_py_window_t *w) {
    if (!w->in_list) {
        return;
    }
    ttui_py_window_t **pp = (ttui_py_window_t **)&MP_STATE_PORT(ttui_win_head);
    while (*pp) {
        if (*pp == w) {
            *pp = w->next;
            break;
        }
        pp = &(*pp)->next;
    }
    w->next = NULL;
    w->in_list = false;
}

static void close_all_open_windows(void) {
    ttui_py_window_t *cur = (ttui_py_window_t *)MP_STATE_PORT(ttui_win_head);
    while (cur) {
        ttui_py_window_t *next = cur->next;
        if (cur->win && ttui_is_open(cur->win)) {
            ttui_close(cur->win);
        }
        cur = next;
    }
}

void mp_ttui_cleanup_all(void) {
    ttui_py_window_t *cur = (ttui_py_window_t *)MP_STATE_PORT(ttui_win_head);
    MP_STATE_PORT(ttui_win_head) = NULL;
    while (cur) {
        ttui_py_window_t *next = cur->next;
        cur->next = NULL;
        cur->in_list = false;
        if (cur->win) {
            ttui_window_destroy(cur->win);
            cur->win = NULL;
        }
        cur = next;
    }
    MP_STATE_PORT(ttui_pending_sysexit) = MP_OBJ_NULL;
}

static void check_rc(int64_t rc) {
    if (rc < 0) {
        mp_ttos_raise_oserror(rc);
    }
}

static void check_pending_sysexit(void) {
    mp_obj_t exc = MP_STATE_PORT(ttui_pending_sysexit);
    if (exc != MP_OBJ_NULL) {
        MP_STATE_PORT(ttui_pending_sysexit) = MP_OBJ_NULL;
        mp_ttui_cleanup_all();
        nlr_raise(exc);
    }
}

static void prune_closed_windows(void) {
    ttui_py_window_t **pp = (ttui_py_window_t **)&MP_STATE_PORT(ttui_win_head);
    while (*pp) {
        ttui_py_window_t *w = *pp;
        if (!w->win || !ttui_is_open(w->win)) {
            *pp = w->next;
            w->next = NULL;
            w->in_list = false;
        } else {
            pp = &w->next;
        }
    }
}

/* ---- C -> Python callback trampolines (all wrapped in nlr_push) ------------- */

static void handle_callback_exception(mp_obj_t exc) {
    if (mp_obj_exception_match(exc, &mp_type_SystemExit)) {
        MP_STATE_PORT(ttui_pending_sysexit) = exc;
        close_all_open_windows();
    } else {
        mp_obj_print_exception(&mp_ttos_stderr_print, exc);
    }
}

static void cb_button_click(ttui_window_t *win, ttui_id_t id, void *user) {
    (void)win;
    (void)id;
    ttui_py_widget_t *w = (ttui_py_widget_t *)user;
    if (!w || w->callback == mp_const_none) {
        return;
    }
    nlr_buf_t nlr;
    if (nlr_push(&nlr) == 0) {
        mp_call_function_0(w->callback);
        nlr_pop();
    } else {
        handle_callback_exception(MP_OBJ_FROM_PTR(nlr.ret_val));
    }
}

static void cb_input_submit(ttui_window_t *win, ttui_id_t id, void *user) {
    ttui_py_widget_t *w = (ttui_py_widget_t *)user;
    if (!w || w->callback == mp_const_none) {
        return;
    }
    char buf[TTUI_TEXT_MAX + 1];
    int64_t len = ttui_get_text(win, id, buf, sizeof(buf));
    if (len < 0) {
        return;
    }
    if ((size_t)len > TTUI_TEXT_MAX) {
        len = TTUI_TEXT_MAX;
    }
    nlr_buf_t nlr;
    if (nlr_push(&nlr) == 0) {
        mp_obj_t txt = mp_obj_new_str(buf, (size_t)len);
        mp_call_function_1(w->callback, txt);
        nlr_pop();
    } else {
        handle_callback_exception(MP_OBJ_FROM_PTR(nlr.ret_val));
    }
}

static void cb_checkbox_change(ttui_window_t *win, ttui_id_t id, void *user) {
    ttui_py_widget_t *w = (ttui_py_widget_t *)user;
    if (!w || w->callback == mp_const_none) {
        return;
    }
    int64_t val = ttui_get_value(win, id);
    if (val < 0) {
        return;
    }
    nlr_buf_t nlr;
    if (nlr_push(&nlr) == 0) {
        mp_call_function_1(w->callback, mp_obj_new_bool(val != 0));
        nlr_pop();
    } else {
        handle_callback_exception(MP_OBJ_FROM_PTR(nlr.ret_val));
    }
}

static void cb_canvas_mouse(ttui_window_t *win, ttui_id_t id, const ttos_event_t *ev, void *user) {
    (void)win;
    (void)id;
    ttui_py_widget_t *w = (ttui_py_widget_t *)user;
    if (!w || !ev || w->callback == mp_const_none) {
        return;
    }
    qstr kind_q = MP_QSTR_move;
    if (ev->type == TTOS_EV_MOUSE_DOWN) {
        kind_q = MP_QSTR_down;
    } else if (ev->type == TTOS_EV_MOUSE_UP) {
        kind_q = MP_QSTR_up;
    }
    nlr_buf_t nlr;
    if (nlr_push(&nlr) == 0) {
        mp_obj_t call_args[4] = {
            MP_OBJ_NEW_QSTR(kind_q),
            mp_obj_new_int(ev->x),
            mp_obj_new_int(ev->y),
            mp_obj_new_int_from_uint(ev->buttons),
        };
        mp_call_function_n_kw(w->callback, 4, 0, call_args);
        nlr_pop();
    } else {
        handle_callback_exception(MP_OBJ_FROM_PTR(nlr.ret_val));
    }
}

static void cb_window_key(ttui_window_t *win, const ttos_event_t *ev, void *user) {
    (void)win;
    ttui_py_window_t *pw = (ttui_py_window_t *)user;
    if (!pw || !ev || pw->on_key_cb == mp_const_none) {
        return;
    }
    nlr_buf_t nlr;
    if (nlr_push(&nlr) == 0) {
        char ch_buf[1];
        mp_obj_t ch_obj;
        if (ev->ch >= 0x20u && ev->ch <= 0x7Eu) {
            ch_buf[0] = (char)ev->ch;
            ch_obj = mp_obj_new_str(ch_buf, 1);
        } else {
            ch_obj = mp_obj_new_str("", 0);
        }
        mp_obj_t call_args[3] = {
            mp_obj_new_int_from_uint(ev->key),
            ch_obj,
            mp_obj_new_int_from_uint(ev->mods),
        };
        mp_call_function_n_kw(pw->on_key_cb, 3, 0, call_args);
        nlr_pop();
    } else {
        handle_callback_exception(MP_OBJ_FROM_PTR(nlr.ret_val));
    }
}

static bool cb_window_close(ttui_window_t *win, void *user) {
    (void)win;
    ttui_py_window_t *pw = (ttui_py_window_t *)user;
    if (!pw || pw->on_close_cb == mp_const_none) {
        return true;
    }
    bool allow_close = true;
    nlr_buf_t nlr;
    if (nlr_push(&nlr) == 0) {
        mp_obj_t ret = mp_call_function_0(pw->on_close_cb);
        nlr_pop();
        if (ret == mp_const_false) {
            allow_close = false;
        }
    } else {
        handle_callback_exception(MP_OBJ_FROM_PTR(nlr.ret_val));
    }
    return allow_close;
}

static void cb_timer(ttui_window_t *win, int64_t timer_id, void *user) {
    (void)win;
    (void)timer_id;
    ttui_py_timer_t *pt = (ttui_py_timer_t *)user;
    if (!pt || pt->callback == mp_const_none) {
        return;
    }
    nlr_buf_t nlr;
    if (nlr_push(&nlr) == 0) {
        mp_call_function_0(pt->callback);
        nlr_pop();
    } else {
        handle_callback_exception(MP_OBJ_FROM_PTR(nlr.ret_val));
    }
}

/* ---- Timer dummy type (held inside Window.timers for GC) -------------------- */

static MP_DEFINE_CONST_OBJ_TYPE(
    ttui_py_timer_type,
    MP_QSTR_Timer,
    MP_TYPE_FLAG_NONE
);

/* ---- Widget type ------------------------------------------------------------ */

static ttui_window_t *widget_win(const ttui_py_widget_t *w) {
    if (!w || !w->parent || !w->parent->win) {
        mp_ttos_raise_oserror(TTOS_ERR_BADF);
    }
    return w->parent->win;
}

static mp_obj_t widget_set_text(mp_obj_t self_in, mp_obj_t text_obj) {
    ttui_py_widget_t *w = MP_OBJ_TO_PTR(self_in);
    check_rc(ttui_set_text(widget_win(w), w->id, mp_obj_str_get_str(text_obj)));
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_2(widget_set_text_obj, widget_set_text);

static mp_obj_t widget_get_text(mp_obj_t self_in) {
    ttui_py_widget_t *w = MP_OBJ_TO_PTR(self_in);
    ttui_window_t *win = widget_win(w);
    size_t cap = (w->kind == TTUI_TEXTBOX) ? (TTUI_TEXTBOX_MAX + 1u) : (TTUI_TEXT_MAX + 1u);
    char *buf = m_new(char, cap);
    int64_t len = ttui_get_text(win, w->id, buf, cap);
    if (len < 0) {
        m_del(char, buf, cap);
        mp_ttos_raise_oserror(len);
    }
    size_t actual = (size_t)len;
    if (actual >= cap) {
        actual = cap - 1u;
    }
    mp_obj_t res = mp_obj_new_str(buf, actual);
    m_del(char, buf, cap);
    return res;
}
static MP_DEFINE_CONST_FUN_OBJ_1(widget_get_text_obj, widget_get_text);

static mp_obj_t widget_append(mp_obj_t self_in, mp_obj_t text_obj) {
    ttui_py_widget_t *w = MP_OBJ_TO_PTR(self_in);
    check_rc(ttui_append_text(widget_win(w), w->id, mp_obj_str_get_str(text_obj)));
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_2(widget_append_obj, widget_append);

static mp_obj_t widget_clear(mp_obj_t self_in) {
    ttui_py_widget_t *w = MP_OBJ_TO_PTR(self_in);
    check_rc(ttui_set_text(widget_win(w), w->id, ""));
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_1(widget_clear_obj, widget_clear);

static mp_obj_t widget_set_value(mp_obj_t self_in, mp_obj_t val_obj) {
    ttui_py_widget_t *w = MP_OBJ_TO_PTR(self_in);
    int32_t v = (int32_t)mp_obj_get_int(val_obj);
    check_rc(ttui_set_value(widget_win(w), w->id, v));
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_2(widget_set_value_obj, widget_set_value);

static mp_obj_t widget_get_value(mp_obj_t self_in) {
    ttui_py_widget_t *w = MP_OBJ_TO_PTR(self_in);
    int64_t v = ttui_get_value(widget_win(w), w->id);
    check_rc(v);
    return mp_obj_new_int_from_ll(v);
}
static MP_DEFINE_CONST_FUN_OBJ_1(widget_get_value_obj, widget_get_value);

static mp_obj_t widget_show(mp_obj_t self_in) {
    ttui_py_widget_t *w = MP_OBJ_TO_PTR(self_in);
    check_rc(ttui_set_visible(widget_win(w), w->id, true));
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_1(widget_show_obj, widget_show);

static mp_obj_t widget_hide(mp_obj_t self_in) {
    ttui_py_widget_t *w = MP_OBJ_TO_PTR(self_in);
    check_rc(ttui_set_visible(widget_win(w), w->id, false));
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_1(widget_hide_obj, widget_hide);

static mp_obj_t widget_enable(mp_obj_t self_in) {
    ttui_py_widget_t *w = MP_OBJ_TO_PTR(self_in);
    check_rc(ttui_set_enabled(widget_win(w), w->id, true));
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_1(widget_enable_obj, widget_enable);

static mp_obj_t widget_disable(mp_obj_t self_in) {
    ttui_py_widget_t *w = MP_OBJ_TO_PTR(self_in);
    check_rc(ttui_set_enabled(widget_win(w), w->id, false));
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_1(widget_disable_obj, widget_disable);

static mp_obj_t widget_focus(mp_obj_t self_in) {
    ttui_py_widget_t *w = MP_OBJ_TO_PTR(self_in);
    check_rc(ttui_focus(widget_win(w), w->id));
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_1(widget_focus_obj, widget_focus);

static const mp_rom_map_elem_t ttui_py_widget_locals_table[] = {
    { MP_ROM_QSTR(MP_QSTR_set_text),  MP_ROM_PTR(&widget_set_text_obj) },
    { MP_ROM_QSTR(MP_QSTR_get_text),  MP_ROM_PTR(&widget_get_text_obj) },
    { MP_ROM_QSTR(MP_QSTR_append),    MP_ROM_PTR(&widget_append_obj) },
    { MP_ROM_QSTR(MP_QSTR_clear),     MP_ROM_PTR(&widget_clear_obj) },
    { MP_ROM_QSTR(MP_QSTR_set_value), MP_ROM_PTR(&widget_set_value_obj) },
    { MP_ROM_QSTR(MP_QSTR_get_value), MP_ROM_PTR(&widget_get_value_obj) },
    { MP_ROM_QSTR(MP_QSTR_show),      MP_ROM_PTR(&widget_show_obj) },
    { MP_ROM_QSTR(MP_QSTR_hide),      MP_ROM_PTR(&widget_hide_obj) },
    { MP_ROM_QSTR(MP_QSTR_enable),    MP_ROM_PTR(&widget_enable_obj) },
    { MP_ROM_QSTR(MP_QSTR_disable),   MP_ROM_PTR(&widget_disable_obj) },
    { MP_ROM_QSTR(MP_QSTR_focus),     MP_ROM_PTR(&widget_focus_obj) },
};
static MP_DEFINE_CONST_DICT(ttui_py_widget_locals_dict, ttui_py_widget_locals_table);

static MP_DEFINE_CONST_OBJ_TYPE(
    ttui_py_widget_type,
    MP_QSTR_Widget,
    MP_TYPE_FLAG_NONE,
    locals_dict, &ttui_py_widget_locals_dict
);

/* ---- Canvas type (inherits Widget methods) ---------------------------------- */

static mp_obj_t canvas_clear(size_t n_args, const mp_obj_t *pos_args, mp_map_t *kw_args) {
    enum { ARG_self, ARG_color };
    static const mp_arg_t allowed_args[] = {
        { MP_QSTR_self,  MP_ARG_REQUIRED | MP_ARG_OBJ, { .u_rom_obj = MP_ROM_NONE } },
        { MP_QSTR_color, MP_ARG_OBJ,                   { .u_rom_obj = MP_ROM_NONE } },
    };
    mp_arg_val_t args[MP_ARRAY_SIZE(allowed_args)];
    mp_arg_parse_all(n_args, pos_args, kw_args, MP_ARRAY_SIZE(allowed_args), allowed_args, args);

    ttui_py_widget_t *w = MP_OBJ_TO_PTR(args[ARG_self].u_obj);
    ttui_window_t *win = widget_win(w);
    uint32_t rgb = (args[ARG_color].u_obj == mp_const_none)
        ? ttui_color(win, TTUI_COLOR_PANEL)
        : (uint32_t)mp_obj_get_int(args[ARG_color].u_obj);
    check_rc(ttui_canvas_clear(win, w->id, rgb));
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_KW(canvas_clear_obj, 1, canvas_clear);

static mp_obj_t canvas_pixel(size_t n_args, const mp_obj_t *args) {
    (void)n_args;
    ttui_py_widget_t *w = MP_OBJ_TO_PTR(args[0]);
    int32_t x = (int32_t)mp_obj_get_int(args[1]);
    int32_t y = (int32_t)mp_obj_get_int(args[2]);
    uint32_t rgb = (uint32_t)mp_obj_get_int(args[3]);
    check_rc(ttui_canvas_pixel(widget_win(w), w->id, x, y, rgb));
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(canvas_pixel_obj, 4, 4, canvas_pixel);

static mp_obj_t canvas_rect(size_t n_args, const mp_obj_t *args) {
    (void)n_args;
    ttui_py_widget_t *w = MP_OBJ_TO_PTR(args[0]);
    int32_t x = (int32_t)mp_obj_get_int(args[1]);
    int32_t y = (int32_t)mp_obj_get_int(args[2]);
    int32_t rw = (int32_t)mp_obj_get_int(args[3]);
    int32_t rh = (int32_t)mp_obj_get_int(args[4]);
    uint32_t rgb = (uint32_t)mp_obj_get_int(args[5]);
    check_rc(ttui_canvas_rect(widget_win(w), w->id, x, y, rw, rh, rgb));
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(canvas_rect_obj, 6, 6, canvas_rect);

static mp_obj_t canvas_line(size_t n_args, const mp_obj_t *args) {
    (void)n_args;
    ttui_py_widget_t *w = MP_OBJ_TO_PTR(args[0]);
    int32_t x0 = (int32_t)mp_obj_get_int(args[1]);
    int32_t y0 = (int32_t)mp_obj_get_int(args[2]);
    int32_t x1 = (int32_t)mp_obj_get_int(args[3]);
    int32_t y1 = (int32_t)mp_obj_get_int(args[4]);
    uint32_t rgb = (uint32_t)mp_obj_get_int(args[5]);
    check_rc(ttui_canvas_line(widget_win(w), w->id, x0, y0, x1, y1, rgb));
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(canvas_line_obj, 6, 6, canvas_line);

static mp_obj_t canvas_text(size_t n_args, const mp_obj_t *pos_args, mp_map_t *kw_args) {
    enum { ARG_self, ARG_x, ARG_y, ARG_s, ARG_color };
    static const mp_arg_t allowed_args[] = {
        { MP_QSTR_self,  MP_ARG_REQUIRED | MP_ARG_OBJ, { .u_rom_obj = MP_ROM_NONE } },
        { MP_QSTR_x,     MP_ARG_REQUIRED | MP_ARG_INT, { .u_int = 0 } },
        { MP_QSTR_y,     MP_ARG_REQUIRED | MP_ARG_INT, { .u_int = 0 } },
        { MP_QSTR_s,     MP_ARG_REQUIRED | MP_ARG_OBJ, { .u_rom_obj = MP_ROM_NONE } },
        { MP_QSTR_color, MP_ARG_OBJ,                   { .u_rom_obj = MP_ROM_NONE } },
    };
    mp_arg_val_t args[MP_ARRAY_SIZE(allowed_args)];
    mp_arg_parse_all(n_args, pos_args, kw_args, MP_ARRAY_SIZE(allowed_args), allowed_args, args);

    ttui_py_widget_t *w = MP_OBJ_TO_PTR(args[ARG_self].u_obj);
    ttui_window_t *win = widget_win(w);
    const char *s = mp_obj_str_get_str(args[ARG_s].u_obj);
    uint32_t rgb = (args[ARG_color].u_obj == mp_const_none)
        ? ttui_color(win, TTUI_COLOR_FG)
        : (uint32_t)mp_obj_get_int(args[ARG_color].u_obj);
    check_rc(ttui_canvas_text(win, w->id, (int32_t)args[ARG_x].u_int, (int32_t)args[ARG_y].u_int, s, rgb));
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_KW(canvas_text_obj, 4, canvas_text);

static const mp_rom_map_elem_t ttui_py_canvas_locals_table[] = {
    { MP_ROM_QSTR(MP_QSTR_clear), MP_ROM_PTR(&canvas_clear_obj) },
    { MP_ROM_QSTR(MP_QSTR_pixel), MP_ROM_PTR(&canvas_pixel_obj) },
    { MP_ROM_QSTR(MP_QSTR_rect),  MP_ROM_PTR(&canvas_rect_obj) },
    { MP_ROM_QSTR(MP_QSTR_line),  MP_ROM_PTR(&canvas_line_obj) },
    { MP_ROM_QSTR(MP_QSTR_text),  MP_ROM_PTR(&canvas_text_obj) },
};
static MP_DEFINE_CONST_DICT(ttui_py_canvas_locals_dict, ttui_py_canvas_locals_table);

static MP_DEFINE_CONST_OBJ_TYPE(
    ttui_py_canvas_type,
    MP_QSTR_Canvas,
    MP_TYPE_FLAG_NONE,
    parent, &ttui_py_widget_type,
    locals_dict, &ttui_py_canvas_locals_dict
);

/* ---- Window type ------------------------------------------------------------ */

static ttui_window_t *require_win(const ttui_py_window_t *pw) {
    if (!pw || !pw->win) {
        mp_ttos_raise_oserror(TTOS_ERR_BADF);
    }
    return pw->win;
}

static ttui_py_widget_t *alloc_widget(ttui_py_window_t *pw, const mp_obj_type_t *type,
                                      int kind, mp_obj_t cb) {
    ttui_py_widget_t *w = mp_obj_malloc(ttui_py_widget_t, type);
    w->parent = pw;
    w->id = 0;
    w->kind = kind;
    w->callback = cb;
    return w;
}

static mp_obj_t win_add_label(size_t n_args, const mp_obj_t *pos_args, mp_map_t *kw_args) {
    enum { ARG_self, ARG_text, ARG_x, ARG_y };
    static const mp_arg_t allowed_args[] = {
        { MP_QSTR_self, MP_ARG_REQUIRED | MP_ARG_OBJ, { .u_rom_obj = MP_ROM_NONE } },
        { MP_QSTR_text, MP_ARG_REQUIRED | MP_ARG_OBJ, { .u_rom_obj = MP_ROM_NONE } },
        { MP_QSTR_x,    MP_ARG_INT,                   { .u_int = 0 } },
        { MP_QSTR_y,    MP_ARG_INT,                   { .u_int = 0 } },
    };
    mp_arg_val_t args[MP_ARRAY_SIZE(allowed_args)];
    mp_arg_parse_all(n_args, pos_args, kw_args, MP_ARRAY_SIZE(allowed_args), allowed_args, args);

    ttui_py_window_t *pw = MP_OBJ_TO_PTR(args[ARG_self].u_obj);
    ttui_window_t *win = require_win(pw);
    ttui_id_t id = ttui_add_label(win, mp_obj_str_get_str(args[ARG_text].u_obj),
                                  (int32_t)args[ARG_x].u_int, (int32_t)args[ARG_y].u_int);
    check_rc(id);

    ttui_py_widget_t *w = alloc_widget(pw, &ttui_py_widget_type, TTUI_LABEL, mp_const_none);
    w->id = id;
    mp_obj_list_append(pw->widgets, MP_OBJ_FROM_PTR(w));
    return MP_OBJ_FROM_PTR(w);
}
static MP_DEFINE_CONST_FUN_OBJ_KW(win_add_label_obj, 2, win_add_label);

static mp_obj_t win_add_button(size_t n_args, const mp_obj_t *pos_args, mp_map_t *kw_args) {
    enum { ARG_self, ARG_text, ARG_x, ARG_y, ARG_on_click, ARG_width };
    static const mp_arg_t allowed_args[] = {
        { MP_QSTR_self,     MP_ARG_REQUIRED | MP_ARG_OBJ, { .u_rom_obj = MP_ROM_NONE } },
        { MP_QSTR_text,     MP_ARG_REQUIRED | MP_ARG_OBJ, { .u_rom_obj = MP_ROM_NONE } },
        { MP_QSTR_x,        MP_ARG_INT,                   { .u_int = 0 } },
        { MP_QSTR_y,        MP_ARG_INT,                   { .u_int = 0 } },
        { MP_QSTR_on_click, MP_ARG_OBJ,                   { .u_rom_obj = MP_ROM_NONE } },
        { MP_QSTR_width,    MP_ARG_INT,                   { .u_int = 0 } },
    };
    mp_arg_val_t args[MP_ARRAY_SIZE(allowed_args)];
    mp_arg_parse_all(n_args, pos_args, kw_args, MP_ARRAY_SIZE(allowed_args), allowed_args, args);

    ttui_py_window_t *pw = MP_OBJ_TO_PTR(args[ARG_self].u_obj);
    ttui_window_t *win = require_win(pw);
    mp_obj_t cb = args[ARG_on_click].u_obj;
    ttui_py_widget_t *w = alloc_widget(pw, &ttui_py_widget_type, TTUI_BUTTON, cb);
    ttui_id_t id = ttui_add_button(win, mp_obj_str_get_str(args[ARG_text].u_obj),
                                   (int32_t)args[ARG_x].u_int, (int32_t)args[ARG_y].u_int,
                                   (int32_t)args[ARG_width].u_int,
                                   (cb != mp_const_none) ? cb_button_click : NULL, w);
    check_rc(id);
    w->id = id;
    mp_obj_list_append(pw->widgets, MP_OBJ_FROM_PTR(w));
    return MP_OBJ_FROM_PTR(w);
}
static MP_DEFINE_CONST_FUN_OBJ_KW(win_add_button_obj, 2, win_add_button);

static mp_obj_t win_add_input(size_t n_args, const mp_obj_t *pos_args, mp_map_t *kw_args) {
    enum { ARG_self, ARG_placeholder, ARG_x, ARG_y, ARG_width, ARG_on_submit };
    static const mp_arg_t allowed_args[] = {
        { MP_QSTR_self,        MP_ARG_REQUIRED | MP_ARG_OBJ, { .u_rom_obj = MP_ROM_NONE } },
        { MP_QSTR_placeholder, MP_ARG_OBJ,                   { .u_rom_obj = MP_ROM_QSTR(MP_QSTR_) } },
        { MP_QSTR_x,           MP_ARG_INT,                   { .u_int = 0 } },
        { MP_QSTR_y,           MP_ARG_INT,                   { .u_int = 0 } },
        { MP_QSTR_width,       MP_ARG_INT,                   { .u_int = 200 } },
        { MP_QSTR_on_submit,   MP_ARG_OBJ,                   { .u_rom_obj = MP_ROM_NONE } },
    };
    mp_arg_val_t args[MP_ARRAY_SIZE(allowed_args)];
    mp_arg_parse_all(n_args, pos_args, kw_args, MP_ARRAY_SIZE(allowed_args), allowed_args, args);

    ttui_py_window_t *pw = MP_OBJ_TO_PTR(args[ARG_self].u_obj);
    ttui_window_t *win = require_win(pw);
    mp_obj_t cb = args[ARG_on_submit].u_obj;
    ttui_py_widget_t *w = alloc_widget(pw, &ttui_py_widget_type, TTUI_INPUT, cb);
    ttui_id_t id = ttui_add_input(win, mp_obj_str_get_str(args[ARG_placeholder].u_obj),
                                  (int32_t)args[ARG_x].u_int, (int32_t)args[ARG_y].u_int,
                                  (int32_t)args[ARG_width].u_int,
                                  (cb != mp_const_none) ? cb_input_submit : NULL, w);
    check_rc(id);
    w->id = id;
    mp_obj_list_append(pw->widgets, MP_OBJ_FROM_PTR(w));
    return MP_OBJ_FROM_PTR(w);
}
static MP_DEFINE_CONST_FUN_OBJ_KW(win_add_input_obj, 1, win_add_input);

static mp_obj_t win_add_checkbox(size_t n_args, const mp_obj_t *pos_args, mp_map_t *kw_args) {
    enum { ARG_self, ARG_text, ARG_x, ARG_y, ARG_on_change };
    static const mp_arg_t allowed_args[] = {
        { MP_QSTR_self,      MP_ARG_REQUIRED | MP_ARG_OBJ, { .u_rom_obj = MP_ROM_NONE } },
        { MP_QSTR_text,      MP_ARG_REQUIRED | MP_ARG_OBJ, { .u_rom_obj = MP_ROM_NONE } },
        { MP_QSTR_x,         MP_ARG_INT,                   { .u_int = 0 } },
        { MP_QSTR_y,         MP_ARG_INT,                   { .u_int = 0 } },
        { MP_QSTR_on_change, MP_ARG_OBJ,                   { .u_rom_obj = MP_ROM_NONE } },
    };
    mp_arg_val_t args[MP_ARRAY_SIZE(allowed_args)];
    mp_arg_parse_all(n_args, pos_args, kw_args, MP_ARRAY_SIZE(allowed_args), allowed_args, args);

    ttui_py_window_t *pw = MP_OBJ_TO_PTR(args[ARG_self].u_obj);
    ttui_window_t *win = require_win(pw);
    mp_obj_t cb = args[ARG_on_change].u_obj;
    ttui_py_widget_t *w = alloc_widget(pw, &ttui_py_widget_type, TTUI_CHECKBOX, cb);
    ttui_id_t id = ttui_add_checkbox(win, mp_obj_str_get_str(args[ARG_text].u_obj),
                                     (int32_t)args[ARG_x].u_int, (int32_t)args[ARG_y].u_int,
                                     (cb != mp_const_none) ? cb_checkbox_change : NULL, w);
    check_rc(id);
    w->id = id;
    mp_obj_list_append(pw->widgets, MP_OBJ_FROM_PTR(w));
    return MP_OBJ_FROM_PTR(w);
}
static MP_DEFINE_CONST_FUN_OBJ_KW(win_add_checkbox_obj, 2, win_add_checkbox);

static mp_obj_t win_add_textbox(size_t n_args, const mp_obj_t *pos_args, mp_map_t *kw_args) {
    enum { ARG_self, ARG_x, ARG_y, ARG_width, ARG_height };
    static const mp_arg_t allowed_args[] = {
        { MP_QSTR_self,   MP_ARG_REQUIRED | MP_ARG_OBJ, { .u_rom_obj = MP_ROM_NONE } },
        { MP_QSTR_x,      MP_ARG_INT,                   { .u_int = 0 } },
        { MP_QSTR_y,      MP_ARG_INT,                   { .u_int = 0 } },
        { MP_QSTR_width,  MP_ARG_INT,                   { .u_int = 200 } },
        { MP_QSTR_height, MP_ARG_INT,                   { .u_int = 100 } },
    };
    mp_arg_val_t args[MP_ARRAY_SIZE(allowed_args)];
    mp_arg_parse_all(n_args, pos_args, kw_args, MP_ARRAY_SIZE(allowed_args), allowed_args, args);

    ttui_py_window_t *pw = MP_OBJ_TO_PTR(args[ARG_self].u_obj);
    ttui_window_t *win = require_win(pw);
    ttui_id_t id = ttui_add_textbox(win, (int32_t)args[ARG_x].u_int, (int32_t)args[ARG_y].u_int,
                                    (int32_t)args[ARG_width].u_int, (int32_t)args[ARG_height].u_int);
    check_rc(id);
    ttui_py_widget_t *w = alloc_widget(pw, &ttui_py_widget_type, TTUI_TEXTBOX, mp_const_none);
    w->id = id;
    mp_obj_list_append(pw->widgets, MP_OBJ_FROM_PTR(w));
    return MP_OBJ_FROM_PTR(w);
}
static MP_DEFINE_CONST_FUN_OBJ_KW(win_add_textbox_obj, 1, win_add_textbox);

static mp_obj_t win_add_progress(size_t n_args, const mp_obj_t *pos_args, mp_map_t *kw_args) {
    enum { ARG_self, ARG_x, ARG_y, ARG_width };
    static const mp_arg_t allowed_args[] = {
        { MP_QSTR_self,  MP_ARG_REQUIRED | MP_ARG_OBJ, { .u_rom_obj = MP_ROM_NONE } },
        { MP_QSTR_x,     MP_ARG_INT,                   { .u_int = 0 } },
        { MP_QSTR_y,     MP_ARG_INT,                   { .u_int = 0 } },
        { MP_QSTR_width, MP_ARG_INT,                   { .u_int = 200 } },
    };
    mp_arg_val_t args[MP_ARRAY_SIZE(allowed_args)];
    mp_arg_parse_all(n_args, pos_args, kw_args, MP_ARRAY_SIZE(allowed_args), allowed_args, args);

    ttui_py_window_t *pw = MP_OBJ_TO_PTR(args[ARG_self].u_obj);
    ttui_window_t *win = require_win(pw);
    ttui_id_t id = ttui_add_progress(win, (int32_t)args[ARG_x].u_int, (int32_t)args[ARG_y].u_int,
                                     (int32_t)args[ARG_width].u_int);
    check_rc(id);
    ttui_py_widget_t *w = alloc_widget(pw, &ttui_py_widget_type, TTUI_PROGRESS, mp_const_none);
    w->id = id;
    mp_obj_list_append(pw->widgets, MP_OBJ_FROM_PTR(w));
    return MP_OBJ_FROM_PTR(w);
}
static MP_DEFINE_CONST_FUN_OBJ_KW(win_add_progress_obj, 1, win_add_progress);

static mp_obj_t win_add_canvas(size_t n_args, const mp_obj_t *pos_args, mp_map_t *kw_args) {
    enum { ARG_self, ARG_x, ARG_y, ARG_width, ARG_height, ARG_on_mouse };
    static const mp_arg_t allowed_args[] = {
        { MP_QSTR_self,     MP_ARG_REQUIRED | MP_ARG_OBJ, { .u_rom_obj = MP_ROM_NONE } },
        { MP_QSTR_x,        MP_ARG_INT,                   { .u_int = 0 } },
        { MP_QSTR_y,        MP_ARG_INT,                   { .u_int = 0 } },
        { MP_QSTR_width,    MP_ARG_INT,                   { .u_int = 200 } },
        { MP_QSTR_height,   MP_ARG_INT,                   { .u_int = 100 } },
        { MP_QSTR_on_mouse, MP_ARG_OBJ,                   { .u_rom_obj = MP_ROM_NONE } },
    };
    mp_arg_val_t args[MP_ARRAY_SIZE(allowed_args)];
    mp_arg_parse_all(n_args, pos_args, kw_args, MP_ARRAY_SIZE(allowed_args), allowed_args, args);

    ttui_py_window_t *pw = MP_OBJ_TO_PTR(args[ARG_self].u_obj);
    ttui_window_t *win = require_win(pw);
    mp_obj_t cb = args[ARG_on_mouse].u_obj;
    ttui_py_widget_t *w = alloc_widget(pw, &ttui_py_canvas_type, TTUI_CANVAS, cb);
    ttui_id_t id = ttui_add_canvas(win, (int32_t)args[ARG_x].u_int, (int32_t)args[ARG_y].u_int,
                                   (int32_t)args[ARG_width].u_int, (int32_t)args[ARG_height].u_int,
                                   (cb != mp_const_none) ? cb_canvas_mouse : NULL, w);
    check_rc(id);
    w->id = id;
    mp_obj_list_append(pw->widgets, MP_OBJ_FROM_PTR(w));
    return MP_OBJ_FROM_PTR(w);
}
static MP_DEFINE_CONST_FUN_OBJ_KW(win_add_canvas_obj, 1, win_add_canvas);

static mp_obj_t win_on_key(mp_obj_t self_in, mp_obj_t cb) {
    ttui_py_window_t *pw = MP_OBJ_TO_PTR(self_in);
    ttui_window_t *win = require_win(pw);
    pw->on_key_cb = cb;
    check_rc(ttui_on_key(win, (cb != mp_const_none) ? cb_window_key : NULL, pw));
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_2(win_on_key_obj, win_on_key);

static mp_obj_t win_on_close(mp_obj_t self_in, mp_obj_t cb) {
    ttui_py_window_t *pw = MP_OBJ_TO_PTR(self_in);
    ttui_window_t *win = require_win(pw);
    pw->on_close_cb = cb;
    check_rc(ttui_on_close(win, (cb != mp_const_none) ? cb_window_close : NULL, pw));
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_2(win_on_close_obj, win_on_close);

static mp_obj_t win_every(mp_obj_t self_in, mp_obj_t ms_obj, mp_obj_t cb) {
    ttui_py_window_t *pw = MP_OBJ_TO_PTR(self_in);
    ttui_window_t *win = require_win(pw);
    mp_int_t ms = mp_obj_get_int(ms_obj);
    if (ms < 10) {
        mp_raise_ValueError(MP_ERROR_TEXT("timer interval must be >= 10 ms"));
    }
    ttui_py_timer_t *pt = mp_obj_malloc(ttui_py_timer_t, &ttui_py_timer_type);
    pt->parent = pw;
    pt->callback = cb;
    pt->timer_id = 0;

    int64_t tid = ttui_add_timer(win, (uint32_t)ms, cb_timer, pt);
    check_rc(tid);
    pt->timer_id = tid;
    mp_obj_list_append(pw->timers, MP_OBJ_FROM_PTR(pt));
    return mp_obj_new_int_from_ll(tid);
}
static MP_DEFINE_CONST_FUN_OBJ_3(win_every_obj, win_every);

static mp_obj_t win_cancel(mp_obj_t self_in, mp_obj_t tid_obj) {
    ttui_py_window_t *pw = MP_OBJ_TO_PTR(self_in);
    ttui_window_t *win = require_win(pw);
    int64_t tid = (int64_t)mp_obj_get_int(tid_obj);
    check_rc(ttui_remove_timer(win, tid));

    mp_obj_list_t *list = MP_OBJ_TO_PTR(pw->timers);
    for (size_t i = 0; i < list->len; ++i) {
        ttui_py_timer_t *pt = MP_OBJ_TO_PTR(list->items[i]);
        if (pt->timer_id == tid) {
            mp_obj_list_remove(pw->timers, list->items[i]);
            break;
        }
    }
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_2(win_cancel_obj, win_cancel);

static mp_obj_t win_set_title(mp_obj_t self_in, mp_obj_t title_obj) {
    ttui_py_window_t *pw = MP_OBJ_TO_PTR(self_in);
    check_rc(ttui_set_title(require_win(pw), mp_obj_str_get_str(title_obj)));
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_2(win_set_title_obj, win_set_title);

static mp_obj_t win_close(mp_obj_t self_in) {
    ttui_py_window_t *pw = MP_OBJ_TO_PTR(self_in);
    if (pw->win) {
        ttui_close(pw->win);
    }
    win_list_remove(pw);
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_1(win_close_obj, win_close);

static mp_obj_t win_run(mp_obj_t self_in) {
    ttui_py_window_t *pw = MP_OBJ_TO_PTR(self_in);
    ttui_window_t *win = require_win(pw);
    int64_t rc = ttui_run(win);
    prune_closed_windows();
    check_pending_sysexit();
    check_rc(rc);
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_1(win_run_obj, win_run);

static mp_obj_t win_is_dark(mp_obj_t self_in) {
    ttui_py_window_t *pw = MP_OBJ_TO_PTR(self_in);
    return mp_obj_new_bool(ttui_is_dark(require_win(pw)));
}
static MP_DEFINE_CONST_FUN_OBJ_1(win_is_dark_obj, win_is_dark);

static mp_obj_t win_del(mp_obj_t self_in) {
    ttui_py_window_t *pw = MP_OBJ_TO_PTR(self_in);
    win_list_remove(pw);
    if (pw->win) {
        ttui_window_destroy(pw->win);
        pw->win = NULL;
    }
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_1(win_del_obj, win_del);

static mp_obj_t win_make_new(const mp_obj_type_t *type, size_t n_args, size_t n_kw, const mp_obj_t *all_args) {
    enum { ARG_title, ARG_width, ARG_height };
    static const mp_arg_t allowed_args[] = {
        { MP_QSTR_title,  MP_ARG_OBJ, { .u_rom_obj = MP_ROM_NONE } },
        { MP_QSTR_width,  MP_ARG_INT, { .u_int = 360 } },
        { MP_QSTR_height, MP_ARG_INT, { .u_int = 220 } },
    };
    mp_arg_val_t args[MP_ARRAY_SIZE(allowed_args)];
    mp_arg_parse_all_kw_array(n_args, n_kw, all_args, MP_ARRAY_SIZE(allowed_args), allowed_args, args);

    const char *title = (args[ARG_title].u_obj == mp_const_none)
        ? "TT-UI"
        : mp_obj_str_get_str(args[ARG_title].u_obj);

    ttui_window_t *win = ttui_window_create(title, (int32_t)args[ARG_width].u_int,
                                            (int32_t)args[ARG_height].u_int);
    if (!win) {
        mp_ttos_raise_oserror(ttui_last_error());
    }

    ttui_py_window_t *pw = mp_obj_malloc_with_finaliser(ttui_py_window_t, type);
    pw->win = win;
    pw->widgets = mp_obj_new_list(0, NULL);
    pw->timers = mp_obj_new_list(0, NULL);
    pw->on_key_cb = mp_const_none;
    pw->on_close_cb = mp_const_none;
    pw->in_list = false;
    pw->next = NULL;
    win_list_add(pw);
    return MP_OBJ_FROM_PTR(pw);
}

static void win_attr(mp_obj_t self_in, qstr attr, mp_obj_t *dest) {
    if (dest[0] != MP_OBJ_NULL) {
        return; /* read-only properties */
    }
    ttui_py_window_t *pw = MP_OBJ_TO_PTR(self_in);
    if (attr == MP_QSTR_width) {
        dest[0] = mp_obj_new_int(pw->win ? ttui_width(pw->win) : 0);
        return;
    }
    if (attr == MP_QSTR_height) {
        dest[0] = mp_obj_new_int(pw->win ? ttui_height(pw->win) : 0);
        return;
    }
    /* Fall through to locals_dict lookup. */
    dest[1] = MP_OBJ_SENTINEL;
}

static const mp_rom_map_elem_t ttui_py_window_locals_table[] = {
    { MP_ROM_QSTR(MP_QSTR_add_label),    MP_ROM_PTR(&win_add_label_obj) },
    { MP_ROM_QSTR(MP_QSTR_add_button),   MP_ROM_PTR(&win_add_button_obj) },
    { MP_ROM_QSTR(MP_QSTR_add_input),    MP_ROM_PTR(&win_add_input_obj) },
    { MP_ROM_QSTR(MP_QSTR_add_checkbox), MP_ROM_PTR(&win_add_checkbox_obj) },
    { MP_ROM_QSTR(MP_QSTR_add_textbox),  MP_ROM_PTR(&win_add_textbox_obj) },
    { MP_ROM_QSTR(MP_QSTR_add_progress), MP_ROM_PTR(&win_add_progress_obj) },
    { MP_ROM_QSTR(MP_QSTR_add_canvas),   MP_ROM_PTR(&win_add_canvas_obj) },
    { MP_ROM_QSTR(MP_QSTR_on_key),       MP_ROM_PTR(&win_on_key_obj) },
    { MP_ROM_QSTR(MP_QSTR_on_close),     MP_ROM_PTR(&win_on_close_obj) },
    { MP_ROM_QSTR(MP_QSTR_every),        MP_ROM_PTR(&win_every_obj) },
    { MP_ROM_QSTR(MP_QSTR_cancel),       MP_ROM_PTR(&win_cancel_obj) },
    { MP_ROM_QSTR(MP_QSTR_set_title),    MP_ROM_PTR(&win_set_title_obj) },
    { MP_ROM_QSTR(MP_QSTR_close),        MP_ROM_PTR(&win_close_obj) },
    { MP_ROM_QSTR(MP_QSTR_run),          MP_ROM_PTR(&win_run_obj) },
    { MP_ROM_QSTR(MP_QSTR_is_dark),      MP_ROM_PTR(&win_is_dark_obj) },
    { MP_ROM_QSTR(MP_QSTR___del__),      MP_ROM_PTR(&win_del_obj) },
};
static MP_DEFINE_CONST_DICT(ttui_py_window_locals_dict, ttui_py_window_locals_table);

static MP_DEFINE_CONST_OBJ_TYPE(
    ttui_py_window_type,
    MP_QSTR_Window,
    MP_TYPE_FLAG_NONE,
    make_new, win_make_new,
    attr, win_attr,
    locals_dict, &ttui_py_window_locals_dict
);

/* ---- Module-level functions ------------------------------------------------- */

static mp_obj_t mod_ttui_pump(size_t n_args, const mp_obj_t *pos_args, mp_map_t *kw_args) {
    enum { ARG_timeout_ms };
    static const mp_arg_t allowed_args[] = {
        { MP_QSTR_timeout_ms, MP_ARG_INT, { .u_int = 0 } },
    };
    mp_arg_val_t args[MP_ARRAY_SIZE(allowed_args)];
    mp_arg_parse_all(n_args, pos_args, kw_args, MP_ARRAY_SIZE(allowed_args), allowed_args, args);

    int64_t rc = ttui_pump((int64_t)args[ARG_timeout_ms].u_int);
    prune_closed_windows();
    check_pending_sysexit();
    check_rc(rc);
    return mp_obj_new_int_from_ll(rc);
}
static MP_DEFINE_CONST_FUN_OBJ_KW(mod_ttui_pump_obj, 0, mod_ttui_pump);

static mp_obj_t mod_ttui_color(mp_obj_t role_obj) {
    int role = (int)mp_obj_get_int(role_obj);
    ttui_py_window_t *head = (ttui_py_window_t *)MP_STATE_PORT(ttui_win_head);
    if (head && head->win) {
        return mp_obj_new_int_from_uint(ttui_color(head->win, role));
    }
    /* Fallback when no window is open yet: query system theme directly. */
    static const uint32_t PALETTE_LIGHT[8] = {
        0xFFFFFFu, 0x1D1D1Fu, 0x57606Au, 0x007AFFu,
        0xF3F6FAu, 0x28CD41u, 0xFF9F0Au, 0xFF5F56u,
    };
    static const uint32_t PALETTE_DARK[8] = {
        0x1E222Du, 0xF5F5F7u, 0x8B949Eu, 0x0A84FFu,
        0x262B38u, 0x28CD41u, 0xFF9F0Au, 0xFF5F56u,
    };
    ttos_sysinfo_t si;
    memset(&si, 0, sizeof(si));
    bool dark = (ttos_sysinfo(&si) == TTOS_OK) && (si.theme_dark != 0);
    if (role < 0 || role >= 8) {
        role = TTUI_COLOR_FG;
    }
    return mp_obj_new_int_from_uint(dark ? PALETTE_DARK[role] : PALETTE_LIGHT[role]);
}
static MP_DEFINE_CONST_FUN_OBJ_1(mod_ttui_color_obj, mod_ttui_color);

static const mp_rom_map_elem_t mp_module_tt_ui_globals_table[] = {
    { MP_ROM_QSTR(MP_QSTR___name__),      MP_ROM_QSTR(MP_QSTR_tt_ui) },
    { MP_ROM_QSTR(MP_QSTR_Window),        MP_ROM_PTR(&ttui_py_window_type) },
    { MP_ROM_QSTR(MP_QSTR_Widget),        MP_ROM_PTR(&ttui_py_widget_type) },
    { MP_ROM_QSTR(MP_QSTR_Canvas),        MP_ROM_PTR(&ttui_py_canvas_type) },
    { MP_ROM_QSTR(MP_QSTR_pump),          MP_ROM_PTR(&mod_ttui_pump_obj) },
    { MP_ROM_QSTR(MP_QSTR_color),         MP_ROM_PTR(&mod_ttui_color_obj) },

    /* Keys (TTOS_KEY_*) */
    { MP_ROM_QSTR(MP_QSTR_KEY_ENTER),     MP_ROM_INT(TTOS_KEY_ENTER) },
    { MP_ROM_QSTR(MP_QSTR_KEY_ESCAPE),    MP_ROM_INT(TTOS_KEY_ESCAPE) },
    { MP_ROM_QSTR(MP_QSTR_KEY_TAB),       MP_ROM_INT(TTOS_KEY_TAB) },
    { MP_ROM_QSTR(MP_QSTR_KEY_BACKSPACE), MP_ROM_INT(TTOS_KEY_BACKSPACE) },
    { MP_ROM_QSTR(MP_QSTR_KEY_UP),        MP_ROM_INT(TTOS_KEY_UP) },
    { MP_ROM_QSTR(MP_QSTR_KEY_DOWN),      MP_ROM_INT(TTOS_KEY_DOWN) },
    { MP_ROM_QSTR(MP_QSTR_KEY_LEFT),      MP_ROM_INT(TTOS_KEY_LEFT) },
    { MP_ROM_QSTR(MP_QSTR_KEY_RIGHT),     MP_ROM_INT(TTOS_KEY_RIGHT) },

    /* Modifiers (TTOS_MOD_*) */
    { MP_ROM_QSTR(MP_QSTR_MOD_SHIFT),     MP_ROM_INT(TTOS_MOD_SHIFT) },
    { MP_ROM_QSTR(MP_QSTR_MOD_CTRL),      MP_ROM_INT(TTOS_MOD_CTRL) },
    { MP_ROM_QSTR(MP_QSTR_MOD_ALT),       MP_ROM_INT(TTOS_MOD_ALT) },

    /* Theme colour roles (TTUI_COLOR_*) */
    { MP_ROM_QSTR(MP_QSTR_BG),            MP_ROM_INT(TTUI_COLOR_BG) },
    { MP_ROM_QSTR(MP_QSTR_FG),            MP_ROM_INT(TTUI_COLOR_FG) },
    { MP_ROM_QSTR(MP_QSTR_MUTED),         MP_ROM_INT(TTUI_COLOR_MUTED) },
    { MP_ROM_QSTR(MP_QSTR_ACCENT),        MP_ROM_INT(TTUI_COLOR_ACCENT) },
    { MP_ROM_QSTR(MP_QSTR_PANEL),         MP_ROM_INT(TTUI_COLOR_PANEL) },
    { MP_ROM_QSTR(MP_QSTR_OK),            MP_ROM_INT(TTUI_COLOR_OK) },
    { MP_ROM_QSTR(MP_QSTR_WARN),          MP_ROM_INT(TTUI_COLOR_WARN) },
    { MP_ROM_QSTR(MP_QSTR_DANGER),        MP_ROM_INT(TTUI_COLOR_DANGER) },
};
static MP_DEFINE_CONST_DICT(mp_module_tt_ui_globals, mp_module_tt_ui_globals_table);

const mp_obj_module_t mp_module_tt_ui = {
    .base = { &mp_type_module },
    .globals = (mp_obj_dict_t *)&mp_module_tt_ui_globals,
};

MP_REGISTER_MODULE(MP_QSTR_tt_ui, mp_module_tt_ui);
