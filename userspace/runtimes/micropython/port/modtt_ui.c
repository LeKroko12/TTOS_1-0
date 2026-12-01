/* TTOS 1.0 - MicroPython module `tt_ui` binding userspace/tt_ui (spec rev 4 §7.7,
 * rev 7 §7.7: clipboard_get/clipboard_set, Widget.copy/cut/paste,
 * rev 9 §5.14: key events deliver ch as the Unicode code point string,
 * rev 10 §7.31: resizable windows, anchors, parents, lists, tabs, scroll areas,
 * menus, dialogs, editor; selections and cursor columns as code point indices)
 *
 * GC safety:
 *   - Every open Window is linked into the root-pointer list `ttui_win_head`
 *     until it is closed. Each Window retains references to all its Widgets,
 *     Timers and callbacks so the GC never collects live callback objects.
 * Callback safety:
 *   - Every C->Python callback runs under nlr_push(). Normal exceptions print
 *     their traceback to fd 2 and let the loop continue; SystemExit closes all
 *     open windows and re-raises once ttui_run()/ttui_pump() returns.
 *   - One-shot callbacks (popup menu, dialogs) live in Window.extras until they
 *     ran. Closing a window with an open dialog calls its callback with None/-1
 *     (spec rev 10 §7.26 no. 13). While a window is destroyed by the finaliser,
 *     the interpreter cleanup or a SystemExit, no Python callback runs
 *     (g_cb_suppress): the VM may be inside the GC or shutting down.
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
    mp_obj_t extras;        /* one-shot callback holders (popup menu, dialogs) */
    mp_obj_t on_key_cb;
    mp_obj_t on_close_cb;
    mp_obj_t on_resize_cb;
    bool in_list;
    ttui_py_window_t *next;
};

typedef struct _ttui_py_widget_t {
    mp_obj_base_t base;
    ttui_py_window_t *parent;
    ttui_id_t id;
    int kind;
    mp_obj_t callback;      /* click/submit/change/mouse/pick; list: on_select   */
    mp_obj_t callback2;     /* list: on_activate                                  */
    mp_obj_t callback3;     /* list: on_context                                   */
} ttui_py_widget_t;

typedef struct _ttui_py_timer_t {
    mp_obj_base_t base;
    ttui_py_window_t *parent;
    int64_t timer_id;
    mp_obj_t callback;
} ttui_py_timer_t;

/* One-shot callback of a popup menu or dialog (held in Window.extras). */
typedef struct _ttui_py_cb_t {
    mp_obj_base_t base;
    ttui_py_window_t *parent;
    mp_obj_t callback;
} ttui_py_cb_t;

/* > 0: C->Python callbacks are skipped (finaliser, cleanup, SystemExit). */
static int g_cb_suppress;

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
    ++g_cb_suppress;
    ttui_py_window_t *cur = (ttui_py_window_t *)MP_STATE_PORT(ttui_win_head);
    while (cur) {
        ttui_py_window_t *next = cur->next;
        if (cur->win && ttui_is_open(cur->win)) {
            ttui_close(cur->win);
        }
        cur = next;
    }
    --g_cb_suppress;
}

void mp_ttui_cleanup_all(void) {
    ++g_cb_suppress;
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
    --g_cb_suppress;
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
    if (g_cb_suppress || !w || w->callback == mp_const_none) {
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
    if (g_cb_suppress || !w || w->callback == mp_const_none) {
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
    if (g_cb_suppress || !w || w->callback == mp_const_none) {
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
    if (g_cb_suppress || !w || !ev || w->callback == mp_const_none) {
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

/* UTF-8 encoding of a Unicode scalar value; 0 bytes for 0, surrogates and
 * values above U+10FFFF. out must hold 4 bytes. */
static size_t utf8_encode_cp(uint32_t cp, char *out) {
    if (cp == 0u || (cp >= 0xD800u && cp <= 0xDFFFu) || cp > 0x10FFFFu) {
        return 0;
    }
    if (cp < 0x80u) {
        out[0] = (char)cp;
        return 1;
    }
    if (cp < 0x800u) {
        out[0] = (char)(0xC0u | (cp >> 6));
        out[1] = (char)(0x80u | (cp & 0x3Fu));
        return 2;
    }
    if (cp < 0x10000u) {
        out[0] = (char)(0xE0u | (cp >> 12));
        out[1] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
        out[2] = (char)(0x80u | (cp & 0x3Fu));
        return 3;
    }
    out[0] = (char)(0xF0u | (cp >> 18));
    out[1] = (char)(0x80u | ((cp >> 12) & 0x3Fu));
    out[2] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
    out[3] = (char)(0x80u | (cp & 0x3Fu));
    return 4;
}

static void cb_window_key(ttui_window_t *win, const ttos_event_t *ev, void *user) {
    (void)win;
    ttui_py_window_t *pw = (ttui_py_window_t *)user;
    if (g_cb_suppress || !pw || !ev || pw->on_key_cb == mp_const_none) {
        return;
    }
    nlr_buf_t nlr;
    if (nlr_push(&nlr) == 0) {
        /* ch = str with exactly the Unicode code point of the key, "" for 0
         * (spec rev 9 §5.14). Values that are no Unicode scalar also give "". */
        char ch_buf[4];
        const size_t ch_len = utf8_encode_cp(ev->ch, ch_buf);
        mp_obj_t ch_obj = mp_obj_new_str(ch_buf, ch_len);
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
    if (g_cb_suppress || !pw || pw->on_close_cb == mp_const_none) {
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
    if (g_cb_suppress || !pt || pt->callback == mp_const_none) {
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

/* ---- rev 10 helpers (spec rev 10 §7.31) ---------------------------------------- */

/* Byte offset of code point index cp in s[0..len) (clamped to len). */
static size_t utf8_cp_to_byte(const char *s, size_t len, mp_int_t cp) {
    if (cp <= 0) {
        return 0;
    }
    size_t i = 0;
    mp_int_t n = 0;
    while (i < len) {
        if (n == cp) {
            return i;
        }
        ++i;
        while (i < len && (((uint8_t)s[i]) & 0xC0u) == 0x80u) {
            ++i;
        }
        ++n;
    }
    return len;
}

/* Code point index of byte offset off in s[0..len). */
static mp_int_t utf8_byte_to_cp(const char *s, size_t len, size_t off) {
    if (off > len) {
        off = len;
    }
    mp_int_t n = 0;
    for (size_t i = 0; i < off; ++i) {
        if ((((uint8_t)s[i]) & 0xC0u) != 0x80u) {
            ++n;
        }
    }
    return n;
}

/* Text buffer size for ttui_get_text by widget kind (incl. NUL). */
static size_t text_cap_for(int kind) {
    if (kind == TTUI_TEXTBOX) {
        return (size_t)TTUI_TEXTBOX_MAX + 1u;
    }
    if (kind == TTUI_EDITOR) {
        return (size_t)TTUI_EDITOR_MAX + 1u;
    }
    return (size_t)TTUI_TEXT_MAX + 1u;
}

/* Copies the widget text into a new m_new buffer (*cap_out bytes, NUL-terminated),
 * *len_out = stored length. The caller releases it with m_del(char, buf, *cap_out). */
static char *fetch_text(ttui_window_t *win, const ttui_py_widget_t *w, size_t *len_out, size_t *cap_out) {
    const size_t cap = text_cap_for(w->kind);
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
    buf[actual] = '\0';
    *len_out = actual;
    *cap_out = cap;
    return buf;
}

/* Fills out[0..n) with the str items of a list/tuple, n <= max (else OSError INVAL).
 * The pointers stay valid while seq is alive (str data is NUL-terminated). */
static size_t str_items(mp_obj_t seq, const char **out, size_t max) {
    size_t n = 0;
    mp_obj_t *items = NULL;
    mp_obj_get_array(seq, &n, &items);
    if (n > max) {
        mp_ttos_raise_oserror(TTOS_ERR_INVAL);
    }
    for (size_t i = 0; i < n; ++i) {
        out[i] = mp_obj_str_get_str(items[i]);
    }
    return n;
}

/* Removes holder from pw->extras (one-shot menus and dialogs). */
static void extras_remove(ttui_py_window_t *pw, mp_obj_t holder) {
    if (!pw || pw->extras == MP_OBJ_NULL) {
        return;
    }
    mp_obj_list_t *list = MP_OBJ_TO_PTR(pw->extras);
    for (size_t i = 0; i < list->len; ++i) {
        if (list->items[i] == holder) {
            mp_obj_list_remove(pw->extras, holder);
            return;
        }
    }
}

/* ---- rev 10 trampolines ---------------------------------------------------------- */

static void call_py_ints(mp_obj_t fn, size_t n, const mp_int_t *vals) {
    if (g_cb_suppress || fn == MP_OBJ_NULL || fn == mp_const_none) {
        return;
    }
    nlr_buf_t nlr;
    if (nlr_push(&nlr) == 0) {
        mp_obj_t args[2];
        for (size_t i = 0; i < n && i < 2; ++i) {
            args[i] = mp_obj_new_int(vals[i]);
        }
        mp_call_function_n_kw(fn, n, 0, args);
        nlr_pop();
    } else {
        handle_callback_exception(MP_OBJ_FROM_PTR(nlr.ret_val));
    }
}

static void cb_list_select(ttui_window_t *win, ttui_id_t id, int32_t row, void *user) {
    (void)win;
    (void)id;
    ttui_py_widget_t *w = (ttui_py_widget_t *)user;
    if (w) {
        mp_int_t v = row;
        call_py_ints(w->callback, 1, &v);
    }
}

static void cb_list_activate(ttui_window_t *win, ttui_id_t id, int32_t row, void *user) {
    (void)win;
    (void)id;
    ttui_py_widget_t *w = (ttui_py_widget_t *)user;
    if (w) {
        mp_int_t v = row;
        call_py_ints(w->callback2, 1, &v);
    }
}

static void cb_list_context(ttui_window_t *win, ttui_id_t id, int32_t row, void *user) {
    (void)win;
    (void)id;
    ttui_py_widget_t *w = (ttui_py_widget_t *)user;
    if (w) {
        mp_int_t v = row;
        call_py_ints(w->callback3, 1, &v);
    }
}

/* Tabs: on_change(index). */
static void cb_tabs_change(ttui_window_t *win, ttui_id_t id, void *user) {
    ttui_py_widget_t *w = (ttui_py_widget_t *)user;
    if (!w) {
        return;
    }
    int64_t v = ttui_get_value(win, id);
    if (v < 0) {
        return;
    }
    mp_int_t iv = (mp_int_t)v;
    call_py_ints(w->callback, 1, &iv);
}

/* Editor: on_change() without arguments (the text can be 48 KiB). */
static void cb_editor_change(ttui_window_t *win, ttui_id_t id, void *user) {
    (void)win;
    (void)id;
    ttui_py_widget_t *w = (ttui_py_widget_t *)user;
    if (w) {
        call_py_ints(w->callback, 0, NULL);
    }
}

/* Menu button: on_pick(index), -1 = cancelled. */
static void cb_menu_button_pick(ttui_window_t *win, int32_t item, void *user) {
    (void)win;
    ttui_py_widget_t *w = (ttui_py_widget_t *)user;
    if (w) {
        mp_int_t v = item;
        call_py_ints(w->callback, 1, &v);
    }
}

/* One-shot holders (popup menu, dialogs): removed from the window after the call. */
static void cb_popup_pick(ttui_window_t *win, int32_t item, void *user) {
    (void)win;
    ttui_py_cb_t *h = (ttui_py_cb_t *)user;
    if (!h) {
        return;
    }
    mp_int_t v = item;
    call_py_ints(h->callback, 1, &v);
    extras_remove(h->parent, MP_OBJ_FROM_PTR(h));
}

static void cb_choice_done(ttui_window_t *win, int32_t button, void *user) {
    (void)win;
    ttui_py_cb_t *h = (ttui_py_cb_t *)user;
    if (!h) {
        return;
    }
    mp_int_t v = button;
    call_py_ints(h->callback, 1, &v);
    extras_remove(h->parent, MP_OBJ_FROM_PTR(h));
}

/* file_dialog / input_dialog: on_done(str) or on_done(None). */
static void cb_text_done(ttui_window_t *win, const char *text_or_null, void *user) {
    (void)win;
    ttui_py_cb_t *h = (ttui_py_cb_t *)user;
    if (!h) {
        return;
    }
    if (!g_cb_suppress && h->callback != mp_const_none) {
        nlr_buf_t nlr;
        if (nlr_push(&nlr) == 0) {
            mp_obj_t arg = mp_const_none;
            if (text_or_null) {
                arg = mp_ttos_new_str_lossy((const uint8_t *)text_or_null, strlen(text_or_null));
            }
            mp_call_function_1(h->callback, arg);
            nlr_pop();
        } else {
            handle_callback_exception(MP_OBJ_FROM_PTR(nlr.ret_val));
        }
    }
    extras_remove(h->parent, MP_OBJ_FROM_PTR(h));
}

/* Window resize: on_resize(width, height). */
static void cb_window_resize(ttui_window_t *win, int32_t width, int32_t height, void *user) {
    (void)win;
    ttui_py_window_t *pw = (ttui_py_window_t *)user;
    if (pw) {
        mp_int_t v[2] = { width, height };
        call_py_ints(pw->on_resize_cb, 2, v);
    }
}

/* ---- Timer dummy type (held inside Window.timers for GC) -------------------- */

static MP_DEFINE_CONST_OBJ_TYPE(
    ttui_py_timer_type,
    MP_QSTR_Timer,
    MP_TYPE_FLAG_NONE
);

/* One-shot callback holder type (held inside Window.extras for GC). */
static MP_DEFINE_CONST_OBJ_TYPE(
    ttui_py_cb_type,
    MP_QSTR_Callback,
    MP_TYPE_FLAG_NONE
);

/* ---- Widget type ------------------------------------------------------------ */

static const mp_obj_type_t ttui_py_widget_type;   /* defined below the method table */

static ttui_window_t *widget_win(const ttui_py_widget_t *w) {
    if (!w || !w->parent || !w->parent->win) {
        mp_ttos_raise_oserror(TTOS_ERR_BADF);
    }
    return w->parent->win;
}

static mp_obj_t widget_set_text(mp_obj_t self_in, mp_obj_t text_obj) {
    ttui_py_widget_t *w = MP_OBJ_TO_PTR(self_in);
    if (w->kind == TTUI_EDITOR) {
        /* whole text up to TTUI_EDITOR_MAX (TOOBIG beyond), cursor 0/0 (rev 10 §7.26) */
        size_t len = 0;
        const char *data = mp_obj_str_get_data(text_obj, &len);
        check_rc(ttui_editor_set_text(widget_win(w), w->id, data, len));
        return mp_const_none;
    }
    check_rc(ttui_set_text(widget_win(w), w->id, mp_obj_str_get_str(text_obj)));
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_2(widget_set_text_obj, widget_set_text);

static mp_obj_t widget_get_text(mp_obj_t self_in) {
    ttui_py_widget_t *w = MP_OBJ_TO_PTR(self_in);
    ttui_window_t *win = widget_win(w);
    if (w->kind == TTUI_EDITOR) {
        size_t len = 0;
        size_t ecap = 0;
        char *ebuf = fetch_text(win, w, &len, &ecap);
        mp_obj_t res = mp_ttos_new_str_lossy((const uint8_t *)ebuf, len);
        m_del(char, ebuf, ecap);
        return res;
    }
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

/* Clipboard (spec rev 7 §7.6, §7.7). Errors -> OSError (negative TTOS_ERR_*). */
static mp_obj_t widget_copy(mp_obj_t self_in) {
    ttui_py_widget_t *w = MP_OBJ_TO_PTR(self_in);
    check_rc(ttui_copy(widget_win(w), w->id));
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_1(widget_copy_obj, widget_copy);

static mp_obj_t widget_cut(mp_obj_t self_in) {
    ttui_py_widget_t *w = MP_OBJ_TO_PTR(self_in);
    check_rc(ttui_cut(widget_win(w), w->id));
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_1(widget_cut_obj, widget_cut);

/* paste() -> int: inserted bytes (0 for an empty clipboard). */
static mp_obj_t widget_paste(mp_obj_t self_in) {
    ttui_py_widget_t *w = MP_OBJ_TO_PTR(self_in);
    int64_t rc = ttui_paste(widget_win(w), w->id);
    check_rc(rc);
    return mp_obj_new_int_from_ll(rc);
}
static MP_DEFINE_CONST_FUN_OBJ_1(widget_paste_obj, widget_paste);

/* ---- rev 10 Widget methods (spec rev 10 §7.31) ------------------------------------- */

static mp_obj_t widget_set_rect(size_t n_args, const mp_obj_t *args) {
    (void)n_args;
    ttui_py_widget_t *w = MP_OBJ_TO_PTR(args[0]);
    check_rc(ttui_set_rect(widget_win(w), w->id, (int32_t)mp_obj_get_int(args[1]),
                           (int32_t)mp_obj_get_int(args[2]), (int32_t)mp_obj_get_int(args[3]),
                           (int32_t)mp_obj_get_int(args[4])));
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(widget_set_rect_obj, 5, 5, widget_set_rect);

static mp_obj_t widget_set_anchor(mp_obj_t self_in, mp_obj_t anchors_obj) {
    ttui_py_widget_t *w = MP_OBJ_TO_PTR(self_in);
    check_rc(ttui_set_anchor(widget_win(w), w->id, (uint32_t)mp_obj_get_int(anchors_obj)));
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_2(widget_set_anchor_obj, widget_set_anchor);

/* set_parent(parent, page=0): parent = Widget of the same window (tabs, scroll),
 * None or 0 = the window itself. */
static mp_obj_t widget_set_parent(size_t n_args, const mp_obj_t *pos_args, mp_map_t *kw_args) {
    enum { ARG_self, ARG_parent, ARG_page };
    static const mp_arg_t allowed_args[] = {
        { MP_QSTR_self,   MP_ARG_REQUIRED | MP_ARG_OBJ, { .u_rom_obj = MP_ROM_NONE } },
        { MP_QSTR_parent, MP_ARG_REQUIRED | MP_ARG_OBJ, { .u_rom_obj = MP_ROM_NONE } },
        { MP_QSTR_page,   MP_ARG_INT,                   { .u_int = 0 } },
    };
    mp_arg_val_t args[MP_ARRAY_SIZE(allowed_args)];
    mp_arg_parse_all(n_args, pos_args, kw_args, MP_ARRAY_SIZE(allowed_args), allowed_args, args);
    ttui_py_widget_t *w = MP_OBJ_TO_PTR(args[ARG_self].u_obj);
    ttui_window_t *win = widget_win(w);
    ttui_id_t parent_id = 0;
    mp_obj_t p = args[ARG_parent].u_obj;
    if (p == mp_const_none || (mp_obj_is_int(p) && mp_obj_get_int(p) == 0)) {
        parent_id = 0;
    } else if (mp_obj_is_obj(p) && mp_obj_is_subclass_fast(MP_OBJ_FROM_PTR(mp_obj_get_type(p)),
                                                           MP_OBJ_FROM_PTR(&ttui_py_widget_type))) {
        ttui_py_widget_t *pwid = MP_OBJ_TO_PTR(p);
        if (pwid->parent != w->parent) {
            mp_ttos_raise_oserror(TTOS_ERR_INVAL);   /* parent of another window */
        }
        parent_id = pwid->id;
    } else {
        mp_raise_TypeError(MP_ERROR_TEXT("parent must be a Widget or None"));
    }
    int32_t page = (int32_t)args[ARG_page].u_int;
    check_rc(ttui_set_parent(win, w->id, parent_id, page));
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_KW(widget_set_parent_obj, 2, widget_set_parent);

/* get_selection() -> (start, end) in code points (input, textbox, editor). */
static mp_obj_t widget_get_selection(mp_obj_t self_in) {
    ttui_py_widget_t *w = MP_OBJ_TO_PTR(self_in);
    ttui_window_t *win = widget_win(w);
    size_t bs = 0;
    size_t be = 0;
    check_rc(ttui_get_selection(win, w->id, &bs, &be));
    size_t len = 0;
    size_t cap = 0;
    char *buf = fetch_text(win, w, &len, &cap);
    mp_int_t cs = utf8_byte_to_cp(buf, len, bs);
    mp_int_t ce = utf8_byte_to_cp(buf, len, be);
    m_del(char, buf, cap);
    mp_obj_t items[2] = { mp_obj_new_int(cs), mp_obj_new_int(ce) };
    return mp_obj_new_tuple(2, items);
}
static MP_DEFINE_CONST_FUN_OBJ_1(widget_get_selection_obj, widget_get_selection);

/* set_selection(start, end) in code points (clamped to the text). */
static mp_obj_t widget_set_selection(mp_obj_t self_in, mp_obj_t start_obj, mp_obj_t end_obj) {
    ttui_py_widget_t *w = MP_OBJ_TO_PTR(self_in);
    ttui_window_t *win = widget_win(w);
    mp_int_t cs = mp_obj_get_int(start_obj);
    mp_int_t ce = mp_obj_get_int(end_obj);
    if (cs < 0 || ce < 0) {
        mp_ttos_raise_oserror(TTOS_ERR_INVAL);
    }
    size_t len = 0;
    size_t cap = 0;
    char *buf = fetch_text(win, w, &len, &cap);
    size_t bs = utf8_cp_to_byte(buf, len, cs);
    size_t be = utf8_cp_to_byte(buf, len, ce);
    m_del(char, buf, cap);
    check_rc(ttui_set_selection(win, w->id, bs, be));
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_3(widget_set_selection_obj, widget_set_selection);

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
    { MP_ROM_QSTR(MP_QSTR_copy),      MP_ROM_PTR(&widget_copy_obj) },
    { MP_ROM_QSTR(MP_QSTR_cut),       MP_ROM_PTR(&widget_cut_obj) },
    { MP_ROM_QSTR(MP_QSTR_paste),     MP_ROM_PTR(&widget_paste_obj) },
    { MP_ROM_QSTR(MP_QSTR_set_rect),      MP_ROM_PTR(&widget_set_rect_obj) },
    { MP_ROM_QSTR(MP_QSTR_set_anchor),    MP_ROM_PTR(&widget_set_anchor_obj) },
    { MP_ROM_QSTR(MP_QSTR_set_parent),    MP_ROM_PTR(&widget_set_parent_obj) },
    { MP_ROM_QSTR(MP_QSTR_get_selection), MP_ROM_PTR(&widget_get_selection_obj) },
    { MP_ROM_QSTR(MP_QSTR_set_selection), MP_ROM_PTR(&widget_set_selection_obj) },
};
static MP_DEFINE_CONST_DICT(ttui_py_widget_locals_dict, ttui_py_widget_locals_table);

static MP_DEFINE_CONST_OBJ_TYPE(
    ttui_py_widget_type,
    MP_QSTR_Widget,
    MP_TYPE_FLAG_NONE,
    locals_dict, &ttui_py_widget_locals_dict
);

/* Attribute lookup for the Widget subtypes (Canvas, List, Scroll, Editor).
 * MicroPython searches methods of native types only in the type's own locals_dict
 * (py/runtime.c mp_load_method_maybe walks no parents), so the subtypes would not see
 * get_value/set_text/... of Widget. Own methods first, then the Widget table. */
static void widget_sub_attr(mp_obj_t self_in, qstr attr, mp_obj_t *dest) {
    if (dest[0] != MP_OBJ_NULL) {
        return;   /* store/delete: not supported on widgets (AttributeError) */
    }
    const mp_obj_type_t *type = mp_obj_get_type(self_in);
    mp_map_elem_t *elem = NULL;
    if (MP_OBJ_TYPE_HAS_SLOT(type, locals_dict)) {
        elem = mp_map_lookup(&MP_OBJ_TYPE_GET_SLOT(type, locals_dict)->map,
                             MP_OBJ_NEW_QSTR(attr), MP_MAP_LOOKUP);
    }
    if (elem == NULL) {
        elem = mp_map_lookup((mp_map_t *)&ttui_py_widget_locals_dict.map,
                             MP_OBJ_NEW_QSTR(attr), MP_MAP_LOOKUP);
    }
    if (elem != NULL) {
        mp_convert_member_lookup(self_in, type, elem->value, dest);
    }
}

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
    attr, widget_sub_attr,
    locals_dict, &ttui_py_canvas_locals_dict
);

/* ---- List type (inherits Widget methods, spec rev 10 §7.31) ------------------------- */

/* add_row(cells, data=0) -> row index. Missing cells are empty. */
static mp_obj_t list_add_row(size_t n_args, const mp_obj_t *pos_args, mp_map_t *kw_args) {
    enum { ARG_self, ARG_cells, ARG_data };
    static const mp_arg_t allowed_args[] = {
        { MP_QSTR_self,  MP_ARG_REQUIRED | MP_ARG_OBJ, { .u_rom_obj = MP_ROM_NONE } },
        { MP_QSTR_cells, MP_ARG_REQUIRED | MP_ARG_OBJ, { .u_rom_obj = MP_ROM_NONE } },
        { MP_QSTR_data,  MP_ARG_OBJ,                   { .u_rom_obj = MP_ROM_NONE } },
    };
    mp_arg_val_t args[MP_ARRAY_SIZE(allowed_args)];
    mp_arg_parse_all(n_args, pos_args, kw_args, MP_ARRAY_SIZE(allowed_args), allowed_args, args);
    ttui_py_widget_t *w = MP_OBJ_TO_PTR(args[ARG_self].u_obj);
    ttui_window_t *win = widget_win(w);
    const char *cells[TTUI_LIST_MAX_COLS];
    for (size_t i = 0; i < TTUI_LIST_MAX_COLS; ++i) {
        cells[i] = NULL;
    }
    (void)str_items(args[ARG_cells].u_obj, cells, TTUI_LIST_MAX_COLS);
    int64_t data = (args[ARG_data].u_obj == mp_const_none) ? 0 : (int64_t)mp_obj_get_int(args[ARG_data].u_obj);
    int64_t row = ttui_list_add_row(win, w->id, cells, data);
    check_rc(row);
    return mp_obj_new_int_from_ll(row);
}
static MP_DEFINE_CONST_FUN_OBJ_KW(list_add_row_obj, 2, list_add_row);

static mp_obj_t list_set_cell(size_t n_args, const mp_obj_t *args) {
    (void)n_args;
    ttui_py_widget_t *w = MP_OBJ_TO_PTR(args[0]);
    check_rc(ttui_list_set_cell(widget_win(w), w->id, (int32_t)mp_obj_get_int(args[1]),
                                (int32_t)mp_obj_get_int(args[2]), mp_obj_str_get_str(args[3])));
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(list_set_cell_obj, 4, 4, list_set_cell);

static mp_obj_t list_get_cell(mp_obj_t self_in, mp_obj_t row_obj, mp_obj_t col_obj) {
    ttui_py_widget_t *w = MP_OBJ_TO_PTR(self_in);
    char buf[TTUI_CELL_MAX + 1];
    int64_t len = ttui_list_get_cell(widget_win(w), w->id, (int32_t)mp_obj_get_int(row_obj),
                                     (int32_t)mp_obj_get_int(col_obj), buf, sizeof(buf));
    check_rc(len);
    size_t n = ((size_t)len >= sizeof(buf)) ? sizeof(buf) - 1u : (size_t)len;
    return mp_ttos_new_str_lossy((const uint8_t *)buf, n);
}
static MP_DEFINE_CONST_FUN_OBJ_3(list_get_cell_obj, list_get_cell);

static mp_obj_t list_get_data(mp_obj_t self_in, mp_obj_t row_obj) {
    ttui_py_widget_t *w = MP_OBJ_TO_PTR(self_in);
    int64_t data = 0;
    check_rc(ttui_list_get_data(widget_win(w), w->id, (int32_t)mp_obj_get_int(row_obj), &data));
    return mp_obj_new_int_from_ll(data);
}
static MP_DEFINE_CONST_FUN_OBJ_2(list_get_data_obj, list_get_data);

static mp_obj_t list_remove_row(mp_obj_t self_in, mp_obj_t row_obj) {
    ttui_py_widget_t *w = MP_OBJ_TO_PTR(self_in);
    check_rc(ttui_list_remove_row(widget_win(w), w->id, (int32_t)mp_obj_get_int(row_obj)));
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_2(list_remove_row_obj, list_remove_row);

static mp_obj_t list_clear(mp_obj_t self_in) {
    ttui_py_widget_t *w = MP_OBJ_TO_PTR(self_in);
    check_rc(ttui_list_clear(widget_win(w), w->id));
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_1(list_clear_obj, list_clear);

static mp_obj_t list_count(mp_obj_t self_in) {
    ttui_py_widget_t *w = MP_OBJ_TO_PTR(self_in);
    int64_t n = ttui_list_count(widget_win(w), w->id);
    check_rc(n);
    return mp_obj_new_int_from_ll(n);
}
static MP_DEFINE_CONST_FUN_OBJ_1(list_count_obj, list_count);

/* selected() -> row, -1 = none. */
static mp_obj_t list_selected(mp_obj_t self_in) {
    ttui_py_widget_t *w = MP_OBJ_TO_PTR(self_in);
    int64_t row = ttui_list_selected(widget_win(w), w->id);
    if (row == TTOS_ERR_NOENT) {
        return mp_obj_new_int(-1);
    }
    check_rc(row);
    return mp_obj_new_int_from_ll(row);
}
static MP_DEFINE_CONST_FUN_OBJ_1(list_selected_obj, list_selected);

/* select(row), -1 clears the selection. */
static mp_obj_t list_select(mp_obj_t self_in, mp_obj_t row_obj) {
    ttui_py_widget_t *w = MP_OBJ_TO_PTR(self_in);
    check_rc(ttui_list_select(widget_win(w), w->id, (int32_t)mp_obj_get_int(row_obj)));
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_2(list_select_obj, list_select);

/* sort(col, ascending=True) */
static mp_obj_t list_sort(size_t n_args, const mp_obj_t *pos_args, mp_map_t *kw_args) {
    enum { ARG_self, ARG_col, ARG_ascending };
    static const mp_arg_t allowed_args[] = {
        { MP_QSTR_self,      MP_ARG_REQUIRED | MP_ARG_OBJ, { .u_rom_obj = MP_ROM_NONE } },
        { MP_QSTR_col,       MP_ARG_REQUIRED | MP_ARG_INT, { .u_int = 0 } },
        { MP_QSTR_ascending, MP_ARG_BOOL,                  { .u_bool = true } },
    };
    mp_arg_val_t args[MP_ARRAY_SIZE(allowed_args)];
    mp_arg_parse_all(n_args, pos_args, kw_args, MP_ARRAY_SIZE(allowed_args), allowed_args, args);
    ttui_py_widget_t *w = MP_OBJ_TO_PTR(args[ARG_self].u_obj);
    check_rc(ttui_list_sort(widget_win(w), w->id, (int32_t)args[ARG_col].u_int, args[ARG_ascending].u_bool));
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_KW(list_sort_obj, 2, list_sort);

/* on_select(fn(row)) / on_activate(fn(row)): the C callbacks are registered by
 * add_list, the Python callables only change here. */
static mp_obj_t list_on_select(mp_obj_t self_in, mp_obj_t cb) {
    ttui_py_widget_t *w = MP_OBJ_TO_PTR(self_in);
    (void)widget_win(w);
    w->callback = cb;
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_2(list_on_select_obj, list_on_select);

static mp_obj_t list_on_activate(mp_obj_t self_in, mp_obj_t cb) {
    ttui_py_widget_t *w = MP_OBJ_TO_PTR(self_in);
    (void)widget_win(w);
    w->callback2 = cb;
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_2(list_on_activate_obj, list_on_activate);

/* on_context(fn(row)): right click / context key, None removes it. */
static mp_obj_t list_on_context(mp_obj_t self_in, mp_obj_t cb) {
    ttui_py_widget_t *w = MP_OBJ_TO_PTR(self_in);
    ttui_window_t *win = widget_win(w);
    check_rc(ttui_list_on_context(win, w->id, (cb != mp_const_none) ? cb_list_context : NULL, w));
    w->callback3 = cb;
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_2(list_on_context_obj, list_on_context);

static const mp_rom_map_elem_t ttui_py_list_locals_table[] = {
    { MP_ROM_QSTR(MP_QSTR_add_row),     MP_ROM_PTR(&list_add_row_obj) },
    { MP_ROM_QSTR(MP_QSTR_set_cell),    MP_ROM_PTR(&list_set_cell_obj) },
    { MP_ROM_QSTR(MP_QSTR_get_cell),    MP_ROM_PTR(&list_get_cell_obj) },
    { MP_ROM_QSTR(MP_QSTR_get_data),    MP_ROM_PTR(&list_get_data_obj) },
    { MP_ROM_QSTR(MP_QSTR_remove_row),  MP_ROM_PTR(&list_remove_row_obj) },
    { MP_ROM_QSTR(MP_QSTR_clear),       MP_ROM_PTR(&list_clear_obj) },
    { MP_ROM_QSTR(MP_QSTR_count),       MP_ROM_PTR(&list_count_obj) },
    { MP_ROM_QSTR(MP_QSTR_selected),    MP_ROM_PTR(&list_selected_obj) },
    { MP_ROM_QSTR(MP_QSTR_select),      MP_ROM_PTR(&list_select_obj) },
    { MP_ROM_QSTR(MP_QSTR_sort),        MP_ROM_PTR(&list_sort_obj) },
    { MP_ROM_QSTR(MP_QSTR_on_select),   MP_ROM_PTR(&list_on_select_obj) },
    { MP_ROM_QSTR(MP_QSTR_on_activate), MP_ROM_PTR(&list_on_activate_obj) },
    { MP_ROM_QSTR(MP_QSTR_on_context),  MP_ROM_PTR(&list_on_context_obj) },
};
static MP_DEFINE_CONST_DICT(ttui_py_list_locals_dict, ttui_py_list_locals_table);

static MP_DEFINE_CONST_OBJ_TYPE(
    ttui_py_list_type,
    MP_QSTR_List,
    MP_TYPE_FLAG_NONE,
    parent, &ttui_py_widget_type,
    attr, widget_sub_attr,
    locals_dict, &ttui_py_list_locals_dict
);

/* ---- Scroll type: set_content, scroll_to (+ Widget.get_value) ---------------------- */

static mp_obj_t scroll_set_content(mp_obj_t self_in, mp_obj_t h_obj) {
    ttui_py_widget_t *w = MP_OBJ_TO_PTR(self_in);
    check_rc(ttui_scroll_set_content(widget_win(w), w->id, (int32_t)mp_obj_get_int(h_obj)));
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_2(scroll_set_content_obj, scroll_set_content);

static mp_obj_t scroll_scroll_to(mp_obj_t self_in, mp_obj_t off_obj) {
    ttui_py_widget_t *w = MP_OBJ_TO_PTR(self_in);
    check_rc(ttui_scroll_to(widget_win(w), w->id, (int32_t)mp_obj_get_int(off_obj)));
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_2(scroll_scroll_to_obj, scroll_scroll_to);

static const mp_rom_map_elem_t ttui_py_scroll_locals_table[] = {
    { MP_ROM_QSTR(MP_QSTR_set_content), MP_ROM_PTR(&scroll_set_content_obj) },
    { MP_ROM_QSTR(MP_QSTR_scroll_to),   MP_ROM_PTR(&scroll_scroll_to_obj) },
};
static MP_DEFINE_CONST_DICT(ttui_py_scroll_locals_dict, ttui_py_scroll_locals_table);

static MP_DEFINE_CONST_OBJ_TYPE(
    ttui_py_scroll_type,
    MP_QSTR_Scroll,
    MP_TYPE_FLAG_NONE,
    parent, &ttui_py_widget_type,
    attr, widget_sub_attr,
    locals_dict, &ttui_py_scroll_locals_dict
);

/* ---- Editor type (inherits set_text/get_text/append/selection, spec rev 10 §7.31) -- */

static mp_obj_t editor_insert(mp_obj_t self_in, mp_obj_t text_obj) {
    ttui_py_widget_t *w = MP_OBJ_TO_PTR(self_in);
    size_t len = 0;
    const char *data = mp_obj_str_get_data(text_obj, &len);
    check_rc(ttui_editor_insert(widget_win(w), w->id, data, len));
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_2(editor_insert_obj, editor_insert);

/* cursor() -> (line, column), both from 0, column in code points. */
static mp_obj_t editor_cursor(mp_obj_t self_in) {
    ttui_py_widget_t *w = MP_OBJ_TO_PTR(self_in);
    int32_t line = 0;
    int32_t col = 0;
    check_rc(ttui_editor_get_cursor(widget_win(w), w->id, &line, &col));
    mp_obj_t items[2] = { mp_obj_new_int(line), mp_obj_new_int(col) };
    return mp_obj_new_tuple(2, items);
}
static MP_DEFINE_CONST_FUN_OBJ_1(editor_cursor_obj, editor_cursor);

static mp_obj_t editor_set_cursor(mp_obj_t self_in, mp_obj_t line_obj, mp_obj_t col_obj) {
    ttui_py_widget_t *w = MP_OBJ_TO_PTR(self_in);
    check_rc(ttui_editor_set_cursor(widget_win(w), w->id, (int32_t)mp_obj_get_int(line_obj),
                                    (int32_t)mp_obj_get_int(col_obj)));
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_3(editor_set_cursor_obj, editor_set_cursor);

static mp_obj_t editor_line_count(mp_obj_t self_in) {
    ttui_py_widget_t *w = MP_OBJ_TO_PTR(self_in);
    int64_t n = ttui_editor_line_count(widget_win(w), w->id);
    check_rc(n);
    return mp_obj_new_int_from_ll(n);
}
static MP_DEFINE_CONST_FUN_OBJ_1(editor_line_count_obj, editor_line_count);

static mp_obj_t editor_set_language(mp_obj_t self_in, mp_obj_t lang_obj) {
    ttui_py_widget_t *w = MP_OBJ_TO_PTR(self_in);
    check_rc(ttui_editor_set_language(widget_win(w), w->id, (uint32_t)mp_obj_get_int(lang_obj)));
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_2(editor_set_language_obj, editor_set_language);

static mp_obj_t editor_set_flags(mp_obj_t self_in, mp_obj_t flags_obj) {
    ttui_py_widget_t *w = MP_OBJ_TO_PTR(self_in);
    check_rc(ttui_editor_set_flags(widget_win(w), w->id, (uint32_t)mp_obj_get_int(flags_obj)));
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_2(editor_set_flags_obj, editor_set_flags);

static mp_obj_t editor_modified(mp_obj_t self_in) {
    ttui_py_widget_t *w = MP_OBJ_TO_PTR(self_in);
    int64_t m = ttui_editor_modified(widget_win(w), w->id);
    check_rc(m);
    return mp_obj_new_bool(m != 0);
}
static MP_DEFINE_CONST_FUN_OBJ_1(editor_modified_obj, editor_modified);

static mp_obj_t editor_set_modified(mp_obj_t self_in, mp_obj_t b_obj) {
    ttui_py_widget_t *w = MP_OBJ_TO_PTR(self_in);
    check_rc(ttui_editor_set_modified(widget_win(w), w->id, mp_obj_is_true(b_obj)));
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_2(editor_set_modified_obj, editor_set_modified);

static mp_obj_t editor_scroll_to_end(mp_obj_t self_in) {
    ttui_py_widget_t *w = MP_OBJ_TO_PTR(self_in);
    check_rc(ttui_editor_scroll_to_end(widget_win(w), w->id));
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_1(editor_scroll_to_end_obj, editor_scroll_to_end);

static const mp_rom_map_elem_t ttui_py_editor_locals_table[] = {
    { MP_ROM_QSTR(MP_QSTR_insert),        MP_ROM_PTR(&editor_insert_obj) },
    { MP_ROM_QSTR(MP_QSTR_cursor),        MP_ROM_PTR(&editor_cursor_obj) },
    { MP_ROM_QSTR(MP_QSTR_set_cursor),    MP_ROM_PTR(&editor_set_cursor_obj) },
    { MP_ROM_QSTR(MP_QSTR_line_count),    MP_ROM_PTR(&editor_line_count_obj) },
    { MP_ROM_QSTR(MP_QSTR_set_language),  MP_ROM_PTR(&editor_set_language_obj) },
    { MP_ROM_QSTR(MP_QSTR_set_flags),     MP_ROM_PTR(&editor_set_flags_obj) },
    { MP_ROM_QSTR(MP_QSTR_modified),      MP_ROM_PTR(&editor_modified_obj) },
    { MP_ROM_QSTR(MP_QSTR_set_modified),  MP_ROM_PTR(&editor_set_modified_obj) },
    { MP_ROM_QSTR(MP_QSTR_scroll_to_end), MP_ROM_PTR(&editor_scroll_to_end_obj) },
};
static MP_DEFINE_CONST_DICT(ttui_py_editor_locals_dict, ttui_py_editor_locals_table);

static MP_DEFINE_CONST_OBJ_TYPE(
    ttui_py_editor_type,
    MP_QSTR_Editor,
    MP_TYPE_FLAG_NONE,
    parent, &ttui_py_widget_type,
    attr, widget_sub_attr,
    locals_dict, &ttui_py_editor_locals_dict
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
        ttui_close(pw->win);   /* an open dialog gets None / -1 (rev 10 §7.26 no. 13) */
    }
    win_list_remove(pw);
    check_pending_sysexit();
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
        /* Runs inside the GC sweep: no Python callback (open dialogs). */
        ++g_cb_suppress;
        ttui_window_destroy(pw->win);
        --g_cb_suppress;
        pw->win = NULL;
    }
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_1(win_del_obj, win_del);

/* ---- rev 10 Window methods (spec rev 10 §7.31) ------------------------------------- */

/* Holder of a one-shot callback, kept alive in pw->extras until it ran. */
static ttui_py_cb_t *new_cb_holder(ttui_py_window_t *pw, mp_obj_t cb) {
    ttui_py_cb_t *h = mp_obj_malloc(ttui_py_cb_t, &ttui_py_cb_type);
    h->parent = pw;
    h->callback = cb;
    mp_obj_list_append(pw->extras, MP_OBJ_FROM_PTR(h));
    return h;
}

/* Raises on rc < 0 after dropping the holder (no callback will come). */
static void check_rc_holder(int64_t rc, ttui_py_window_t *pw, ttui_py_cb_t *h) {
    if (rc < 0) {
        extras_remove(pw, MP_OBJ_FROM_PTR(h));
        mp_ttos_raise_oserror(rc);
    }
}

/* add_list(x, y, w, h, columns=None), columns = [(title, width), ...] */
static mp_obj_t win_add_list(size_t n_args, const mp_obj_t *pos_args, mp_map_t *kw_args) {
    enum { ARG_self, ARG_x, ARG_y, ARG_width, ARG_height, ARG_columns };
    static const mp_arg_t allowed_args[] = {
        { MP_QSTR_self,    MP_ARG_REQUIRED | MP_ARG_OBJ, { .u_rom_obj = MP_ROM_NONE } },
        { MP_QSTR_x,       MP_ARG_INT,                   { .u_int = 0 } },
        { MP_QSTR_y,       MP_ARG_INT,                   { .u_int = 0 } },
        { MP_QSTR_width,   MP_ARG_INT,                   { .u_int = 200 } },
        { MP_QSTR_height,  MP_ARG_INT,                   { .u_int = 120 } },
        { MP_QSTR_columns, MP_ARG_OBJ,                   { .u_rom_obj = MP_ROM_NONE } },
    };
    mp_arg_val_t args[MP_ARRAY_SIZE(allowed_args)];
    mp_arg_parse_all(n_args, pos_args, kw_args, MP_ARRAY_SIZE(allowed_args), allowed_args, args);

    ttui_py_window_t *pw = MP_OBJ_TO_PTR(args[ARG_self].u_obj);
    ttui_window_t *win = require_win(pw);

    /* Validate the columns before the widget exists (no half-built list). */
    const char *titles[TTUI_LIST_MAX_COLS];
    int32_t widths[TTUI_LIST_MAX_COLS];
    size_t ncols = 0;
    mp_obj_t cols = args[ARG_columns].u_obj;
    if (cols != mp_const_none) {
        mp_obj_t *items = NULL;
        mp_obj_get_array(cols, &ncols, &items);
        if (ncols < 1 || ncols > TTUI_LIST_MAX_COLS) {
            mp_ttos_raise_oserror(TTOS_ERR_INVAL);
        }
        for (size_t i = 0; i < ncols; ++i) {
            mp_obj_t *pair = NULL;
            mp_obj_get_array_fixed_n(items[i], 2, &pair);
            titles[i] = mp_obj_str_get_str(pair[0]);
            widths[i] = (int32_t)mp_obj_get_int(pair[1]);
        }
    }

    ttui_py_widget_t *w = alloc_widget(pw, &ttui_py_list_type, TTUI_LIST, mp_const_none);
    ttui_id_t id = ttui_add_list(win, (int32_t)args[ARG_x].u_int, (int32_t)args[ARG_y].u_int,
                                 (int32_t)args[ARG_width].u_int, (int32_t)args[ARG_height].u_int,
                                 cb_list_select, cb_list_activate, w);
    check_rc(id);
    w->id = id;
    mp_obj_list_append(pw->widgets, MP_OBJ_FROM_PTR(w));
    if (ncols > 0) {
        check_rc(ttui_list_set_columns(win, id, titles, widths, (int32_t)ncols));
    }
    return MP_OBJ_FROM_PTR(w);
}
static MP_DEFINE_CONST_FUN_OBJ_KW(win_add_list_obj, 1, win_add_list);

/* add_tabs(x, y, w, h, labels, on_change=None) -> Widget (value = active tab);
 * on_change(index). */
static mp_obj_t win_add_tabs(size_t n_args, const mp_obj_t *pos_args, mp_map_t *kw_args) {
    enum { ARG_self, ARG_x, ARG_y, ARG_width, ARG_height, ARG_labels, ARG_on_change };
    static const mp_arg_t allowed_args[] = {
        { MP_QSTR_self,      MP_ARG_REQUIRED | MP_ARG_OBJ, { .u_rom_obj = MP_ROM_NONE } },
        { MP_QSTR_x,         MP_ARG_REQUIRED | MP_ARG_INT, { .u_int = 0 } },
        { MP_QSTR_y,         MP_ARG_REQUIRED | MP_ARG_INT, { .u_int = 0 } },
        { MP_QSTR_width,     MP_ARG_REQUIRED | MP_ARG_INT, { .u_int = 0 } },
        { MP_QSTR_height,    MP_ARG_REQUIRED | MP_ARG_INT, { .u_int = 0 } },
        { MP_QSTR_labels,    MP_ARG_REQUIRED | MP_ARG_OBJ, { .u_rom_obj = MP_ROM_NONE } },
        { MP_QSTR_on_change, MP_ARG_OBJ,                   { .u_rom_obj = MP_ROM_NONE } },
    };
    mp_arg_val_t args[MP_ARRAY_SIZE(allowed_args)];
    mp_arg_parse_all(n_args, pos_args, kw_args, MP_ARRAY_SIZE(allowed_args), allowed_args, args);

    ttui_py_window_t *pw = MP_OBJ_TO_PTR(args[ARG_self].u_obj);
    ttui_window_t *win = require_win(pw);
    const char *labels[TTUI_TABS_MAX];
    size_t n = str_items(args[ARG_labels].u_obj, labels, TTUI_TABS_MAX);
    mp_obj_t cb = args[ARG_on_change].u_obj;
    ttui_py_widget_t *w = alloc_widget(pw, &ttui_py_widget_type, TTUI_TABS, cb);
    ttui_id_t id = ttui_add_tabs(win, (int32_t)args[ARG_x].u_int, (int32_t)args[ARG_y].u_int,
                                 (int32_t)args[ARG_width].u_int, (int32_t)args[ARG_height].u_int,
                                 labels, (int32_t)n, cb_tabs_change, w);
    check_rc(id);
    w->id = id;
    mp_obj_list_append(pw->widgets, MP_OBJ_FROM_PTR(w));
    return MP_OBJ_FROM_PTR(w);
}
static MP_DEFINE_CONST_FUN_OBJ_KW(win_add_tabs_obj, 6, win_add_tabs);

/* add_scroll(x, y, w, h) -> Scroll */
static mp_obj_t win_add_scroll(size_t n_args, const mp_obj_t *args) {
    (void)n_args;
    ttui_py_window_t *pw = MP_OBJ_TO_PTR(args[0]);
    ttui_window_t *win = require_win(pw);
    ttui_id_t id = ttui_add_scroll(win, (int32_t)mp_obj_get_int(args[1]), (int32_t)mp_obj_get_int(args[2]),
                                   (int32_t)mp_obj_get_int(args[3]), (int32_t)mp_obj_get_int(args[4]));
    check_rc(id);
    ttui_py_widget_t *w = alloc_widget(pw, &ttui_py_scroll_type, TTUI_SCROLL, mp_const_none);
    w->id = id;
    mp_obj_list_append(pw->widgets, MP_OBJ_FROM_PTR(w));
    return MP_OBJ_FROM_PTR(w);
}
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(win_add_scroll_obj, 5, 5, win_add_scroll);

/* add_menu_button(text, x, y, w, items, on_pick) -> Widget; on_pick(index), -1 = cancelled */
static mp_obj_t win_add_menu_button(size_t n_args, const mp_obj_t *pos_args, mp_map_t *kw_args) {
    enum { ARG_self, ARG_text, ARG_x, ARG_y, ARG_width, ARG_items, ARG_on_pick };
    static const mp_arg_t allowed_args[] = {
        { MP_QSTR_self,    MP_ARG_REQUIRED | MP_ARG_OBJ, { .u_rom_obj = MP_ROM_NONE } },
        { MP_QSTR_text,    MP_ARG_REQUIRED | MP_ARG_OBJ, { .u_rom_obj = MP_ROM_NONE } },
        { MP_QSTR_x,       MP_ARG_REQUIRED | MP_ARG_INT, { .u_int = 0 } },
        { MP_QSTR_y,       MP_ARG_REQUIRED | MP_ARG_INT, { .u_int = 0 } },
        { MP_QSTR_width,   MP_ARG_REQUIRED | MP_ARG_INT, { .u_int = 0 } },
        { MP_QSTR_items,   MP_ARG_REQUIRED | MP_ARG_OBJ, { .u_rom_obj = MP_ROM_NONE } },
        { MP_QSTR_on_pick, MP_ARG_OBJ,                   { .u_rom_obj = MP_ROM_NONE } },
    };
    mp_arg_val_t args[MP_ARRAY_SIZE(allowed_args)];
    mp_arg_parse_all(n_args, pos_args, kw_args, MP_ARRAY_SIZE(allowed_args), allowed_args, args);

    ttui_py_window_t *pw = MP_OBJ_TO_PTR(args[ARG_self].u_obj);
    ttui_window_t *win = require_win(pw);
    const char *items[TTUI_MENU_MAX_ITEMS];
    size_t n = str_items(args[ARG_items].u_obj, items, TTUI_MENU_MAX_ITEMS);
    mp_obj_t cb = args[ARG_on_pick].u_obj;
    ttui_py_widget_t *w = alloc_widget(pw, &ttui_py_widget_type, TTUI_MENU_BUTTON, cb);
    ttui_id_t id = ttui_add_menu_button(win, mp_obj_str_get_str(args[ARG_text].u_obj),
                                        (int32_t)args[ARG_x].u_int, (int32_t)args[ARG_y].u_int,
                                        (int32_t)args[ARG_width].u_int, items, (int32_t)n,
                                        cb_menu_button_pick, w);
    check_rc(id);
    w->id = id;
    mp_obj_list_append(pw->widgets, MP_OBJ_FROM_PTR(w));
    return MP_OBJ_FROM_PTR(w);
}
static MP_DEFINE_CONST_FUN_OBJ_KW(win_add_menu_button_obj, 6, win_add_menu_button);

/* add_editor(x, y, w, h, flags=0, on_change=None) -> Editor; on_change() */
static mp_obj_t win_add_editor(size_t n_args, const mp_obj_t *pos_args, mp_map_t *kw_args) {
    enum { ARG_self, ARG_x, ARG_y, ARG_width, ARG_height, ARG_flags, ARG_on_change };
    static const mp_arg_t allowed_args[] = {
        { MP_QSTR_self,      MP_ARG_REQUIRED | MP_ARG_OBJ, { .u_rom_obj = MP_ROM_NONE } },
        { MP_QSTR_x,         MP_ARG_REQUIRED | MP_ARG_INT, { .u_int = 0 } },
        { MP_QSTR_y,         MP_ARG_REQUIRED | MP_ARG_INT, { .u_int = 0 } },
        { MP_QSTR_width,     MP_ARG_REQUIRED | MP_ARG_INT, { .u_int = 0 } },
        { MP_QSTR_height,    MP_ARG_REQUIRED | MP_ARG_INT, { .u_int = 0 } },
        { MP_QSTR_flags,     MP_ARG_INT,                   { .u_int = 0 } },
        { MP_QSTR_on_change, MP_ARG_OBJ,                   { .u_rom_obj = MP_ROM_NONE } },
    };
    mp_arg_val_t args[MP_ARRAY_SIZE(allowed_args)];
    mp_arg_parse_all(n_args, pos_args, kw_args, MP_ARRAY_SIZE(allowed_args), allowed_args, args);

    ttui_py_window_t *pw = MP_OBJ_TO_PTR(args[ARG_self].u_obj);
    ttui_window_t *win = require_win(pw);
    mp_obj_t cb = args[ARG_on_change].u_obj;
    ttui_py_widget_t *w = alloc_widget(pw, &ttui_py_editor_type, TTUI_EDITOR, cb);
    ttui_id_t id = ttui_add_editor(win, (int32_t)args[ARG_x].u_int, (int32_t)args[ARG_y].u_int,
                                   (int32_t)args[ARG_width].u_int, (int32_t)args[ARG_height].u_int,
                                   (uint32_t)args[ARG_flags].u_int,
                                   (cb != mp_const_none) ? cb_editor_change : NULL, w);
    check_rc(id);
    w->id = id;
    mp_obj_list_append(pw->widgets, MP_OBJ_FROM_PTR(w));
    return MP_OBJ_FROM_PTR(w);
}
static MP_DEFINE_CONST_FUN_OBJ_KW(win_add_editor_obj, 5, win_add_editor);

/* popup_menu(x, y, items, on_pick): on_pick(index), -1 = cancelled. */
static mp_obj_t win_popup_menu(size_t n_args, const mp_obj_t *args) {
    (void)n_args;
    ttui_py_window_t *pw = MP_OBJ_TO_PTR(args[0]);
    ttui_window_t *win = require_win(pw);
    const char *items[TTUI_MENU_MAX_ITEMS];
    size_t n = str_items(args[3], items, TTUI_MENU_MAX_ITEMS);
    ttui_py_cb_t *h = new_cb_holder(pw, args[4]);
    int64_t rc = ttui_popup_menu(win, (int32_t)mp_obj_get_int(args[1]), (int32_t)mp_obj_get_int(args[2]),
                                 items, (int32_t)n, cb_popup_pick, h);
    check_rc_holder(rc, pw, h);
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(win_popup_menu_obj, 5, 5, win_popup_menu);

/* file_dialog(mode, title, start_dir, extensions, on_done): on_done(path or None).
 * extensions: "py js" or None. */
static mp_obj_t win_file_dialog(size_t n_args, const mp_obj_t *args) {
    (void)n_args;
    ttui_py_window_t *pw = MP_OBJ_TO_PTR(args[0]);
    ttui_window_t *win = require_win(pw);
    int mode = (int)mp_obj_get_int(args[1]);
    const char *title = (args[2] == mp_const_none) ? NULL : mp_obj_str_get_str(args[2]);
    const char *start = (args[3] == mp_const_none) ? NULL : mp_obj_str_get_str(args[3]);
    const char *exts = (args[4] == mp_const_none) ? NULL : mp_obj_str_get_str(args[4]);
    ttui_py_cb_t *h = new_cb_holder(pw, args[5]);
    int64_t rc = ttui_file_dialog(win, mode, title, start, exts, cb_text_done, h);
    check_rc_holder(rc, pw, h);
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(win_file_dialog_obj, 6, 6, win_file_dialog);

/* confirm(title, text, buttons, on_done): on_done(index), -1 = Esc / closed. */
static mp_obj_t win_confirm(size_t n_args, const mp_obj_t *args) {
    (void)n_args;
    ttui_py_window_t *pw = MP_OBJ_TO_PTR(args[0]);
    ttui_window_t *win = require_win(pw);
    const char *buttons[TTUI_MENU_MAX_ITEMS];
    size_t n = str_items(args[3], buttons, TTUI_MENU_MAX_ITEMS);
    ttui_py_cb_t *h = new_cb_holder(pw, args[4]);
    int64_t rc = ttui_confirm(win, mp_obj_str_get_str(args[1]), mp_obj_str_get_str(args[2]),
                              buttons, (int32_t)n, cb_choice_done, h);
    check_rc_holder(rc, pw, h);
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(win_confirm_obj, 5, 5, win_confirm);

/* input_dialog(title, label, initial, on_done): on_done(text or None). */
static mp_obj_t win_input_dialog(size_t n_args, const mp_obj_t *args) {
    (void)n_args;
    ttui_py_window_t *pw = MP_OBJ_TO_PTR(args[0]);
    ttui_window_t *win = require_win(pw);
    const char *initial = (args[3] == mp_const_none) ? "" : mp_obj_str_get_str(args[3]);
    ttui_py_cb_t *h = new_cb_holder(pw, args[4]);
    int64_t rc = ttui_input_dialog(win, mp_obj_str_get_str(args[1]), mp_obj_str_get_str(args[2]),
                                   initial, cb_text_done, h);
    check_rc_holder(rc, pw, h);
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(win_input_dialog_obj, 5, 5, win_input_dialog);

/* on_resize(fn(width, height)), None removes it. */
static mp_obj_t win_on_resize(mp_obj_t self_in, mp_obj_t cb) {
    ttui_py_window_t *pw = MP_OBJ_TO_PTR(self_in);
    ttui_window_t *win = require_win(pw);
    pw->on_resize_cb = cb;
    check_rc(ttui_on_resize(win, (cb != mp_const_none) ? cb_window_resize : NULL, pw));
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_2(win_on_resize_obj, win_on_resize);

static mp_obj_t win_make_new(const mp_obj_type_t *type, size_t n_args, size_t n_kw, const mp_obj_t *all_args) {
    enum { ARG_title, ARG_width, ARG_height, ARG_resizable };
    static const mp_arg_t allowed_args[] = {
        { MP_QSTR_title,     MP_ARG_OBJ,  { .u_rom_obj = MP_ROM_NONE } },
        { MP_QSTR_width,     MP_ARG_INT,  { .u_int = 360 } },
        { MP_QSTR_height,    MP_ARG_INT,  { .u_int = 220 } },
        { MP_QSTR_resizable, MP_ARG_BOOL, { .u_bool = false } },
    };
    mp_arg_val_t args[MP_ARRAY_SIZE(allowed_args)];
    mp_arg_parse_all_kw_array(n_args, n_kw, all_args, MP_ARRAY_SIZE(allowed_args), allowed_args, args);

    const char *title = (args[ARG_title].u_obj == mp_const_none)
        ? "TT-UI"
        : mp_obj_str_get_str(args[ARG_title].u_obj);

    ttui_window_t *win = ttui_window_create_ex(title, (int32_t)args[ARG_width].u_int,
                                               (int32_t)args[ARG_height].u_int,
                                               args[ARG_resizable].u_bool ? TTUI_WIN_RESIZABLE : 0u);
    if (!win) {
        mp_ttos_raise_oserror(ttui_last_error());
    }

    ttui_py_window_t *pw = mp_obj_malloc_with_finaliser(ttui_py_window_t, type);
    pw->win = win;
    pw->widgets = mp_obj_new_list(0, NULL);
    pw->timers = mp_obj_new_list(0, NULL);
    pw->extras = mp_obj_new_list(0, NULL);
    pw->on_key_cb = mp_const_none;
    pw->on_close_cb = mp_const_none;
    pw->on_resize_cb = mp_const_none;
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
    { MP_ROM_QSTR(MP_QSTR_on_resize),       MP_ROM_PTR(&win_on_resize_obj) },
    { MP_ROM_QSTR(MP_QSTR_add_list),        MP_ROM_PTR(&win_add_list_obj) },
    { MP_ROM_QSTR(MP_QSTR_add_tabs),        MP_ROM_PTR(&win_add_tabs_obj) },
    { MP_ROM_QSTR(MP_QSTR_add_scroll),      MP_ROM_PTR(&win_add_scroll_obj) },
    { MP_ROM_QSTR(MP_QSTR_add_menu_button), MP_ROM_PTR(&win_add_menu_button_obj) },
    { MP_ROM_QSTR(MP_QSTR_add_editor),      MP_ROM_PTR(&win_add_editor_obj) },
    { MP_ROM_QSTR(MP_QSTR_popup_menu),      MP_ROM_PTR(&win_popup_menu_obj) },
    { MP_ROM_QSTR(MP_QSTR_file_dialog),     MP_ROM_PTR(&win_file_dialog_obj) },
    { MP_ROM_QSTR(MP_QSTR_confirm),         MP_ROM_PTR(&win_confirm_obj) },
    { MP_ROM_QSTR(MP_QSTR_input_dialog),    MP_ROM_PTR(&win_input_dialog_obj) },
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

/* clipboard_get() -> str (spec rev 7 §7.7): ttui_clipboard_get with room for the
 * NUL; the temporary buffer is zeroed before it is released. */
static mp_obj_t mod_ttui_clipboard_get(void) {
    const size_t cap = (size_t)TTOS_CLIP_MAX + 1u;
    char *buf = m_new(char, cap);
    int64_t rc = ttui_clipboard_get(buf, cap);
    if (rc < 0) {
        memset(buf, 0, cap);
        m_del(char, buf, cap);
        mp_ttos_raise_oserror(rc);
    }
    size_t n = (rc > (int64_t)TTOS_CLIP_MAX) ? (size_t)TTOS_CLIP_MAX : (size_t)rc;
    mp_obj_t s = mp_ttos_new_str_lossy((const uint8_t *)buf, n);
    memset(buf, 0, cap);
    m_del(char, buf, cap);
    return s;
}
static MP_DEFINE_CONST_FUN_OBJ_0(mod_ttui_clipboard_get_obj, mod_ttui_clipboard_get);

/* clipboard_set(s): str or buffer, else TypeError. */
static mp_obj_t mod_ttui_clipboard_set(mp_obj_t data_obj) {
    const char *data;
    size_t len;
    if (mp_obj_is_str(data_obj)) {
        data = mp_obj_str_get_data(data_obj, &len);
    } else {
        mp_buffer_info_t bufinfo;
        if (!mp_get_buffer(data_obj, &bufinfo, MP_BUFFER_READ)) {
            mp_raise_TypeError(MP_ERROR_TEXT("clipboard_set expects str or buffer"));
        }
        data = (const char *)bufinfo.buf;
        len = bufinfo.len;
    }
    check_rc(ttui_clipboard_set(data, len));
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_1(mod_ttui_clipboard_set_obj, mod_ttui_clipboard_set);

static const mp_rom_map_elem_t mp_module_tt_ui_globals_table[] = {
    { MP_ROM_QSTR(MP_QSTR___name__),      MP_ROM_QSTR(MP_QSTR_tt_ui) },
    { MP_ROM_QSTR(MP_QSTR_Window),        MP_ROM_PTR(&ttui_py_window_type) },
    { MP_ROM_QSTR(MP_QSTR_Widget),        MP_ROM_PTR(&ttui_py_widget_type) },
    { MP_ROM_QSTR(MP_QSTR_Canvas),        MP_ROM_PTR(&ttui_py_canvas_type) },
    { MP_ROM_QSTR(MP_QSTR_List),          MP_ROM_PTR(&ttui_py_list_type) },
    { MP_ROM_QSTR(MP_QSTR_Scroll),        MP_ROM_PTR(&ttui_py_scroll_type) },
    { MP_ROM_QSTR(MP_QSTR_Editor),        MP_ROM_PTR(&ttui_py_editor_type) },
    { MP_ROM_QSTR(MP_QSTR_pump),          MP_ROM_PTR(&mod_ttui_pump_obj) },
    { MP_ROM_QSTR(MP_QSTR_color),         MP_ROM_PTR(&mod_ttui_color_obj) },
    { MP_ROM_QSTR(MP_QSTR_clipboard_get), MP_ROM_PTR(&mod_ttui_clipboard_get_obj) },
    { MP_ROM_QSTR(MP_QSTR_clipboard_set), MP_ROM_PTR(&mod_ttui_clipboard_set_obj) },

    /* Keys (TTOS_KEY_*) */
    { MP_ROM_QSTR(MP_QSTR_KEY_ENTER),     MP_ROM_INT(TTOS_KEY_ENTER) },
    { MP_ROM_QSTR(MP_QSTR_KEY_ESCAPE),    MP_ROM_INT(TTOS_KEY_ESCAPE) },
    { MP_ROM_QSTR(MP_QSTR_KEY_TAB),       MP_ROM_INT(TTOS_KEY_TAB) },
    { MP_ROM_QSTR(MP_QSTR_KEY_BACKSPACE), MP_ROM_INT(TTOS_KEY_BACKSPACE) },
    { MP_ROM_QSTR(MP_QSTR_KEY_UP),        MP_ROM_INT(TTOS_KEY_UP) },
    { MP_ROM_QSTR(MP_QSTR_KEY_DOWN),      MP_ROM_INT(TTOS_KEY_DOWN) },
    { MP_ROM_QSTR(MP_QSTR_KEY_LEFT),      MP_ROM_INT(TTOS_KEY_LEFT) },
    { MP_ROM_QSTR(MP_QSTR_KEY_RIGHT),     MP_ROM_INT(TTOS_KEY_RIGHT) },
    { MP_ROM_QSTR(MP_QSTR_KEY_HOME),      MP_ROM_INT(TTOS_KEY_HOME) },
    { MP_ROM_QSTR(MP_QSTR_KEY_END),       MP_ROM_INT(TTOS_KEY_END) },
    { MP_ROM_QSTR(MP_QSTR_KEY_PAGE_UP),   MP_ROM_INT(TTOS_KEY_PAGE_UP) },
    { MP_ROM_QSTR(MP_QSTR_KEY_PAGE_DOWN), MP_ROM_INT(TTOS_KEY_PAGE_DOWN) },
    { MP_ROM_QSTR(MP_QSTR_KEY_DELETE),    MP_ROM_INT(TTOS_KEY_DELETE) },
    { MP_ROM_QSTR(MP_QSTR_KEY_F5),        MP_ROM_INT(TTOS_KEY_F5) },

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

    /* rev 10 (spec rev 10 §7.31): anchors, file dialog modes, editor */
    { MP_ROM_QSTR(MP_QSTR_ANCHOR_LEFT),    MP_ROM_INT(TTUI_ANCHOR_LEFT) },
    { MP_ROM_QSTR(MP_QSTR_ANCHOR_TOP),     MP_ROM_INT(TTUI_ANCHOR_TOP) },
    { MP_ROM_QSTR(MP_QSTR_ANCHOR_RIGHT),   MP_ROM_INT(TTUI_ANCHOR_RIGHT) },
    { MP_ROM_QSTR(MP_QSTR_ANCHOR_BOTTOM),  MP_ROM_INT(TTUI_ANCHOR_BOTTOM) },
    { MP_ROM_QSTR(MP_QSTR_FD_OPEN),        MP_ROM_INT(TTUI_FD_OPEN) },
    { MP_ROM_QSTR(MP_QSTR_FD_SAVE),        MP_ROM_INT(TTUI_FD_SAVE) },
    { MP_ROM_QSTR(MP_QSTR_FD_DIR),         MP_ROM_INT(TTUI_FD_DIR) },
    { MP_ROM_QSTR(MP_QSTR_LANG_NONE),      MP_ROM_INT(TTUI_LANG_NONE) },
    { MP_ROM_QSTR(MP_QSTR_LANG_PY),        MP_ROM_INT(TTUI_LANG_PY) },
    { MP_ROM_QSTR(MP_QSTR_LANG_JS),        MP_ROM_INT(TTUI_LANG_JS) },
    { MP_ROM_QSTR(MP_QSTR_LANG_C),         MP_ROM_INT(TTUI_LANG_C) },
    { MP_ROM_QSTR(MP_QSTR_LANG_RS),        MP_ROM_INT(TTUI_LANG_RS) },
    { MP_ROM_QSTR(MP_QSTR_LANG_TTSH),      MP_ROM_INT(TTUI_LANG_TTSH) },
    { MP_ROM_QSTR(MP_QSTR_ED_READONLY),    MP_ROM_INT(TTUI_ED_READONLY) },
    { MP_ROM_QSTR(MP_QSTR_ED_WRAP),        MP_ROM_INT(TTUI_ED_WRAP) },
    { MP_ROM_QSTR(MP_QSTR_ED_NO_GUTTER),   MP_ROM_INT(TTUI_ED_NO_GUTTER) },
    { MP_ROM_QSTR(MP_QSTR_HL_TEXT),        MP_ROM_INT(TTUI_HL_TEXT) },
    { MP_ROM_QSTR(MP_QSTR_HL_KEYWORD),     MP_ROM_INT(TTUI_HL_KEYWORD) },
    { MP_ROM_QSTR(MP_QSTR_HL_STRING),      MP_ROM_INT(TTUI_HL_STRING) },
    { MP_ROM_QSTR(MP_QSTR_HL_COMMENT),     MP_ROM_INT(TTUI_HL_COMMENT) },
    { MP_ROM_QSTR(MP_QSTR_HL_NUMBER),      MP_ROM_INT(TTUI_HL_NUMBER) },
    { MP_ROM_QSTR(MP_QSTR_HL_PREPROC),     MP_ROM_INT(TTUI_HL_PREPROC) },
    { MP_ROM_QSTR(MP_QSTR_HL_ACCENT),      MP_ROM_INT(TTUI_HL_ACCENT) },
};
static MP_DEFINE_CONST_DICT(mp_module_tt_ui_globals, mp_module_tt_ui_globals_table);

const mp_obj_module_t mp_module_tt_ui = {
    .base = { &mp_type_module },
    .globals = (mp_obj_dict_t *)&mp_module_tt_ui_globals,
};

MP_REGISTER_MODULE(MP_QSTR_tt_ui, mp_module_tt_ui);
