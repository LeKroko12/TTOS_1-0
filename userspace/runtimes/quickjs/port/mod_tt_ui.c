/*
 * TTOS 1.0 - QuickJS module `tt_ui` binding userspace/tt_ui (spec rev 5 §7.11)
 *
 * Lifetime & GC safety:
 *   - Every open JS Window is kept in `g_open_windows` with a strong reference
 *     (`self_ref`) to its JS object until closed (via close() or TTOS_EV_CLOSE).
 *     While open, it cannot be garbage-collected even if user code drops its
 *     variable.
 *   - Once closed and outside any TT-UI callback (`g_in_cb == 0`), the window
 *     is unlinked and `self_ref` is released. `ttui_window_destroy()` runs in
 *     the Window finalizer once JS no longer references the object.
 *   - Window holds strong references to all its Widgets, Timers, and callbacks;
 *     Widget holds a strong reference to its parent Window and its callback.
 *     Both classes implement `gc_mark` so reference cycles (Window <-> Closure)
 *     are collected by QuickJS once the window is closed.
 *
 * Callback safety:
 *   - C->JS callbacks duplicate the JS function before calling with `this =
 *     undefined`. Exceptions are reported via `qjs_report_exception()` and the
 *     event loop continues without running promise jobs immediately (handled by
 *     the outer loop after `ttui_pump()`).
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "ttos.h"
#include "tt_ui.h"

/* Upstream quickjs.h static inline helpers trip -Wunused-parameter and
 * -Wcast-function-type-mismatch; silence them for that header only (same
 * pattern as port/qjs_internal.h), the port code itself stays fully checked. */
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-parameter"
#pragma clang diagnostic ignored "-Wcast-function-type-mismatch"
#include "quickjs.h"
#pragma clang diagnostic pop

#include "qjs_port.h"

#ifndef countof
#define countof(x) (sizeof(x) / sizeof((x)[0]))
#endif

/* ---- Class IDs & internal structures -------------------------------------- */

static JSClassID g_window_class_id = 0;
static JSClassID g_widget_class_id = 0;
static JSClassID g_canvas_class_id = 0;

typedef struct QjsWindow QjsWindow;

typedef struct QjsTimerEntry {
    struct QjsTimerEntry* next;
    QjsWindow*            win_obj;
    int64_t               timer_id;
    JSValue               callback;
} QjsTimerEntry;

typedef struct QjsWidgetNode {
    struct QjsWidgetNode* next;
    JSValue               widget_val;
} QjsWidgetNode;

typedef struct QjsOneShotCb {
    struct QjsOneShotCb* next;
    QjsWindow*           pw;
    JSContext*           ctx;
    JSValue              cb;
} QjsOneShotCb;

struct QjsWindow {
    JSContext*        ctx;
    ttui_window_t*    win;
    JSValue           self_ref;
    bool              in_open_list;
    struct QjsWindow* next_open;

    JSValue           on_key_cb;
    JSValue           on_close_cb;
    JSValue           on_resize_cb;
    QjsWidgetNode*    widgets;
    QjsTimerEntry*    timers;
    QjsOneShotCb*     pending_cbs;
};

typedef struct QjsWidget {
    JSContext* ctx;
    JSValue    window_val;
    QjsWindow* parent;
    ttui_id_t  id;
    int        kind;
    JSValue    callback;
    JSValue    callback2;
    JSValue    callback3;
} QjsWidget;

static QjsWindow* g_open_windows = NULL;
static int        g_in_cb        = 0;

/* ---- Open window list & pruning ------------------------------------------- */

static void open_list_add(QjsWindow* pw, JSValueConst win_val) {
    if (pw->in_open_list) {
        return;
    }
    pw->self_ref     = JS_DupValue(pw->ctx, win_val);
    pw->next_open    = g_open_windows;
    g_open_windows   = pw;
    pw->in_open_list = true;
}

static void open_list_unlink_only(QjsWindow* pw) {
    if (!pw->in_open_list) {
        return;
    }
    QjsWindow** pp = &g_open_windows;
    while (*pp) {
        if (*pp == pw) {
            *pp = pw->next_open;
            break;
        }
        pp = &(*pp)->next_open;
    }
    pw->next_open    = NULL;
    pw->in_open_list = false;
}

static void prune_closed_windows(void) {
    if (g_in_cb > 0) {
        return;
    }
    /* Detach closed windows first, then release their JS references so a
     * re-entrant finalizer never sees a mutated list during traversal. */
    QjsWindow*  detached = NULL;
    QjsWindow** pp       = &g_open_windows;
    while (*pp) {
        QjsWindow* pw = *pp;
        if (!pw->win || !ttui_is_open(pw->win)) {
            *pp              = pw->next_open;
            pw->in_open_list = false;
            pw->next_open    = detached;
            detached         = pw;
        } else {
            pp = &pw->next_open;
        }
    }
    while (detached) {
        QjsWindow* pw   = detached;
        detached        = pw->next_open;
        pw->next_open   = NULL;
        JSContext* ctx  = pw->ctx;
        JSValue    ref  = pw->self_ref;
        pw->self_ref    = JS_UNDEFINED;
        if (!JS_IsUndefined(ref)) {
            JS_FreeValue(ctx, ref);
        }
    }
}

int qjs_tt_ui_open_windows(void) {
    prune_closed_windows();
    int count = 0;
    for (QjsWindow* pw = g_open_windows; pw != NULL; pw = pw->next_open) {
        if (pw->win && ttui_is_open(pw->win)) {
            count++;
        }
    }
    return count;
}

/* ---- Argument parsing helpers (§7.11) ------------------------------------- */

#define MAX_ARG_SPECS 8

typedef struct ArgSpec {
    const char* name;
    bool        required;
    bool        is_required_text;
} ArgSpec;

static bool is_plain_options_object(JSContext* ctx, JSValueConst val) {
    if (!JS_IsObject(val)) {
        return false;
    }
    if (JS_IsArray(ctx, val) > 0) {
        return false;
    }
    if (JS_IsFunction(ctx, val)) {
        return false;
    }
    return true;
}

static void free_parsed_args(JSContext* ctx, JSValue* vals, size_t count) {
    for (size_t i = 0; i < count; ++i) {
        JS_FreeValue(ctx, vals[i]);
        vals[i] = JS_UNDEFINED;
    }
}

/* Parses positional arguments + optional trailing named options object.
 * On success returns 0 and fills out_vals[0..spec_count-1] with owned JSValues
 * (JS_UNDEFINED where omitted/defaulted); caller must call free_parsed_args().
 * On error throws TypeError / propagates exception and returns -1. */
static int parse_args(JSContext* ctx, int argc, JSValueConst* argv,
                      const ArgSpec* specs, size_t spec_count,
                      JSValue* out_vals) {
    bool provided[MAX_ARG_SPECS];
    for (size_t i = 0; i < spec_count; ++i) {
        out_vals[i] = JS_UNDEFINED;
        provided[i] = false;
    }

    bool has_opts = false;
    int  pos_argc = argc;
    if (argc > 0 && is_plain_options_object(ctx, argv[argc - 1])) {
        size_t last_idx = (size_t)(argc - 1);
        if (!(last_idx < spec_count && specs[last_idx].is_required_text)) {
            has_opts = true;
            pos_argc = argc - 1;
        }
    }

    for (int i = 0; i < pos_argc && (size_t)i < spec_count; ++i) {
        if (!JS_IsUndefined(argv[i])) {
            out_vals[i] = JS_DupValue(ctx, argv[i]);
            provided[i] = true;
        }
    }

    if (has_opts) {
        JSValueConst    opts       = argv[argc - 1];
        JSPropertyEnum* props      = NULL;
        uint32_t        prop_count = 0;
        if (JS_GetOwnPropertyNames(ctx, &props, &prop_count, opts,
                                   JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY) < 0) {
            free_parsed_args(ctx, out_vals, spec_count);
            return -1;
        }

        int err = 0;
        for (uint32_t i = 0; i < prop_count; ++i) {
            const char* key = JS_AtomToCString(ctx, props[i].atom);
            if (!key) {
                err = -1;
                break;
            }
            int found = -1;
            for (size_t j = 0; j < spec_count; ++j) {
                if (strcmp(specs[j].name, key) == 0) {
                    found = (int)j;
                    break;
                }
            }
            if (found < 0) {
                JS_ThrowTypeError(ctx, "unbekanntes Argument %s", key);
                JS_FreeCString(ctx, key);
                err = -1;
                break;
            }
            if (provided[found]) {
                JS_ThrowTypeError(ctx, "doppeltes Argument %s", specs[found].name);
                JS_FreeCString(ctx, key);
                err = -1;
                break;
            }
            JS_FreeCString(ctx, key);

            JSValue v = JS_GetProperty(ctx, opts, props[i].atom);
            if (JS_IsException(v)) {
                err = -1;
                break;
            }
            provided[found] = true;
            if (!JS_IsUndefined(v)) {
                out_vals[found] = v;
            } else {
                JS_FreeValue(ctx, v);
            }
        }

        for (uint32_t i = 0; i < prop_count; ++i) {
            JS_FreeAtom(ctx, props[i].atom);
        }
        js_free(ctx, props);

        if (err < 0) {
            free_parsed_args(ctx, out_vals, spec_count);
            return -1;
        }
    }

    for (size_t i = 0; i < spec_count; ++i) {
        if (specs[i].required && !provided[i]) {
            JS_ThrowTypeError(ctx, "fehlendes Argument %s", specs[i].name);
            free_parsed_args(ctx, out_vals, spec_count);
            return -1;
        }
    }

    return 0;
}

static int arg_to_int32_default(JSContext* ctx, JSValueConst val, int32_t def, int32_t* out) {
    if (JS_IsUndefined(val)) {
        *out = def;
        return 0;
    }
    return JS_ToInt32(ctx, out, val);
}

static int arg_to_color(JSContext* ctx, JSValueConst val, ttui_window_t* win,
                        int default_role, uint32_t* out) {
    if (JS_IsUndefined(val) || JS_IsNull(val)) {
        *out = ttui_color(win, default_role);
        return 0;
    }
    int32_t c = 0;
    if (JS_ToInt32(ctx, &c, val) < 0) {
        return -1;
    }
    *out = (uint32_t)c & 0xFFFFFFu;
    return 0;
}

/* Validates an optional callback: undefined/null -> JS_UNDEFINED; function ->
 * duplicated function; anything else -> TypeError. */
static int arg_to_opt_callback(JSContext* ctx, JSValueConst val, JSValue* out) {
    if (JS_IsUndefined(val) || JS_IsNull(val)) {
        *out = JS_UNDEFINED;
        return 0;
    }
    if (!JS_IsFunction(ctx, val)) {
        JS_ThrowTypeError(ctx, "Callback muss eine Funktion oder null sein");
        return -1;
    }
    *out = JS_DupValue(ctx, val);
    return 0;
}

/* ---- Opaque getters ------------------------------------------------------- */

static QjsWindow* get_window_obj(JSContext* ctx, JSValueConst this_val) {
    QjsWindow* pw = (QjsWindow*)JS_GetOpaque(this_val, g_window_class_id);
    if (!pw) {
        JS_ThrowTypeError(ctx, "kein Window-Objekt");
        return NULL;
    }
    return pw;
}

static ttui_window_t* require_window(JSContext* ctx, JSValueConst this_val, QjsWindow** out_pw) {
    QjsWindow* pw = get_window_obj(ctx, this_val);
    if (!pw) {
        return NULL;
    }
    if (out_pw) {
        *out_pw = pw;
    }
    if (!pw->win) {
        qjs_throw_oserror(ctx, TTOS_ERR_BADF);
        return NULL;
    }
    return pw->win;
}

static QjsWidget* get_widget_obj(JSContext* ctx, JSValueConst this_val) {
    QjsWidget* w = (QjsWidget*)JS_GetOpaque(this_val, g_widget_class_id);
    if (!w) {
        w = (QjsWidget*)JS_GetOpaque(this_val, g_canvas_class_id);
    }
    if (!w) {
        JS_ThrowTypeError(ctx, "kein Widget-Objekt");
        return NULL;
    }
    return w;
}

static QjsWidget* get_canvas_obj(JSContext* ctx, JSValueConst this_val) {
    QjsWidget* w = (QjsWidget*)JS_GetOpaque(this_val, g_canvas_class_id);
    if (!w) {
        JS_ThrowTypeError(ctx, "kein Canvas-Objekt");
        return NULL;
    }
    return w;
}

static ttui_window_t* require_widget_win(JSContext* ctx, const QjsWidget* w) {
    if (!w || !w->parent || !w->parent->win) {
        qjs_throw_oserror(ctx, TTOS_ERR_BADF);
        return NULL;
    }
    return w->parent->win;
}

/* ---- C -> JS callback trampolines ----------------------------------------- */

static void invoke_js_callback(JSContext* ctx, JSValueConst cb, int argc, JSValueConst* argv) {
    if (JS_IsUndefined(cb) || JS_IsNull(cb)) {
        return;
    }
    JSValue fn = JS_DupValue(ctx, cb);
    g_in_cb++;
    JSValue ret = JS_Call(ctx, fn, JS_UNDEFINED, argc, argv);
    g_in_cb--;
    JS_FreeValue(ctx, fn);
    if (JS_IsException(ret)) {
        qjs_report_exception(ctx);
    } else {
        JS_FreeValue(ctx, ret);
    }
}

static void cb_button_click(ttui_window_t* win, ttui_id_t id, void* user) {
    (void)win;
    (void)id;
    QjsWidget* w = (QjsWidget*)user;
    if (!w || JS_IsUndefined(w->callback)) {
        return;
    }
    invoke_js_callback(w->ctx, w->callback, 0, NULL);
}

static void cb_input_submit(ttui_window_t* win, ttui_id_t id, void* user) {
    QjsWidget* w = (QjsWidget*)user;
    if (!w || JS_IsUndefined(w->callback)) {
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
    JSValue arg = JS_NewStringLen(w->ctx, buf, (size_t)len);
    if (JS_IsException(arg)) {
        qjs_report_exception(w->ctx);
        return;
    }
    invoke_js_callback(w->ctx, w->callback, 1, &arg);
    JS_FreeValue(w->ctx, arg);
}

static void cb_checkbox_change(ttui_window_t* win, ttui_id_t id, void* user) {
    QjsWidget* w = (QjsWidget*)user;
    if (!w || JS_IsUndefined(w->callback)) {
        return;
    }
    int64_t val = ttui_get_value(win, id);
    if (val < 0) {
        return;
    }
    JSValue arg = JS_NewBool(w->ctx, val != 0);
    invoke_js_callback(w->ctx, w->callback, 1, &arg);
    JS_FreeValue(w->ctx, arg);
}

static void cb_canvas_mouse(ttui_window_t* win, ttui_id_t id, const ttos_event_t* ev, void* user) {
    (void)win;
    (void)id;
    QjsWidget* w = (QjsWidget*)user;
    if (!w || !ev || JS_IsUndefined(w->callback)) {
        return;
    }
    const char* kind = "move";
    if (ev->type == TTOS_EV_MOUSE_DOWN) {
        kind = "down";
    } else if (ev->type == TTOS_EV_MOUSE_UP) {
        kind = "up";
    }
    JSValue args[4];
    args[0] = JS_NewString(w->ctx, kind);
    args[1] = JS_NewInt32(w->ctx, ev->x);
    args[2] = JS_NewInt32(w->ctx, ev->y);
    args[3] = JS_NewUint32(w->ctx, ev->buttons);
    if (JS_IsException(args[0])) {
        qjs_report_exception(w->ctx);
        return;
    }
    invoke_js_callback(w->ctx, w->callback, 4, args);
    for (int i = 0; i < 4; ++i) {
        JS_FreeValue(w->ctx, args[i]);
    }
}

static void cb_window_key(ttui_window_t* win, const ttos_event_t* ev, void* user) {
    (void)win;
    QjsWindow* pw = (QjsWindow*)user;
    if (!pw || !ev || JS_IsUndefined(pw->on_key_cb)) {
        return;
    }
    JSValue ch_val;
    if (ev->ch != 0u && ev->ch <= 0x10FFFFu && !(ev->ch >= 0xD800u && ev->ch <= 0xDFFFu)) {
        char ch_buf[4];
        size_t n = 0;
        uint32_t cp = ev->ch;
        if (cp < 0x80u) {
            ch_buf[n++] = (char)cp;
        } else if (cp < 0x800u) {
            ch_buf[n++] = (char)(0xC0u | (cp >> 6));
            ch_buf[n++] = (char)(0x80u | (cp & 0x3Fu));
        } else if (cp < 0x10000u) {
            ch_buf[n++] = (char)(0xE0u | (cp >> 12));
            ch_buf[n++] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
            ch_buf[n++] = (char)(0x80u | (cp & 0x3Fu));
        } else {
            ch_buf[n++] = (char)(0xF0u | (cp >> 18));
            ch_buf[n++] = (char)(0x80u | ((cp >> 12) & 0x3Fu));
            ch_buf[n++] = (char)(0x80u | ((cp >> 6) & 0x3Fu));
            ch_buf[n++] = (char)(0x80u | (cp & 0x3Fu));
        }
        ch_val = JS_NewStringLen(pw->ctx, ch_buf, n);
    } else {
        ch_val = JS_NewStringLen(pw->ctx, "", 0);
    }
    if (JS_IsException(ch_val)) {
        qjs_report_exception(pw->ctx);
        return;
    }
    JSValue args[3] = {
        JS_NewUint32(pw->ctx, ev->key),
        ch_val,
        JS_NewUint32(pw->ctx, ev->mods),
    };
    invoke_js_callback(pw->ctx, pw->on_key_cb, 3, args);
    for (int i = 0; i < 3; ++i) {
        JS_FreeValue(pw->ctx, args[i]);
    }
}

static bool cb_window_close(ttui_window_t* win, void* user) {
    (void)win;
    QjsWindow* pw = (QjsWindow*)user;
    if (!pw || JS_IsUndefined(pw->on_close_cb)) {
        return true;
    }
    JSContext* ctx = pw->ctx;
    JSValue    fn  = JS_DupValue(ctx, pw->on_close_cb);
    bool       allow_close = true;

    g_in_cb++;
    JSValue ret = JS_Call(ctx, fn, JS_UNDEFINED, 0, NULL);
    g_in_cb--;
    JS_FreeValue(ctx, fn);

    if (JS_IsException(ret)) {
        qjs_report_exception(ctx);
    } else {
        if (JS_IsBool(ret) && !JS_ToBool(ctx, ret)) {
            allow_close = false;
        }
        JS_FreeValue(ctx, ret);
    }
    return allow_close;
}

static void cb_timer(ttui_window_t* win, int64_t timer_id, void* user) {
    (void)win;
    (void)timer_id;
    QjsTimerEntry* pt = (QjsTimerEntry*)user;
    if (!pt || !pt->win_obj || JS_IsUndefined(pt->callback)) {
        return;
    }
    /* Duplicate ctx and callback before calling so cancel() inside the
     * callback can safely free pt. */
    JSContext* ctx = pt->win_obj->ctx;
    invoke_js_callback(ctx, pt->callback, 0, NULL);
}

static void cb_window_resize(ttui_window_t* win, int32_t w, int32_t h, void* user) {
    (void)win;
    QjsWindow* pw = (QjsWindow*)user;
    if (!pw || JS_IsUndefined(pw->on_resize_cb)) {
        return;
    }
    JSValue args[2] = {
        JS_NewInt32(pw->ctx, w),
        JS_NewInt32(pw->ctx, h),
    };
    invoke_js_callback(pw->ctx, pw->on_resize_cb, 2, args);
    JS_FreeValue(pw->ctx, args[0]);
    JS_FreeValue(pw->ctx, args[1]);
}

static void cb_list_select(ttui_window_t* win, ttui_id_t id, int32_t row, void* user) {
    (void)win;
    (void)id;
    QjsWidget* w = (QjsWidget*)user;
    if (!w || JS_IsUndefined(w->callback)) return;
    JSValue arg = JS_NewInt32(w->ctx, row);
    invoke_js_callback(w->ctx, w->callback, 1, &arg);
    JS_FreeValue(w->ctx, arg);
}

static void cb_list_activate(ttui_window_t* win, ttui_id_t id, int32_t row, void* user) {
    (void)win;
    (void)id;
    QjsWidget* w = (QjsWidget*)user;
    if (!w || JS_IsUndefined(w->callback2)) return;
    JSValue arg = JS_NewInt32(w->ctx, row);
    invoke_js_callback(w->ctx, w->callback2, 1, &arg);
    JS_FreeValue(w->ctx, arg);
}

static void cb_list_context(ttui_window_t* win, ttui_id_t id, int32_t row, void* user) {
    (void)win;
    (void)id;
    QjsWidget* w = (QjsWidget*)user;
    if (!w || JS_IsUndefined(w->callback3)) return;
    JSValue arg = JS_NewInt32(w->ctx, row);
    invoke_js_callback(w->ctx, w->callback3, 1, &arg);
    JS_FreeValue(w->ctx, arg);
}

static void cb_tabs_change(ttui_window_t* win, ttui_id_t id, void* user) {
    QjsWidget* w = (QjsWidget*)user;
    if (!w || JS_IsUndefined(w->callback)) return;
    int64_t val = ttui_get_value(win, id);
    JSValue arg = JS_NewInt64(w->ctx, val >= 0 ? val : 0);
    invoke_js_callback(w->ctx, w->callback, 1, &arg);
    JS_FreeValue(w->ctx, arg);
}

static void cb_editor_change(ttui_window_t* win, ttui_id_t id, void* user) {
    (void)win;
    (void)id;
    QjsWidget* w = (QjsWidget*)user;
    if (!w || JS_IsUndefined(w->callback)) return;
    invoke_js_callback(w->ctx, w->callback, 0, NULL);
}

static void cb_menu_btn_pick(ttui_window_t* win, int32_t item, void* user) {
    (void)win;
    QjsWidget* w = (QjsWidget*)user;
    if (!w || JS_IsUndefined(w->callback)) return;
    JSValue arg = JS_NewInt32(w->ctx, item);
    invoke_js_callback(w->ctx, w->callback, 1, &arg);
    JS_FreeValue(w->ctx, arg);
}

static QjsOneShotCb* oneshot_alloc(JSContext* ctx, QjsWindow* pw, JSValue cb_owned) {
    QjsOneShotCb* oc = (QjsOneShotCb*)js_mallocz(ctx, sizeof(QjsOneShotCb));
    if (!oc) {
        JS_FreeValue(ctx, cb_owned);
        return NULL;
    }
    oc->pw   = pw;
    oc->ctx  = ctx;
    oc->cb   = cb_owned;
    oc->next = pw->pending_cbs;
    pw->pending_cbs = oc;
    return oc;
}

static void oneshot_unlink(QjsOneShotCb* oc) {
    if (!oc || !oc->pw) return;
    QjsOneShotCb** pp = &oc->pw->pending_cbs;
    while (*pp) {
        if (*pp == oc) {
            *pp = oc->next;
            break;
        }
        pp = &(*pp)->next;
    }
    oc->next = NULL;
    oc->pw = NULL;
}

static void cb_oneshot_menu(ttui_window_t* win, int32_t item, void* user) {
    (void)win;
    QjsOneShotCb* oc = (QjsOneShotCb*)user;
    if (!oc) return;
    JSContext* ctx = oc->ctx;
    JSValue cb = oc->cb;
    oc->cb = JS_UNDEFINED;
    oneshot_unlink(oc);
    js_free(ctx, oc);
    if (!JS_IsUndefined(cb)) {
        JSValue arg = JS_NewInt32(ctx, item);
        invoke_js_callback(ctx, cb, 1, &arg);
        JS_FreeValue(ctx, arg);
        JS_FreeValue(ctx, cb);
    }
}

static void cb_oneshot_text(ttui_window_t* win, const char* text_or_null, void* user) {
    (void)win;
    QjsOneShotCb* oc = (QjsOneShotCb*)user;
    if (!oc) return;
    JSContext* ctx = oc->ctx;
    JSValue cb = oc->cb;
    oc->cb = JS_UNDEFINED;
    oneshot_unlink(oc);
    js_free(ctx, oc);
    if (!JS_IsUndefined(cb)) {
        JSValue arg = text_or_null ? JS_NewString(ctx, text_or_null) : JS_NULL;
        if (!JS_IsException(arg)) {
            invoke_js_callback(ctx, cb, 1, &arg);
            JS_FreeValue(ctx, arg);
        } else {
            qjs_report_exception(ctx);
        }
        JS_FreeValue(ctx, cb);
    }
}

static void cb_oneshot_choice(ttui_window_t* win, int32_t button, void* user) {
    (void)win;
    QjsOneShotCb* oc = (QjsOneShotCb*)user;
    if (!oc) return;
    JSContext* ctx = oc->ctx;
    JSValue cb = oc->cb;
    oc->cb = JS_UNDEFINED;
    oneshot_unlink(oc);
    js_free(ctx, oc);
    if (!JS_IsUndefined(cb)) {
        JSValue arg = JS_NewInt32(ctx, button);
        invoke_js_callback(ctx, cb, 1, &arg);
        JS_FreeValue(ctx, arg);
        JS_FreeValue(ctx, cb);
    }
}

/* ---- Finalizers & GC mark functions --------------------------------------- */

static void js_window_finalizer(JSRuntime* rt, JSValue val) {
    QjsWindow* pw = (QjsWindow*)JS_GetOpaque(val, g_window_class_id);
    if (!pw) {
        return;
    }
    if (pw->in_open_list) {
        open_list_unlink_only(pw);
    }
    /* self_ref is normally JS_UNDEFINED here; guard against runtime shutdown. */
    pw->self_ref = JS_UNDEFINED;

    QjsWidgetNode* wn = pw->widgets;
    pw->widgets = NULL;
    while (wn) {
        QjsWidgetNode* next = wn->next;
        JS_FreeValueRT(rt, wn->widget_val);
        js_free_rt(rt, wn);
        wn = next;
    }

    QjsTimerEntry* tm = pw->timers;
    pw->timers = NULL;
    while (tm) {
        QjsTimerEntry* next = tm->next;
        JS_FreeValueRT(rt, tm->callback);
        js_free_rt(rt, tm);
        tm = next;
    }

    JS_FreeValueRT(rt, pw->on_key_cb);
    JS_FreeValueRT(rt, pw->on_close_cb);
    JS_FreeValueRT(rt, pw->on_resize_cb);

    QjsOneShotCb* oc = pw->pending_cbs;
    pw->pending_cbs = NULL;
    while (oc) {
        QjsOneShotCb* next = oc->next;
        JS_FreeValueRT(rt, oc->cb);
        js_free_rt(rt, oc);
        oc = next;
    }

    if (pw->win) {
        ttui_window_destroy(pw->win);
        pw->win = NULL;
    }
    js_free_rt(rt, pw);
}

static void js_window_gc_mark(JSRuntime* rt, JSValueConst val, JS_MarkFunc* mark_func) {
    QjsWindow* pw = (QjsWindow*)JS_GetOpaque(val, g_window_class_id);
    if (!pw) {
        return;
    }
    JS_MarkValue(rt, pw->on_key_cb, mark_func);
    JS_MarkValue(rt, pw->on_close_cb, mark_func);
    JS_MarkValue(rt, pw->on_resize_cb, mark_func);
    for (QjsWidgetNode* wn = pw->widgets; wn != NULL; wn = wn->next) {
        JS_MarkValue(rt, wn->widget_val, mark_func);
    }
    for (QjsTimerEntry* tm = pw->timers; tm != NULL; tm = tm->next) {
        JS_MarkValue(rt, tm->callback, mark_func);
    }
    for (QjsOneShotCb* oc = pw->pending_cbs; oc != NULL; oc = oc->next) {
        JS_MarkValue(rt, oc->cb, mark_func);
    }
}

static void js_widget_finalizer_common(JSRuntime* rt, QjsWidget* w) {
    if (!w) {
        return;
    }
    JS_FreeValueRT(rt, w->window_val);
    JS_FreeValueRT(rt, w->callback);
    JS_FreeValueRT(rt, w->callback2);
    JS_FreeValueRT(rt, w->callback3);
    js_free_rt(rt, w);
}

static void js_widget_finalizer(JSRuntime* rt, JSValue val) {
    js_widget_finalizer_common(rt, (QjsWidget*)JS_GetOpaque(val, g_widget_class_id));
}

static void js_canvas_finalizer(JSRuntime* rt, JSValue val) {
    js_widget_finalizer_common(rt, (QjsWidget*)JS_GetOpaque(val, g_canvas_class_id));
}

static void js_widget_gc_mark_common(JSRuntime* rt, QjsWidget* w, JS_MarkFunc* mark_func) {
    if (!w) {
        return;
    }
    JS_MarkValue(rt, w->window_val, mark_func);
    JS_MarkValue(rt, w->callback, mark_func);
    JS_MarkValue(rt, w->callback2, mark_func);
    JS_MarkValue(rt, w->callback3, mark_func);
}

static void js_widget_gc_mark(JSRuntime* rt, JSValueConst val, JS_MarkFunc* mark_func) {
    js_widget_gc_mark_common(rt, (QjsWidget*)JS_GetOpaque(val, g_widget_class_id), mark_func);
}

static void js_canvas_gc_mark(JSRuntime* rt, JSValueConst val, JS_MarkFunc* mark_func) {
    js_widget_gc_mark_common(rt, (QjsWidget*)JS_GetOpaque(val, g_canvas_class_id), mark_func);
}

static const JSClassDef g_window_class_def = {
    "Window",
    .finalizer = js_window_finalizer,
    .gc_mark   = js_window_gc_mark,
};

static const JSClassDef g_widget_class_def = {
    "Widget",
    .finalizer = js_widget_finalizer,
    .gc_mark   = js_widget_gc_mark,
};

static const JSClassDef g_canvas_class_def = {
    "Canvas",
    .finalizer = js_canvas_finalizer,
    .gc_mark   = js_canvas_gc_mark,
};

/* ---- Widget methods ------------------------------------------------------- */

static JSValue js_widget_set_text(JSContext* ctx, JSValueConst this_val,
                                  int argc, JSValueConst* argv) {
    QjsWidget* w = get_widget_obj(ctx, this_val);
    if (!w) {
        return JS_EXCEPTION;
    }
    if (argc < 1) {
        return JS_ThrowTypeError(ctx, "fehlendes Argument s");
    }
    ttui_window_t* win = require_widget_win(ctx, w);
    if (!win) {
        return JS_EXCEPTION;
    }
    const char* s = JS_ToCString(ctx, argv[0]);
    if (!s) {
        return JS_EXCEPTION;
    }
    int64_t rc = ttui_set_text(win, w->id, s);
    JS_FreeCString(ctx, s);
    if (rc < 0) {
        return qjs_throw_oserror(ctx, rc);
    }
    return JS_UNDEFINED;
}

static JSValue js_widget_get_text(JSContext* ctx, JSValueConst this_val,
                                  int argc, JSValueConst* argv) {
    (void)argc;
    (void)argv;
    QjsWidget* w = get_widget_obj(ctx, this_val);
    if (!w) {
        return JS_EXCEPTION;
    }
    ttui_window_t* win = require_widget_win(ctx, w);
    if (!win) {
        return JS_EXCEPTION;
    }
    size_t cap = (w->kind == TTUI_EDITOR)  ? (TTUI_EDITOR_MAX + 1u) :
                 (w->kind == TTUI_TEXTBOX) ? (TTUI_TEXTBOX_MAX + 1u) :
                                             (TTUI_TEXT_MAX + 1u);
    char*  buf = (char*)js_malloc(ctx, cap);
    if (!buf) {
        return JS_EXCEPTION;
    }
    int64_t len = ttui_get_text(win, w->id, buf, cap);
    if (len < 0) {
        js_free(ctx, buf);
        return qjs_throw_oserror(ctx, len);
    }
    size_t actual = (size_t)len;
    if (actual >= cap) {
        actual = cap - 1u;
    }
    JSValue res = JS_NewStringLen(ctx, buf, actual);
    js_free(ctx, buf);
    return res;
}

static JSValue js_widget_append(JSContext* ctx, JSValueConst this_val,
                                int argc, JSValueConst* argv) {
    QjsWidget* w = get_widget_obj(ctx, this_val);
    if (!w) {
        return JS_EXCEPTION;
    }
    if (argc < 1) {
        return JS_ThrowTypeError(ctx, "fehlendes Argument s");
    }
    ttui_window_t* win = require_widget_win(ctx, w);
    if (!win) {
        return JS_EXCEPTION;
    }
    const char* s = JS_ToCString(ctx, argv[0]);
    if (!s) {
        return JS_EXCEPTION;
    }
    int64_t rc = ttui_append_text(win, w->id, s);
    JS_FreeCString(ctx, s);
    if (rc < 0) {
        return qjs_throw_oserror(ctx, rc);
    }
    return JS_UNDEFINED;
}

static JSValue js_widget_clear(JSContext* ctx, JSValueConst this_val,
                               int argc, JSValueConst* argv) {
    (void)argc;
    (void)argv;
    QjsWidget* w = get_widget_obj(ctx, this_val);
    if (!w) {
        return JS_EXCEPTION;
    }
    ttui_window_t* win = require_widget_win(ctx, w);
    if (!win) {
        return JS_EXCEPTION;
    }
    int64_t rc = (w->kind == TTUI_LIST) ? ttui_list_clear(win, w->id)
                                        : ttui_set_text(win, w->id, "");
    if (rc < 0) {
        return qjs_throw_oserror(ctx, rc);
    }
    return JS_UNDEFINED;
}

static JSValue js_widget_set_value(JSContext* ctx, JSValueConst this_val,
                                   int argc, JSValueConst* argv) {
    QjsWidget* w = get_widget_obj(ctx, this_val);
    if (!w) {
        return JS_EXCEPTION;
    }
    if (argc < 1) {
        return JS_ThrowTypeError(ctx, "fehlendes Argument n");
    }
    ttui_window_t* win = require_widget_win(ctx, w);
    if (!win) {
        return JS_EXCEPTION;
    }
    int32_t v = 0;
    if (JS_ToInt32(ctx, &v, argv[0]) < 0) {
        return JS_EXCEPTION;
    }
    int64_t rc = ttui_set_value(win, w->id, v);
    if (rc < 0) {
        return qjs_throw_oserror(ctx, rc);
    }
    return JS_UNDEFINED;
}

static JSValue js_widget_get_value(JSContext* ctx, JSValueConst this_val,
                                   int argc, JSValueConst* argv) {
    (void)argc;
    (void)argv;
    QjsWidget* w = get_widget_obj(ctx, this_val);
    if (!w) {
        return JS_EXCEPTION;
    }
    ttui_window_t* win = require_widget_win(ctx, w);
    if (!win) {
        return JS_EXCEPTION;
    }
    int64_t v = ttui_get_value(win, w->id);
    if (v < 0) {
        return qjs_throw_oserror(ctx, v);
    }
    return JS_NewInt64(ctx, v);
}

static JSValue js_widget_show(JSContext* ctx, JSValueConst this_val,
                              int argc, JSValueConst* argv) {
    (void)argc;
    (void)argv;
    QjsWidget* w = get_widget_obj(ctx, this_val);
    if (!w) {
        return JS_EXCEPTION;
    }
    ttui_window_t* win = require_widget_win(ctx, w);
    if (!win) {
        return JS_EXCEPTION;
    }
    int64_t rc = ttui_set_visible(win, w->id, true);
    if (rc < 0) {
        return qjs_throw_oserror(ctx, rc);
    }
    return JS_UNDEFINED;
}

static JSValue js_widget_hide(JSContext* ctx, JSValueConst this_val,
                              int argc, JSValueConst* argv) {
    (void)argc;
    (void)argv;
    QjsWidget* w = get_widget_obj(ctx, this_val);
    if (!w) {
        return JS_EXCEPTION;
    }
    ttui_window_t* win = require_widget_win(ctx, w);
    if (!win) {
        return JS_EXCEPTION;
    }
    int64_t rc = ttui_set_visible(win, w->id, false);
    if (rc < 0) {
        return qjs_throw_oserror(ctx, rc);
    }
    return JS_UNDEFINED;
}

static JSValue js_widget_enable(JSContext* ctx, JSValueConst this_val,
                                int argc, JSValueConst* argv) {
    (void)argc;
    (void)argv;
    QjsWidget* w = get_widget_obj(ctx, this_val);
    if (!w) {
        return JS_EXCEPTION;
    }
    ttui_window_t* win = require_widget_win(ctx, w);
    if (!win) {
        return JS_EXCEPTION;
    }
    int64_t rc = ttui_set_enabled(win, w->id, true);
    if (rc < 0) {
        return qjs_throw_oserror(ctx, rc);
    }
    return JS_UNDEFINED;
}

static JSValue js_widget_disable(JSContext* ctx, JSValueConst this_val,
                                 int argc, JSValueConst* argv) {
    (void)argc;
    (void)argv;
    QjsWidget* w = get_widget_obj(ctx, this_val);
    if (!w) {
        return JS_EXCEPTION;
    }
    ttui_window_t* win = require_widget_win(ctx, w);
    if (!win) {
        return JS_EXCEPTION;
    }
    int64_t rc = ttui_set_enabled(win, w->id, false);
    if (rc < 0) {
        return qjs_throw_oserror(ctx, rc);
    }
    return JS_UNDEFINED;
}

static JSValue js_widget_focus(JSContext* ctx, JSValueConst this_val,
                               int argc, JSValueConst* argv) {
    (void)argc;
    (void)argv;
    QjsWidget* w = get_widget_obj(ctx, this_val);
    if (!w) {
        return JS_EXCEPTION;
    }
    ttui_window_t* win = require_widget_win(ctx, w);
    if (!win) {
        return JS_EXCEPTION;
    }
    int64_t rc = ttui_focus(win, w->id);
    if (rc < 0) {
        return qjs_throw_oserror(ctx, rc);
    }
    return JS_UNDEFINED;
}

static JSValue js_widget_copy(JSContext* ctx, JSValueConst this_val,
                              int argc, JSValueConst* argv) {
    (void)argc;
    (void)argv;
    QjsWidget* w = get_widget_obj(ctx, this_val);
    if (!w) {
        return JS_EXCEPTION;
    }
    ttui_window_t* win = require_widget_win(ctx, w);
    if (!win) {
        return JS_EXCEPTION;
    }
    int64_t rc = ttui_copy(win, w->id);
    if (rc < 0) {
        return qjs_throw_oserror(ctx, rc);
    }
    return JS_UNDEFINED;
}

static JSValue js_widget_cut(JSContext* ctx, JSValueConst this_val,
                             int argc, JSValueConst* argv) {
    (void)argc;
    (void)argv;
    QjsWidget* w = get_widget_obj(ctx, this_val);
    if (!w) {
        return JS_EXCEPTION;
    }
    ttui_window_t* win = require_widget_win(ctx, w);
    if (!win) {
        return JS_EXCEPTION;
    }
    int64_t rc = ttui_cut(win, w->id);
    if (rc < 0) {
        return qjs_throw_oserror(ctx, rc);
    }
    return JS_UNDEFINED;
}

static JSValue js_widget_paste(JSContext* ctx, JSValueConst this_val,
                               int argc, JSValueConst* argv) {
    (void)argc;
    (void)argv;
    QjsWidget* w = get_widget_obj(ctx, this_val);
    if (!w) {
        return JS_EXCEPTION;
    }
    ttui_window_t* win = require_widget_win(ctx, w);
    if (!win) {
        return JS_EXCEPTION;
    }
    int64_t rc = ttui_paste(win, w->id);
    if (rc < 0) {
        return qjs_throw_oserror(ctx, rc);
    }
    return JS_NewInt64(ctx, rc);
}

/* ---- UTF-8 byte <-> codepoint conversion for selection (§7.31) ------------ */

static size_t utf8_byte_to_cp(const char* s, size_t len, size_t byte_off) {
    if (byte_off > len) byte_off = len;
    size_t cp = 0;
    for (size_t i = 0; i < byte_off; ++i) {
        if (((uint8_t)s[i] & 0xC0u) != 0x80u) {
            cp++;
        }
    }
    return cp;
}

static size_t utf8_cp_to_byte(const char* s, size_t len, int64_t cp_idx) {
    if (cp_idx <= 0) return 0;
    size_t cp = 0;
    size_t i = 0;
    while (i < len && (int64_t)cp < cp_idx) {
        uint8_t b = (uint8_t)s[i];
        size_t step = 1;
        if ((b & 0x80u) == 0u) step = 1;
        else if ((b & 0xE0u) == 0xC0u) step = 2;
        else if ((b & 0xF0u) == 0xE0u) step = 3;
        else if ((b & 0xF8u) == 0xF0u) step = 4;
        if (i + step > len) step = len - i;
        i += step;
        cp++;
    }
    return i;
}

static char* alloc_widget_text(JSContext* ctx, ttui_window_t* win, const QjsWidget* w, size_t* out_len) {
    size_t cap = (w->kind == TTUI_EDITOR)  ? (TTUI_EDITOR_MAX + 1u) :
                 (w->kind == TTUI_TEXTBOX) ? (TTUI_TEXTBOX_MAX + 1u) :
                                             (TTUI_TEXT_MAX + 1u);
    char* buf = (char*)js_malloc(ctx, cap);
    if (!buf) return NULL;
    int64_t len = ttui_get_text(win, w->id, buf, cap);
    if (len < 0) {
        js_free(ctx, buf);
        qjs_throw_oserror(ctx, len);
        return NULL;
    }
    size_t actual = (size_t)len;
    if (actual >= cap) actual = cap - 1u;
    buf[actual] = '\0';
    *out_len = actual;
    return buf;
}

/* ---- Rev 10 Widget methods (§7.31) ---------------------------------------- */

static JSValue js_widget_set_rect(JSContext* ctx, JSValueConst this_val,
                                  int argc, JSValueConst* argv) {
    QjsWidget* w = get_widget_obj(ctx, this_val);
    if (!w) return JS_EXCEPTION;
    ttui_window_t* win = require_widget_win(ctx, w);
    if (!win) return JS_EXCEPTION;
    if (argc < 4) return JS_ThrowTypeError(ctx, "set_rect erwartet (x, y, w, h)");
    int32_t x = 0, y = 0, rw = 0, rh = 0;
    if (JS_ToInt32(ctx, &x, argv[0]) < 0 || JS_ToInt32(ctx, &y, argv[1]) < 0 ||
        JS_ToInt32(ctx, &rw, argv[2]) < 0 || JS_ToInt32(ctx, &rh, argv[3]) < 0) {
        return JS_EXCEPTION;
    }
    int64_t rc = ttui_set_rect(win, w->id, x, y, rw, rh);
    if (rc < 0) return qjs_throw_oserror(ctx, rc);
    return JS_UNDEFINED;
}

static JSValue js_widget_set_anchor(JSContext* ctx, JSValueConst this_val,
                                    int argc, JSValueConst* argv) {
    QjsWidget* w = get_widget_obj(ctx, this_val);
    if (!w) return JS_EXCEPTION;
    ttui_window_t* win = require_widget_win(ctx, w);
    if (!win) return JS_EXCEPTION;
    if (argc < 1) return JS_ThrowTypeError(ctx, "fehlendes Argument anchors");
    int32_t anchors = 0;
    if (JS_ToInt32(ctx, &anchors, argv[0]) < 0) return JS_EXCEPTION;
    int64_t rc = ttui_set_anchor(win, w->id, (uint32_t)anchors);
    if (rc < 0) return qjs_throw_oserror(ctx, rc);
    return JS_UNDEFINED;
}

static JSValue js_widget_set_parent(JSContext* ctx, JSValueConst this_val,
                                    int argc, JSValueConst* argv) {
    QjsWidget* w = get_widget_obj(ctx, this_val);
    if (!w) return JS_EXCEPTION;
    ttui_window_t* win = require_widget_win(ctx, w);
    if (!win) return JS_EXCEPTION;
    if (argc < 1) return JS_ThrowTypeError(ctx, "fehlendes Argument parent");
    ttui_id_t pid = 0;
    if (!JS_IsNull(argv[0]) && !JS_IsUndefined(argv[0])) {
        if (JS_IsNumber(argv[0])) {
            int32_t n = 0;
            if (JS_ToInt32(ctx, &n, argv[0]) < 0) return JS_EXCEPTION;
            pid = (ttui_id_t)n;
        } else {
            QjsWidget* pw = get_widget_obj(ctx, argv[0]);
            if (!pw) return JS_EXCEPTION;
            pid = pw->id;
        }
    }
    int32_t page = 0;
    if (argc >= 2 && !JS_IsUndefined(argv[1])) {
        if (JS_ToInt32(ctx, &page, argv[1]) < 0) return JS_EXCEPTION;
    }
    int64_t rc = ttui_set_parent(win, w->id, pid, page);
    if (rc < 0) return qjs_throw_oserror(ctx, rc);
    return JS_UNDEFINED;
}

static JSValue js_widget_get_selection(JSContext* ctx, JSValueConst this_val,
                                       int argc, JSValueConst* argv) {
    (void)argc; (void)argv;
    QjsWidget* w = get_widget_obj(ctx, this_val);
    if (!w) return JS_EXCEPTION;
    ttui_window_t* win = require_widget_win(ctx, w);
    if (!win) return JS_EXCEPTION;
    size_t bs = 0, be = 0;
    int64_t rc = ttui_get_selection(win, w->id, &bs, &be);
    if (rc < 0) return qjs_throw_oserror(ctx, rc);
    size_t tlen = 0;
    char* buf = alloc_widget_text(ctx, win, w, &tlen);
    if (!buf) return JS_EXCEPTION;
    size_t cs = utf8_byte_to_cp(buf, tlen, bs);
    size_t ce = utf8_byte_to_cp(buf, tlen, be);
    js_free(ctx, buf);
    JSValue arr = JS_NewArray(ctx);
    if (JS_IsException(arr)) return JS_EXCEPTION;
    JS_SetPropertyUint32(ctx, arr, 0, JS_NewUint32(ctx, (uint32_t)cs));
    JS_SetPropertyUint32(ctx, arr, 1, JS_NewUint32(ctx, (uint32_t)ce));
    return arr;
}

static JSValue js_widget_set_selection(JSContext* ctx, JSValueConst this_val,
                                       int argc, JSValueConst* argv) {
    QjsWidget* w = get_widget_obj(ctx, this_val);
    if (!w) return JS_EXCEPTION;
    ttui_window_t* win = require_widget_win(ctx, w);
    if (!win) return JS_EXCEPTION;
    if (argc < 2) return JS_ThrowTypeError(ctx, "set_selection erwartet (start, end)");
    int64_t cs = 0, ce = 0;
    if (JS_ToInt64(ctx, &cs, argv[0]) < 0 || JS_ToInt64(ctx, &ce, argv[1]) < 0) {
        return JS_EXCEPTION;
    }
    if (w->kind != TTUI_INPUT && w->kind != TTUI_TEXTBOX && w->kind != TTUI_EDITOR) {
        return qjs_throw_oserror(ctx, TTOS_ERR_INVAL);
    }
    size_t tlen = 0;
    char* buf = alloc_widget_text(ctx, win, w, &tlen);
    if (!buf) return JS_EXCEPTION;
    size_t bs = utf8_cp_to_byte(buf, tlen, cs);
    size_t be = utf8_cp_to_byte(buf, tlen, ce);
    js_free(ctx, buf);
    int64_t rc = ttui_set_selection(win, w->id, bs, be);
    if (rc < 0) return qjs_throw_oserror(ctx, rc);
    return JS_UNDEFINED;
}

/* ---- List methods (§7.31) ------------------------------------------------- */

static JSValue js_widget_add_row(JSContext* ctx, JSValueConst this_val,
                                 int argc, JSValueConst* argv) {
    QjsWidget* w = get_widget_obj(ctx, this_val);
    if (!w) return JS_EXCEPTION;
    ttui_window_t* win = require_widget_win(ctx, w);
    if (!win) return JS_EXCEPTION;
    if (argc < 1) return JS_ThrowTypeError(ctx, "fehlendes Argument cells");
    if (JS_IsArray(ctx, argv[0]) <= 0) {
        return JS_ThrowTypeError(ctx, "cells muss ein Array sein");
    }
    int64_t data = 0;
    if (argc >= 2 && !JS_IsUndefined(argv[1])) {
        if (JS_ToInt64(ctx, &data, argv[1]) < 0) return JS_EXCEPTION;
    }
    JSValue len_v = JS_GetPropertyStr(ctx, argv[0], "length");
    uint32_t cnt = 0;
    if (JS_ToUint32(ctx, &cnt, len_v) < 0) {
        JS_FreeValue(ctx, len_v);
        return JS_EXCEPTION;
    }
    JS_FreeValue(ctx, len_v);
    if (cnt > TTUI_LIST_MAX_COLS) cnt = TTUI_LIST_MAX_COLS;

    const char* strs[TTUI_LIST_MAX_COLS];
    for (uint32_t i = 0; i < TTUI_LIST_MAX_COLS; ++i) strs[i] = "";
    const char* owned[TTUI_LIST_MAX_COLS];
    for (uint32_t i = 0; i < TTUI_LIST_MAX_COLS; ++i) owned[i] = NULL;

    for (uint32_t i = 0; i < cnt; ++i) {
        JSValue elem = JS_GetPropertyUint32(ctx, argv[0], i);
        if (JS_IsException(elem)) {
            for (uint32_t j = 0; j < i; ++j) if (owned[j]) JS_FreeCString(ctx, owned[j]);
            return JS_EXCEPTION;
        }
        const char* cs = JS_ToCString(ctx, elem);
        JS_FreeValue(ctx, elem);
        if (!cs) {
            for (uint32_t j = 0; j < i; ++j) if (owned[j]) JS_FreeCString(ctx, owned[j]);
            return JS_EXCEPTION;
        }
        owned[i] = cs;
        strs[i] = cs;
    }
    int64_t row = ttui_list_add_row(win, w->id, strs, data);
    for (uint32_t i = 0; i < cnt; ++i) {
        if (owned[i]) JS_FreeCString(ctx, owned[i]);
    }
    if (row < 0) return qjs_throw_oserror(ctx, row);
    return JS_NewInt64(ctx, row);
}

static JSValue js_widget_set_cell(JSContext* ctx, JSValueConst this_val,
                                  int argc, JSValueConst* argv) {
    QjsWidget* w = get_widget_obj(ctx, this_val);
    if (!w) return JS_EXCEPTION;
    ttui_window_t* win = require_widget_win(ctx, w);
    if (!win) return JS_EXCEPTION;
    if (argc < 3) return JS_ThrowTypeError(ctx, "set_cell erwartet (row, col, text)");
    int32_t row = 0, col = 0;
    if (JS_ToInt32(ctx, &row, argv[0]) < 0 || JS_ToInt32(ctx, &col, argv[1]) < 0) {
        return JS_EXCEPTION;
    }
    const char* text = JS_ToCString(ctx, argv[2]);
    if (!text) return JS_EXCEPTION;
    int64_t rc = ttui_list_set_cell(win, w->id, row, col, text);
    JS_FreeCString(ctx, text);
    if (rc < 0) return qjs_throw_oserror(ctx, rc);
    return JS_UNDEFINED;
}

static JSValue js_widget_get_cell(JSContext* ctx, JSValueConst this_val,
                                  int argc, JSValueConst* argv) {
    QjsWidget* w = get_widget_obj(ctx, this_val);
    if (!w) return JS_EXCEPTION;
    ttui_window_t* win = require_widget_win(ctx, w);
    if (!win) return JS_EXCEPTION;
    if (argc < 2) return JS_ThrowTypeError(ctx, "get_cell erwartet (row, col)");
    int32_t row = 0, col = 0;
    if (JS_ToInt32(ctx, &row, argv[0]) < 0 || JS_ToInt32(ctx, &col, argv[1]) < 0) {
        return JS_EXCEPTION;
    }
    char buf[TTUI_CELL_MAX + 1];
    int64_t len = ttui_list_get_cell(win, w->id, row, col, buf, sizeof(buf));
    if (len < 0) return qjs_throw_oserror(ctx, len);
    size_t actual = ((size_t)len < sizeof(buf)) ? (size_t)len : (sizeof(buf) - 1u);
    return JS_NewStringLen(ctx, buf, actual);
}

static JSValue js_widget_get_data(JSContext* ctx, JSValueConst this_val,
                                  int argc, JSValueConst* argv) {
    QjsWidget* w = get_widget_obj(ctx, this_val);
    if (!w) return JS_EXCEPTION;
    ttui_window_t* win = require_widget_win(ctx, w);
    if (!win) return JS_EXCEPTION;
    if (argc < 1) return JS_ThrowTypeError(ctx, "fehlendes Argument row");
    int32_t row = 0;
    if (JS_ToInt32(ctx, &row, argv[0]) < 0) return JS_EXCEPTION;
    int64_t out = 0;
    int64_t rc = ttui_list_get_data(win, w->id, row, &out);
    if (rc < 0) return qjs_throw_oserror(ctx, rc);
    return JS_NewInt64(ctx, out);
}

static JSValue js_widget_remove_row(JSContext* ctx, JSValueConst this_val,
                                    int argc, JSValueConst* argv) {
    QjsWidget* w = get_widget_obj(ctx, this_val);
    if (!w) return JS_EXCEPTION;
    ttui_window_t* win = require_widget_win(ctx, w);
    if (!win) return JS_EXCEPTION;
    if (argc < 1) return JS_ThrowTypeError(ctx, "fehlendes Argument row");
    int32_t row = 0;
    if (JS_ToInt32(ctx, &row, argv[0]) < 0) return JS_EXCEPTION;
    int64_t rc = ttui_list_remove_row(win, w->id, row);
    if (rc < 0) return qjs_throw_oserror(ctx, rc);
    return JS_UNDEFINED;
}

static JSValue js_widget_count(JSContext* ctx, JSValueConst this_val,
                               int argc, JSValueConst* argv) {
    (void)argc; (void)argv;
    QjsWidget* w = get_widget_obj(ctx, this_val);
    if (!w) return JS_EXCEPTION;
    ttui_window_t* win = require_widget_win(ctx, w);
    if (!win) return JS_EXCEPTION;
    int64_t c = ttui_list_count(win, w->id);
    if (c < 0) return qjs_throw_oserror(ctx, c);
    return JS_NewInt64(ctx, c);
}

static JSValue js_widget_selected(JSContext* ctx, JSValueConst this_val,
                                  int argc, JSValueConst* argv) {
    (void)argc; (void)argv;
    QjsWidget* w = get_widget_obj(ctx, this_val);
    if (!w) return JS_EXCEPTION;
    ttui_window_t* win = require_widget_win(ctx, w);
    if (!win) return JS_EXCEPTION;
    int64_t r = ttui_list_selected(win, w->id);
    if (r == TTOS_ERR_NOENT) return JS_NewInt32(ctx, -1);
    if (r < 0) return qjs_throw_oserror(ctx, r);
    return JS_NewInt64(ctx, r);
}

static JSValue js_widget_select(JSContext* ctx, JSValueConst this_val,
                                int argc, JSValueConst* argv) {
    QjsWidget* w = get_widget_obj(ctx, this_val);
    if (!w) return JS_EXCEPTION;
    ttui_window_t* win = require_widget_win(ctx, w);
    if (!win) return JS_EXCEPTION;
    if (argc < 1) return JS_ThrowTypeError(ctx, "fehlendes Argument row");
    int32_t row = -1;
    if (JS_ToInt32(ctx, &row, argv[0]) < 0) return JS_EXCEPTION;
    int64_t rc = ttui_list_select(win, w->id, row);
    if (rc < 0) return qjs_throw_oserror(ctx, rc);
    return JS_UNDEFINED;
}

static JSValue js_widget_sort(JSContext* ctx, JSValueConst this_val,
                              int argc, JSValueConst* argv) {
    QjsWidget* w = get_widget_obj(ctx, this_val);
    if (!w) return JS_EXCEPTION;
    ttui_window_t* win = require_widget_win(ctx, w);
    if (!win) return JS_EXCEPTION;
    if (argc < 1) return JS_ThrowTypeError(ctx, "fehlendes Argument col");
    int32_t col = 0;
    if (JS_ToInt32(ctx, &col, argv[0]) < 0) return JS_EXCEPTION;
    bool asc = true;
    if (argc >= 2 && !JS_IsUndefined(argv[1])) {
        asc = JS_ToBool(ctx, argv[1]) != 0;
    }
    int64_t rc = ttui_list_sort(win, w->id, col, asc);
    if (rc < 0) return qjs_throw_oserror(ctx, rc);
    return JS_UNDEFINED;
}

static JSValue js_widget_on_select(JSContext* ctx, JSValueConst this_val,
                                   int argc, JSValueConst* argv) {
    QjsWidget* w = get_widget_obj(ctx, this_val);
    if (!w) return JS_EXCEPTION;
    ttui_window_t* win = require_widget_win(ctx, w);
    if (!win) return JS_EXCEPTION;
    if (w->kind != TTUI_LIST) return qjs_throw_oserror(ctx, TTOS_ERR_INVAL);
    if (argc < 1) return JS_ThrowTypeError(ctx, "fehlendes Argument fn");
    JSValue cb = JS_UNDEFINED;
    if (arg_to_opt_callback(ctx, argv[0], &cb) < 0) return JS_EXCEPTION;
    JS_FreeValue(ctx, w->callback);
    w->callback = cb;
    return JS_UNDEFINED;
}

static JSValue js_widget_on_activate(JSContext* ctx, JSValueConst this_val,
                                     int argc, JSValueConst* argv) {
    QjsWidget* w = get_widget_obj(ctx, this_val);
    if (!w) return JS_EXCEPTION;
    ttui_window_t* win = require_widget_win(ctx, w);
    if (!win) return JS_EXCEPTION;
    if (w->kind != TTUI_LIST) return qjs_throw_oserror(ctx, TTOS_ERR_INVAL);
    if (argc < 1) return JS_ThrowTypeError(ctx, "fehlendes Argument fn");
    JSValue cb = JS_UNDEFINED;
    if (arg_to_opt_callback(ctx, argv[0], &cb) < 0) return JS_EXCEPTION;
    JS_FreeValue(ctx, w->callback2);
    w->callback2 = cb;
    return JS_UNDEFINED;
}

static JSValue js_widget_on_context(JSContext* ctx, JSValueConst this_val,
                                    int argc, JSValueConst* argv) {
    QjsWidget* w = get_widget_obj(ctx, this_val);
    if (!w) return JS_EXCEPTION;
    ttui_window_t* win = require_widget_win(ctx, w);
    if (!win) return JS_EXCEPTION;
    if (w->kind != TTUI_LIST) return qjs_throw_oserror(ctx, TTOS_ERR_INVAL);
    if (argc < 1) return JS_ThrowTypeError(ctx, "fehlendes Argument fn");
    JSValue cb = JS_UNDEFINED;
    if (arg_to_opt_callback(ctx, argv[0], &cb) < 0) return JS_EXCEPTION;
    int64_t rc = ttui_list_on_context(win, w->id, JS_IsUndefined(cb) ? NULL : cb_list_context, w);
    if (rc < 0) {
        JS_FreeValue(ctx, cb);
        return qjs_throw_oserror(ctx, rc);
    }
    JS_FreeValue(ctx, w->callback3);
    w->callback3 = cb;
    return JS_UNDEFINED;
}

/* ---- Scroll methods (§7.31) ----------------------------------------------- */

static JSValue js_widget_set_content(JSContext* ctx, JSValueConst this_val,
                                     int argc, JSValueConst* argv) {
    QjsWidget* w = get_widget_obj(ctx, this_val);
    if (!w) return JS_EXCEPTION;
    ttui_window_t* win = require_widget_win(ctx, w);
    if (!win) return JS_EXCEPTION;
    if (argc < 1) return JS_ThrowTypeError(ctx, "fehlendes Argument height");
    int32_t h = 0;
    if (JS_ToInt32(ctx, &h, argv[0]) < 0) return JS_EXCEPTION;
    int64_t rc = ttui_scroll_set_content(win, w->id, h);
    if (rc < 0) return qjs_throw_oserror(ctx, rc);
    return JS_UNDEFINED;
}

static JSValue js_widget_scroll_to(JSContext* ctx, JSValueConst this_val,
                                   int argc, JSValueConst* argv) {
    QjsWidget* w = get_widget_obj(ctx, this_val);
    if (!w) return JS_EXCEPTION;
    ttui_window_t* win = require_widget_win(ctx, w);
    if (!win) return JS_EXCEPTION;
    if (argc < 1) return JS_ThrowTypeError(ctx, "fehlendes Argument offset");
    int32_t off = 0;
    if (JS_ToInt32(ctx, &off, argv[0]) < 0) return JS_EXCEPTION;
    int64_t rc = ttui_scroll_to(win, w->id, off);
    if (rc < 0) return qjs_throw_oserror(ctx, rc);
    return JS_UNDEFINED;
}

/* ---- Editor methods (§7.31) ----------------------------------------------- */

static JSValue js_widget_insert(JSContext* ctx, JSValueConst this_val,
                                int argc, JSValueConst* argv) {
    QjsWidget* w = get_widget_obj(ctx, this_val);
    if (!w) return JS_EXCEPTION;
    ttui_window_t* win = require_widget_win(ctx, w);
    if (!win) return JS_EXCEPTION;
    if (argc < 1) return JS_ThrowTypeError(ctx, "fehlendes Argument text");
    size_t len = 0;
    const char* s = JS_ToCStringLen(ctx, &len, argv[0]);
    if (!s) return JS_EXCEPTION;
    int64_t rc = ttui_editor_insert(win, w->id, s, len);
    JS_FreeCString(ctx, s);
    if (rc < 0) return qjs_throw_oserror(ctx, rc);
    return JS_UNDEFINED;
}

static JSValue js_widget_cursor(JSContext* ctx, JSValueConst this_val,
                                int argc, JSValueConst* argv) {
    (void)argc; (void)argv;
    QjsWidget* w = get_widget_obj(ctx, this_val);
    if (!w) return JS_EXCEPTION;
    ttui_window_t* win = require_widget_win(ctx, w);
    if (!win) return JS_EXCEPTION;
    int32_t line = 0, col = 0;
    int64_t rc = ttui_editor_get_cursor(win, w->id, &line, &col);
    if (rc < 0) return qjs_throw_oserror(ctx, rc);
    JSValue arr = JS_NewArray(ctx);
    if (JS_IsException(arr)) return JS_EXCEPTION;
    JS_SetPropertyUint32(ctx, arr, 0, JS_NewInt32(ctx, line));
    JS_SetPropertyUint32(ctx, arr, 1, JS_NewInt32(ctx, col));
    return arr;
}

static JSValue js_widget_set_cursor(JSContext* ctx, JSValueConst this_val,
                                    int argc, JSValueConst* argv) {
    QjsWidget* w = get_widget_obj(ctx, this_val);
    if (!w) return JS_EXCEPTION;
    ttui_window_t* win = require_widget_win(ctx, w);
    if (!win) return JS_EXCEPTION;
    if (argc < 2) return JS_ThrowTypeError(ctx, "set_cursor erwartet (line, col)");
    int32_t line = 0, col = 0;
    if (JS_ToInt32(ctx, &line, argv[0]) < 0 || JS_ToInt32(ctx, &col, argv[1]) < 0) {
        return JS_EXCEPTION;
    }
    int64_t rc = ttui_editor_set_cursor(win, w->id, line, col);
    if (rc < 0) return qjs_throw_oserror(ctx, rc);
    return JS_UNDEFINED;
}

static JSValue js_widget_line_count(JSContext* ctx, JSValueConst this_val,
                                    int argc, JSValueConst* argv) {
    (void)argc; (void)argv;
    QjsWidget* w = get_widget_obj(ctx, this_val);
    if (!w) return JS_EXCEPTION;
    ttui_window_t* win = require_widget_win(ctx, w);
    if (!win) return JS_EXCEPTION;
    int64_t c = ttui_editor_line_count(win, w->id);
    if (c < 0) return qjs_throw_oserror(ctx, c);
    return JS_NewInt64(ctx, c);
}

static JSValue js_widget_set_language(JSContext* ctx, JSValueConst this_val,
                                      int argc, JSValueConst* argv) {
    QjsWidget* w = get_widget_obj(ctx, this_val);
    if (!w) return JS_EXCEPTION;
    ttui_window_t* win = require_widget_win(ctx, w);
    if (!win) return JS_EXCEPTION;
    if (argc < 1) return JS_ThrowTypeError(ctx, "fehlendes Argument lang");
    int32_t lang = 0;
    if (JS_ToInt32(ctx, &lang, argv[0]) < 0) return JS_EXCEPTION;
    int64_t rc = ttui_editor_set_language(win, w->id, (uint32_t)lang);
    if (rc < 0) return qjs_throw_oserror(ctx, rc);
    return JS_UNDEFINED;
}

static JSValue js_widget_set_flags(JSContext* ctx, JSValueConst this_val,
                                   int argc, JSValueConst* argv) {
    QjsWidget* w = get_widget_obj(ctx, this_val);
    if (!w) return JS_EXCEPTION;
    ttui_window_t* win = require_widget_win(ctx, w);
    if (!win) return JS_EXCEPTION;
    if (argc < 1) return JS_ThrowTypeError(ctx, "fehlendes Argument flags");
    int32_t flags = 0;
    if (JS_ToInt32(ctx, &flags, argv[0]) < 0) return JS_EXCEPTION;
    int64_t rc = ttui_editor_set_flags(win, w->id, (uint32_t)flags);
    if (rc < 0) return qjs_throw_oserror(ctx, rc);
    return JS_UNDEFINED;
}

static JSValue js_widget_modified(JSContext* ctx, JSValueConst this_val,
                                  int argc, JSValueConst* argv) {
    (void)argc; (void)argv;
    QjsWidget* w = get_widget_obj(ctx, this_val);
    if (!w) return JS_EXCEPTION;
    ttui_window_t* win = require_widget_win(ctx, w);
    if (!win) return JS_EXCEPTION;
    int64_t m = ttui_editor_modified(win, w->id);
    if (m < 0) return qjs_throw_oserror(ctx, m);
    return JS_NewBool(ctx, m != 0);
}

static JSValue js_widget_set_modified(JSContext* ctx, JSValueConst this_val,
                                      int argc, JSValueConst* argv) {
    QjsWidget* w = get_widget_obj(ctx, this_val);
    if (!w) return JS_EXCEPTION;
    ttui_window_t* win = require_widget_win(ctx, w);
    if (!win) return JS_EXCEPTION;
    if (argc < 1) return JS_ThrowTypeError(ctx, "fehlendes Argument modified");
    bool m = JS_ToBool(ctx, argv[0]) != 0;
    int64_t rc = ttui_editor_set_modified(win, w->id, m);
    if (rc < 0) return qjs_throw_oserror(ctx, rc);
    return JS_UNDEFINED;
}

static JSValue js_widget_scroll_to_end(JSContext* ctx, JSValueConst this_val,
                                       int argc, JSValueConst* argv) {
    (void)argc; (void)argv;
    QjsWidget* w = get_widget_obj(ctx, this_val);
    if (!w) return JS_EXCEPTION;
    ttui_window_t* win = require_widget_win(ctx, w);
    if (!win) return JS_EXCEPTION;
    int64_t rc = ttui_editor_scroll_to_end(win, w->id);
    if (rc < 0) return qjs_throw_oserror(ctx, rc);
    return JS_UNDEFINED;
}

static const JSCFunctionListEntry g_widget_proto_funcs[] = {
    JS_CFUNC_DEF("set_text",      1, js_widget_set_text),
    JS_CFUNC_DEF("get_text",      0, js_widget_get_text),
    JS_CFUNC_DEF("append",        1, js_widget_append),
    JS_CFUNC_DEF("clear",         0, js_widget_clear),
    JS_CFUNC_DEF("set_value",     1, js_widget_set_value),
    JS_CFUNC_DEF("get_value",     0, js_widget_get_value),
    JS_CFUNC_DEF("show",          0, js_widget_show),
    JS_CFUNC_DEF("hide",          0, js_widget_hide),
    JS_CFUNC_DEF("enable",        0, js_widget_enable),
    JS_CFUNC_DEF("disable",       0, js_widget_disable),
    JS_CFUNC_DEF("focus",         0, js_widget_focus),
    JS_CFUNC_DEF("copy",          0, js_widget_copy),
    JS_CFUNC_DEF("cut",           0, js_widget_cut),
    JS_CFUNC_DEF("paste",         0, js_widget_paste),
    /* Rev 10 (§7.31) */
    JS_CFUNC_DEF("set_rect",      4, js_widget_set_rect),
    JS_CFUNC_DEF("set_anchor",    1, js_widget_set_anchor),
    JS_CFUNC_DEF("set_parent",    2, js_widget_set_parent),
    JS_CFUNC_DEF("get_selection", 0, js_widget_get_selection),
    JS_CFUNC_DEF("set_selection", 2, js_widget_set_selection),
    JS_CFUNC_DEF("add_row",       2, js_widget_add_row),
    JS_CFUNC_DEF("set_cell",      3, js_widget_set_cell),
    JS_CFUNC_DEF("get_cell",      2, js_widget_get_cell),
    JS_CFUNC_DEF("get_data",      1, js_widget_get_data),
    JS_CFUNC_DEF("remove_row",    1, js_widget_remove_row),
    JS_CFUNC_DEF("count",         0, js_widget_count),
    JS_CFUNC_DEF("selected",      0, js_widget_selected),
    JS_CFUNC_DEF("select",        1, js_widget_select),
    JS_CFUNC_DEF("sort",          2, js_widget_sort),
    JS_CFUNC_DEF("on_select",     1, js_widget_on_select),
    JS_CFUNC_DEF("on_activate",   1, js_widget_on_activate),
    JS_CFUNC_DEF("on_context",    1, js_widget_on_context),
    JS_CFUNC_DEF("set_content",   1, js_widget_set_content),
    JS_CFUNC_DEF("scroll_to",     1, js_widget_scroll_to),
    JS_CFUNC_DEF("insert",        1, js_widget_insert),
    JS_CFUNC_DEF("cursor",        0, js_widget_cursor),
    JS_CFUNC_DEF("set_cursor",    2, js_widget_set_cursor),
    JS_CFUNC_DEF("line_count",    0, js_widget_line_count),
    JS_CFUNC_DEF("set_language",  1, js_widget_set_language),
    JS_CFUNC_DEF("set_flags",     1, js_widget_set_flags),
    JS_CFUNC_DEF("modified",      0, js_widget_modified),
    JS_CFUNC_DEF("set_modified",  1, js_widget_set_modified),
    JS_CFUNC_DEF("scroll_to_end", 0, js_widget_scroll_to_end),
};

/* ---- Canvas methods (extends Widget) -------------------------------------- */

static JSValue js_canvas_clear(JSContext* ctx, JSValueConst this_val,
                               int argc, JSValueConst* argv) {
    static const ArgSpec specs[] = {
        { "color", false, false },
    };
    QjsWidget* w = get_canvas_obj(ctx, this_val);
    if (!w) {
        return JS_EXCEPTION;
    }
    ttui_window_t* win = require_widget_win(ctx, w);
    if (!win) {
        return JS_EXCEPTION;
    }
    JSValue vals[countof(specs)];
    if (parse_args(ctx, argc, argv, specs, countof(specs), vals) < 0) {
        return JS_EXCEPTION;
    }
    uint32_t rgb = 0;
    int err = arg_to_color(ctx, vals[0], win, TTUI_COLOR_PANEL, &rgb);
    free_parsed_args(ctx, vals, countof(specs));
    if (err < 0) {
        return JS_EXCEPTION;
    }
    int64_t rc = ttui_canvas_clear(win, w->id, rgb);
    if (rc < 0) {
        return qjs_throw_oserror(ctx, rc);
    }
    return JS_UNDEFINED;
}

static JSValue js_canvas_pixel(JSContext* ctx, JSValueConst this_val,
                               int argc, JSValueConst* argv) {
    static const ArgSpec specs[] = {
        { "x",     true, false },
        { "y",     true, false },
        { "color", true, false },
    };
    QjsWidget* w = get_canvas_obj(ctx, this_val);
    if (!w) {
        return JS_EXCEPTION;
    }
    ttui_window_t* win = require_widget_win(ctx, w);
    if (!win) {
        return JS_EXCEPTION;
    }
    JSValue vals[countof(specs)];
    if (parse_args(ctx, argc, argv, specs, countof(specs), vals) < 0) {
        return JS_EXCEPTION;
    }
    int32_t  x = 0, y = 0;
    uint32_t rgb = 0;
    int err = JS_ToInt32(ctx, &x, vals[0]);
    if (err == 0) err = JS_ToInt32(ctx, &y, vals[1]);
    if (err == 0) err = arg_to_color(ctx, vals[2], win, TTUI_COLOR_FG, &rgb);
    free_parsed_args(ctx, vals, countof(specs));
    if (err < 0) {
        return JS_EXCEPTION;
    }
    int64_t rc = ttui_canvas_pixel(win, w->id, x, y, rgb);
    if (rc < 0) {
        return qjs_throw_oserror(ctx, rc);
    }
    return JS_UNDEFINED;
}

static JSValue js_canvas_rect(JSContext* ctx, JSValueConst this_val,
                              int argc, JSValueConst* argv) {
    static const ArgSpec specs[] = {
        { "x",     true, false },
        { "y",     true, false },
        { "w",     true, false },
        { "h",     true, false },
        { "color", true, false },
    };
    QjsWidget* w = get_canvas_obj(ctx, this_val);
    if (!w) {
        return JS_EXCEPTION;
    }
    ttui_window_t* win = require_widget_win(ctx, w);
    if (!win) {
        return JS_EXCEPTION;
    }
    JSValue vals[countof(specs)];
    if (parse_args(ctx, argc, argv, specs, countof(specs), vals) < 0) {
        return JS_EXCEPTION;
    }
    int32_t  x = 0, y = 0, rw = 0, rh = 0;
    uint32_t rgb = 0;
    int err = JS_ToInt32(ctx, &x, vals[0]);
    if (err == 0) err = JS_ToInt32(ctx, &y, vals[1]);
    if (err == 0) err = JS_ToInt32(ctx, &rw, vals[2]);
    if (err == 0) err = JS_ToInt32(ctx, &rh, vals[3]);
    if (err == 0) err = arg_to_color(ctx, vals[4], win, TTUI_COLOR_FG, &rgb);
    free_parsed_args(ctx, vals, countof(specs));
    if (err < 0) {
        return JS_EXCEPTION;
    }
    int64_t rc = ttui_canvas_rect(win, w->id, x, y, rw, rh, rgb);
    if (rc < 0) {
        return qjs_throw_oserror(ctx, rc);
    }
    return JS_UNDEFINED;
}

static JSValue js_canvas_line(JSContext* ctx, JSValueConst this_val,
                              int argc, JSValueConst* argv) {
    static const ArgSpec specs[] = {
        { "x0",    true, false },
        { "y0",    true, false },
        { "x1",    true, false },
        { "y1",    true, false },
        { "color", true, false },
    };
    QjsWidget* w = get_canvas_obj(ctx, this_val);
    if (!w) {
        return JS_EXCEPTION;
    }
    ttui_window_t* win = require_widget_win(ctx, w);
    if (!win) {
        return JS_EXCEPTION;
    }
    JSValue vals[countof(specs)];
    if (parse_args(ctx, argc, argv, specs, countof(specs), vals) < 0) {
        return JS_EXCEPTION;
    }
    int32_t  x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    uint32_t rgb = 0;
    int err = JS_ToInt32(ctx, &x0, vals[0]);
    if (err == 0) err = JS_ToInt32(ctx, &y0, vals[1]);
    if (err == 0) err = JS_ToInt32(ctx, &x1, vals[2]);
    if (err == 0) err = JS_ToInt32(ctx, &y1, vals[3]);
    if (err == 0) err = arg_to_color(ctx, vals[4], win, TTUI_COLOR_FG, &rgb);
    free_parsed_args(ctx, vals, countof(specs));
    if (err < 0) {
        return JS_EXCEPTION;
    }
    int64_t rc = ttui_canvas_line(win, w->id, x0, y0, x1, y1, rgb);
    if (rc < 0) {
        return qjs_throw_oserror(ctx, rc);
    }
    return JS_UNDEFINED;
}

static JSValue js_canvas_text(JSContext* ctx, JSValueConst this_val,
                              int argc, JSValueConst* argv) {
    static const ArgSpec specs[] = {
        { "x",     true,  false },
        { "y",     true,  false },
        { "s",     true,  true  },
        { "color", false, false },
    };
    QjsWidget* w = get_canvas_obj(ctx, this_val);
    if (!w) {
        return JS_EXCEPTION;
    }
    ttui_window_t* win = require_widget_win(ctx, w);
    if (!win) {
        return JS_EXCEPTION;
    }
    JSValue vals[countof(specs)];
    if (parse_args(ctx, argc, argv, specs, countof(specs), vals) < 0) {
        return JS_EXCEPTION;
    }
    int32_t     x = 0, y = 0;
    uint32_t    rgb = 0;
    const char* s = NULL;
    int err = JS_ToInt32(ctx, &x, vals[0]);
    if (err == 0) err = JS_ToInt32(ctx, &y, vals[1]);
    if (err == 0) err = arg_to_color(ctx, vals[3], win, TTUI_COLOR_FG, &rgb);
    if (err == 0) {
        s = JS_ToCString(ctx, vals[2]);
        if (!s) {
            err = -1;
        }
    }
    free_parsed_args(ctx, vals, countof(specs));
    if (err < 0) {
        if (s) JS_FreeCString(ctx, s);
        return JS_EXCEPTION;
    }
    int64_t rc = ttui_canvas_text(win, w->id, x, y, s, rgb);
    JS_FreeCString(ctx, s);
    if (rc < 0) {
        return qjs_throw_oserror(ctx, rc);
    }
    return JS_UNDEFINED;
}

static const JSCFunctionListEntry g_canvas_proto_funcs[] = {
    JS_CFUNC_DEF("clear", 1, js_canvas_clear),
    JS_CFUNC_DEF("pixel", 3, js_canvas_pixel),
    JS_CFUNC_DEF("rect",  5, js_canvas_rect),
    JS_CFUNC_DEF("line",  5, js_canvas_line),
    JS_CFUNC_DEF("text",  4, js_canvas_text),
};

/* ---- Window widget creation helper ---------------------------------------- */

static JSValue create_js_widget(JSContext* ctx, JSValueConst win_val, QjsWindow* pw,
                                JSClassID class_id, int kind, JSValue cb_owned,
                                QjsWidget** out_w) {
    JSValue proto = JS_GetClassProto(ctx, class_id);
    JSValue obj   = JS_NewObjectProtoClass(ctx, proto, class_id);
    JS_FreeValue(ctx, proto);
    if (JS_IsException(obj)) {
        JS_FreeValue(ctx, cb_owned);
        return JS_EXCEPTION;
    }
    QjsWidget* w = (QjsWidget*)js_mallocz(ctx, sizeof(QjsWidget));
    if (!w) {
        JS_FreeValue(ctx, cb_owned);
        JS_FreeValue(ctx, obj);
        return JS_EXCEPTION;
    }
    w->ctx        = ctx;
    w->window_val = JS_DupValue(ctx, win_val);
    w->parent     = pw;
    w->id         = 0;
    w->kind       = kind;
    w->callback   = cb_owned;
    w->callback2  = JS_UNDEFINED;
    w->callback3  = JS_UNDEFINED;
    JS_SetOpaque(obj, w);
    if (out_w) {
        *out_w = w;
    }
    return obj;
}

static int window_attach_widget(JSContext* ctx, QjsWindow* pw, JSValueConst widget_val) {
    QjsWidgetNode* node = (QjsWidgetNode*)js_malloc(ctx, sizeof(QjsWidgetNode));
    if (!node) {
        return -1;
    }
    node->widget_val = JS_DupValue(ctx, widget_val);
    node->next       = pw->widgets;
    pw->widgets      = node;
    return 0;
}

/* ---- Window methods ------------------------------------------------------- */

static JSValue js_win_add_label(JSContext* ctx, JSValueConst this_val,
                                int argc, JSValueConst* argv) {
    static const ArgSpec specs[] = {
        { "text", true,  true  },
        { "x",    false, false },
        { "y",    false, false },
    };
    QjsWindow*     pw  = NULL;
    ttui_window_t* win = require_window(ctx, this_val, &pw);
    if (!win) {
        return JS_EXCEPTION;
    }
    JSValue vals[countof(specs)];
    if (parse_args(ctx, argc, argv, specs, countof(specs), vals) < 0) {
        return JS_EXCEPTION;
    }
    int32_t     x = 0, y = 0;
    const char* text = JS_ToCString(ctx, vals[0]);
    int err = text ? 0 : -1;
    if (err == 0) err = arg_to_int32_default(ctx, vals[1], 0, &x);
    if (err == 0) err = arg_to_int32_default(ctx, vals[2], 0, &y);
    free_parsed_args(ctx, vals, countof(specs));
    if (err < 0) {
        if (text) JS_FreeCString(ctx, text);
        return JS_EXCEPTION;
    }

    ttui_id_t id = ttui_add_label(win, text, x, y);
    JS_FreeCString(ctx, text);
    if (id < 0) {
        return qjs_throw_oserror(ctx, id);
    }

    QjsWidget* w   = NULL;
    JSValue    obj = create_js_widget(ctx, this_val, pw, g_widget_class_id,
                                      TTUI_LABEL, JS_UNDEFINED, &w);
    if (JS_IsException(obj)) {
        return JS_EXCEPTION;
    }
    w->id = id;
    if (window_attach_widget(ctx, pw, obj) < 0) {
        JS_FreeValue(ctx, obj);
        return JS_EXCEPTION;
    }
    return obj;
}

static JSValue js_win_add_button(JSContext* ctx, JSValueConst this_val,
                                 int argc, JSValueConst* argv) {
    static const ArgSpec specs[] = {
        { "text",     true,  true  },
        { "x",        false, false },
        { "y",        false, false },
        { "on_click", false, false },
        { "width",    false, false },
    };
    QjsWindow*     pw  = NULL;
    ttui_window_t* win = require_window(ctx, this_val, &pw);
    if (!win) {
        return JS_EXCEPTION;
    }
    JSValue vals[countof(specs)];
    if (parse_args(ctx, argc, argv, specs, countof(specs), vals) < 0) {
        return JS_EXCEPTION;
    }
    int32_t     x = 0, y = 0, width = 0;
    JSValue     cb   = JS_UNDEFINED;
    const char* text = JS_ToCString(ctx, vals[0]);
    int err = text ? 0 : -1;
    if (err == 0) err = arg_to_int32_default(ctx, vals[1], 0, &x);
    if (err == 0) err = arg_to_int32_default(ctx, vals[2], 0, &y);
    if (err == 0) err = arg_to_opt_callback(ctx, vals[3], &cb);
    if (err == 0) err = arg_to_int32_default(ctx, vals[4], 0, &width);
    free_parsed_args(ctx, vals, countof(specs));
    if (err < 0) {
        if (text) JS_FreeCString(ctx, text);
        JS_FreeValue(ctx, cb);
        return JS_EXCEPTION;
    }

    QjsWidget* w   = NULL;
    JSValue    obj = create_js_widget(ctx, this_val, pw, g_widget_class_id,
                                      TTUI_BUTTON, cb, &w);
    if (JS_IsException(obj)) {
        JS_FreeCString(ctx, text);
        return JS_EXCEPTION;
    }

    ttui_id_t id = ttui_add_button(win, text, x, y, width,
                                   JS_IsUndefined(w->callback) ? NULL : cb_button_click, w);
    JS_FreeCString(ctx, text);
    if (id < 0) {
        JS_FreeValue(ctx, obj);
        return qjs_throw_oserror(ctx, id);
    }
    w->id = id;
    if (window_attach_widget(ctx, pw, obj) < 0) {
        JS_FreeValue(ctx, obj);
        return JS_EXCEPTION;
    }
    return obj;
}

static JSValue js_win_add_input(JSContext* ctx, JSValueConst this_val,
                                int argc, JSValueConst* argv) {
    static const ArgSpec specs[] = {
        { "placeholder", false, false },
        { "x",           false, false },
        { "y",           false, false },
        { "width",       false, false },
        { "on_submit",   false, false },
    };
    QjsWindow*     pw  = NULL;
    ttui_window_t* win = require_window(ctx, this_val, &pw);
    if (!win) {
        return JS_EXCEPTION;
    }
    JSValue vals[countof(specs)];
    if (parse_args(ctx, argc, argv, specs, countof(specs), vals) < 0) {
        return JS_EXCEPTION;
    }
    int32_t     x = 0, y = 0, width = 200;
    JSValue     cb = JS_UNDEFINED;
    const char* placeholder = NULL;
    bool        free_ph     = false;
    int         err         = 0;

    if (JS_IsUndefined(vals[0])) {
        placeholder = "";
    } else {
        placeholder = JS_ToCString(ctx, vals[0]);
        if (!placeholder) {
            err = -1;
        } else {
            free_ph = true;
        }
    }
    if (err == 0) err = arg_to_int32_default(ctx, vals[1], 0, &x);
    if (err == 0) err = arg_to_int32_default(ctx, vals[2], 0, &y);
    if (err == 0) err = arg_to_int32_default(ctx, vals[3], 200, &width);
    if (err == 0) err = arg_to_opt_callback(ctx, vals[4], &cb);
    free_parsed_args(ctx, vals, countof(specs));
    if (err < 0) {
        if (free_ph) JS_FreeCString(ctx, placeholder);
        JS_FreeValue(ctx, cb);
        return JS_EXCEPTION;
    }

    QjsWidget* w   = NULL;
    JSValue    obj = create_js_widget(ctx, this_val, pw, g_widget_class_id,
                                      TTUI_INPUT, cb, &w);
    if (JS_IsException(obj)) {
        if (free_ph) JS_FreeCString(ctx, placeholder);
        return JS_EXCEPTION;
    }

    ttui_id_t id = ttui_add_input(win, placeholder, x, y, width,
                                  JS_IsUndefined(w->callback) ? NULL : cb_input_submit, w);
    if (free_ph) {
        JS_FreeCString(ctx, placeholder);
    }
    if (id < 0) {
        JS_FreeValue(ctx, obj);
        return qjs_throw_oserror(ctx, id);
    }
    w->id = id;
    if (window_attach_widget(ctx, pw, obj) < 0) {
        JS_FreeValue(ctx, obj);
        return JS_EXCEPTION;
    }
    return obj;
}

static JSValue js_win_add_checkbox(JSContext* ctx, JSValueConst this_val,
                                   int argc, JSValueConst* argv) {
    static const ArgSpec specs[] = {
        { "text",      true,  true  },
        { "x",         false, false },
        { "y",         false, false },
        { "on_change", false, false },
    };
    QjsWindow*     pw  = NULL;
    ttui_window_t* win = require_window(ctx, this_val, &pw);
    if (!win) {
        return JS_EXCEPTION;
    }
    JSValue vals[countof(specs)];
    if (parse_args(ctx, argc, argv, specs, countof(specs), vals) < 0) {
        return JS_EXCEPTION;
    }
    int32_t     x = 0, y = 0;
    JSValue     cb   = JS_UNDEFINED;
    const char* text = JS_ToCString(ctx, vals[0]);
    int err = text ? 0 : -1;
    if (err == 0) err = arg_to_int32_default(ctx, vals[1], 0, &x);
    if (err == 0) err = arg_to_int32_default(ctx, vals[2], 0, &y);
    if (err == 0) err = arg_to_opt_callback(ctx, vals[3], &cb);
    free_parsed_args(ctx, vals, countof(specs));
    if (err < 0) {
        if (text) JS_FreeCString(ctx, text);
        JS_FreeValue(ctx, cb);
        return JS_EXCEPTION;
    }

    QjsWidget* w   = NULL;
    JSValue    obj = create_js_widget(ctx, this_val, pw, g_widget_class_id,
                                      TTUI_CHECKBOX, cb, &w);
    if (JS_IsException(obj)) {
        JS_FreeCString(ctx, text);
        return JS_EXCEPTION;
    }

    ttui_id_t id = ttui_add_checkbox(win, text, x, y,
                                     JS_IsUndefined(w->callback) ? NULL : cb_checkbox_change, w);
    JS_FreeCString(ctx, text);
    if (id < 0) {
        JS_FreeValue(ctx, obj);
        return qjs_throw_oserror(ctx, id);
    }
    w->id = id;
    if (window_attach_widget(ctx, pw, obj) < 0) {
        JS_FreeValue(ctx, obj);
        return JS_EXCEPTION;
    }
    return obj;
}

static JSValue js_win_add_textbox(JSContext* ctx, JSValueConst this_val,
                                  int argc, JSValueConst* argv) {
    static const ArgSpec specs[] = {
        { "x",      false, false },
        { "y",      false, false },
        { "width",  false, false },
        { "height", false, false },
    };
    QjsWindow*     pw  = NULL;
    ttui_window_t* win = require_window(ctx, this_val, &pw);
    if (!win) {
        return JS_EXCEPTION;
    }
    JSValue vals[countof(specs)];
    if (parse_args(ctx, argc, argv, specs, countof(specs), vals) < 0) {
        return JS_EXCEPTION;
    }
    int32_t x = 0, y = 0, width = 200, height = 100;
    int err = arg_to_int32_default(ctx, vals[0], 0, &x);
    if (err == 0) err = arg_to_int32_default(ctx, vals[1], 0, &y);
    if (err == 0) err = arg_to_int32_default(ctx, vals[2], 200, &width);
    if (err == 0) err = arg_to_int32_default(ctx, vals[3], 100, &height);
    free_parsed_args(ctx, vals, countof(specs));
    if (err < 0) {
        return JS_EXCEPTION;
    }

    ttui_id_t id = ttui_add_textbox(win, x, y, width, height);
    if (id < 0) {
        return qjs_throw_oserror(ctx, id);
    }

    QjsWidget* w   = NULL;
    JSValue    obj = create_js_widget(ctx, this_val, pw, g_widget_class_id,
                                      TTUI_TEXTBOX, JS_UNDEFINED, &w);
    if (JS_IsException(obj)) {
        return JS_EXCEPTION;
    }
    w->id = id;
    if (window_attach_widget(ctx, pw, obj) < 0) {
        JS_FreeValue(ctx, obj);
        return JS_EXCEPTION;
    }
    return obj;
}

static JSValue js_win_add_progress(JSContext* ctx, JSValueConst this_val,
                                   int argc, JSValueConst* argv) {
    static const ArgSpec specs[] = {
        { "x",     false, false },
        { "y",     false, false },
        { "width", false, false },
    };
    QjsWindow*     pw  = NULL;
    ttui_window_t* win = require_window(ctx, this_val, &pw);
    if (!win) {
        return JS_EXCEPTION;
    }
    JSValue vals[countof(specs)];
    if (parse_args(ctx, argc, argv, specs, countof(specs), vals) < 0) {
        return JS_EXCEPTION;
    }
    int32_t x = 0, y = 0, width = 200;
    int err = arg_to_int32_default(ctx, vals[0], 0, &x);
    if (err == 0) err = arg_to_int32_default(ctx, vals[1], 0, &y);
    if (err == 0) err = arg_to_int32_default(ctx, vals[2], 200, &width);
    free_parsed_args(ctx, vals, countof(specs));
    if (err < 0) {
        return JS_EXCEPTION;
    }

    ttui_id_t id = ttui_add_progress(win, x, y, width);
    if (id < 0) {
        return qjs_throw_oserror(ctx, id);
    }

    QjsWidget* w   = NULL;
    JSValue    obj = create_js_widget(ctx, this_val, pw, g_widget_class_id,
                                      TTUI_PROGRESS, JS_UNDEFINED, &w);
    if (JS_IsException(obj)) {
        return JS_EXCEPTION;
    }
    w->id = id;
    if (window_attach_widget(ctx, pw, obj) < 0) {
        JS_FreeValue(ctx, obj);
        return JS_EXCEPTION;
    }
    return obj;
}

static JSValue js_win_add_canvas(JSContext* ctx, JSValueConst this_val,
                                 int argc, JSValueConst* argv) {
    static const ArgSpec specs[] = {
        { "x",        false, false },
        { "y",        false, false },
        { "width",    false, false },
        { "height",   false, false },
        { "on_mouse", false, false },
    };
    QjsWindow*     pw  = NULL;
    ttui_window_t* win = require_window(ctx, this_val, &pw);
    if (!win) {
        return JS_EXCEPTION;
    }
    JSValue vals[countof(specs)];
    if (parse_args(ctx, argc, argv, specs, countof(specs), vals) < 0) {
        return JS_EXCEPTION;
    }
    int32_t x = 0, y = 0, width = 200, height = 100;
    JSValue cb = JS_UNDEFINED;
    int err = arg_to_int32_default(ctx, vals[0], 0, &x);
    if (err == 0) err = arg_to_int32_default(ctx, vals[1], 0, &y);
    if (err == 0) err = arg_to_int32_default(ctx, vals[2], 200, &width);
    if (err == 0) err = arg_to_int32_default(ctx, vals[3], 100, &height);
    if (err == 0) err = arg_to_opt_callback(ctx, vals[4], &cb);
    free_parsed_args(ctx, vals, countof(specs));
    if (err < 0) {
        JS_FreeValue(ctx, cb);
        return JS_EXCEPTION;
    }

    QjsWidget* w   = NULL;
    JSValue    obj = create_js_widget(ctx, this_val, pw, g_canvas_class_id,
                                      TTUI_CANVAS, cb, &w);
    if (JS_IsException(obj)) {
        return JS_EXCEPTION;
    }

    ttui_id_t id = ttui_add_canvas(win, x, y, width, height,
                                   JS_IsUndefined(w->callback) ? NULL : cb_canvas_mouse, w);
    if (id < 0) {
        JS_FreeValue(ctx, obj);
        return qjs_throw_oserror(ctx, id);
    }
    w->id = id;
    if (window_attach_widget(ctx, pw, obj) < 0) {
        JS_FreeValue(ctx, obj);
        return JS_EXCEPTION;
    }
    return obj;
}

static JSValue js_win_on_key(JSContext* ctx, JSValueConst this_val,
                             int argc, JSValueConst* argv) {
    QjsWindow*     pw  = NULL;
    ttui_window_t* win = require_window(ctx, this_val, &pw);
    if (!win) {
        return JS_EXCEPTION;
    }
    if (argc < 1) {
        return JS_ThrowTypeError(ctx, "fehlendes Argument cb");
    }
    JSValue new_cb = JS_UNDEFINED;
    if (!JS_IsNull(argv[0])) {
        if (!JS_IsFunction(ctx, argv[0])) {
            return JS_ThrowTypeError(ctx, "Callback muss eine Funktion oder null sein");
        }
        new_cb = JS_DupValue(ctx, argv[0]);
    }
    int64_t rc = ttui_on_key(win, JS_IsUndefined(new_cb) ? NULL : cb_window_key, pw);
    if (rc < 0) {
        JS_FreeValue(ctx, new_cb);
        return qjs_throw_oserror(ctx, rc);
    }
    JS_FreeValue(ctx, pw->on_key_cb);
    pw->on_key_cb = new_cb;
    return JS_UNDEFINED;
}

static JSValue js_win_on_close(JSContext* ctx, JSValueConst this_val,
                               int argc, JSValueConst* argv) {
    QjsWindow*     pw  = NULL;
    ttui_window_t* win = require_window(ctx, this_val, &pw);
    if (!win) {
        return JS_EXCEPTION;
    }
    if (argc < 1) {
        return JS_ThrowTypeError(ctx, "fehlendes Argument cb");
    }
    JSValue new_cb = JS_UNDEFINED;
    if (!JS_IsNull(argv[0])) {
        if (!JS_IsFunction(ctx, argv[0])) {
            return JS_ThrowTypeError(ctx, "Callback muss eine Funktion oder null sein");
        }
        new_cb = JS_DupValue(ctx, argv[0]);
    }
    int64_t rc = ttui_on_close(win, JS_IsUndefined(new_cb) ? NULL : cb_window_close, pw);
    if (rc < 0) {
        JS_FreeValue(ctx, new_cb);
        return qjs_throw_oserror(ctx, rc);
    }
    JS_FreeValue(ctx, pw->on_close_cb);
    pw->on_close_cb = new_cb;
    return JS_UNDEFINED;
}

/* ---- Rev 10 Window methods (§7.31) ---------------------------------------- */

static int read_str_array(JSContext* ctx, JSValueConst arr, int32_t max_items,
                          const char** out_strs, int32_t* out_count) {
    if (JS_IsArray(ctx, arr) <= 0) {
        JS_ThrowTypeError(ctx, "Array erwartet");
        return -1;
    }
    JSValue len_v = JS_GetPropertyStr(ctx, arr, "length");
    uint32_t cnt = 0;
    if (JS_ToUint32(ctx, &cnt, len_v) < 0) {
        JS_FreeValue(ctx, len_v);
        return -1;
    }
    JS_FreeValue(ctx, len_v);
    if ((int32_t)cnt > max_items) {
        qjs_throw_oserror(ctx, TTOS_ERR_INVAL);
        return -1;
    }
    for (uint32_t i = 0; i < cnt; ++i) {
        JSValue elem = JS_GetPropertyUint32(ctx, arr, i);
        if (JS_IsException(elem)) {
            for (uint32_t j = 0; j < i; ++j) JS_FreeCString(ctx, out_strs[j]);
            return -1;
        }
        const char* s = JS_ToCString(ctx, elem);
        JS_FreeValue(ctx, elem);
        if (!s) {
            for (uint32_t j = 0; j < i; ++j) JS_FreeCString(ctx, out_strs[j]);
            return -1;
        }
        out_strs[i] = s;
    }
    *out_count = (int32_t)cnt;
    return 0;
}

static void free_str_array(JSContext* ctx, const char** strs, int32_t count) {
    for (int32_t i = 0; i < count; ++i) {
        JS_FreeCString(ctx, strs[i]);
    }
}

static JSValue js_win_on_resize(JSContext* ctx, JSValueConst this_val,
                                int argc, JSValueConst* argv) {
    QjsWindow*     pw  = NULL;
    ttui_window_t* win = require_window(ctx, this_val, &pw);
    if (!win) return JS_EXCEPTION;
    if (argc < 1) return JS_ThrowTypeError(ctx, "fehlendes Argument cb");
    JSValue new_cb = JS_UNDEFINED;
    if (arg_to_opt_callback(ctx, argv[0], &new_cb) < 0) return JS_EXCEPTION;
    int64_t rc = ttui_on_resize(win, JS_IsUndefined(new_cb) ? NULL : cb_window_resize, pw);
    if (rc < 0) {
        JS_FreeValue(ctx, new_cb);
        return qjs_throw_oserror(ctx, rc);
    }
    JS_FreeValue(ctx, pw->on_resize_cb);
    pw->on_resize_cb = new_cb;
    return JS_UNDEFINED;
}

static JSValue js_win_add_list(JSContext* ctx, JSValueConst this_val,
                               int argc, JSValueConst* argv) {
    QjsWindow*     pw  = NULL;
    ttui_window_t* win = require_window(ctx, this_val, &pw);
    if (!win) return JS_EXCEPTION;
    if (argc < 4) return JS_ThrowTypeError(ctx, "add_list erwartet (x, y, w, h, columns?)");
    int32_t x = 0, y = 0, wpx = 0, hpx = 0;
    if (JS_ToInt32(ctx, &x, argv[0]) < 0 || JS_ToInt32(ctx, &y, argv[1]) < 0 ||
        JS_ToInt32(ctx, &wpx, argv[2]) < 0 || JS_ToInt32(ctx, &hpx, argv[3]) < 0) {
        return JS_EXCEPTION;
    }

    QjsWidget* w = NULL;
    JSValue obj = create_js_widget(ctx, this_val, pw, g_widget_class_id,
                                   TTUI_LIST, JS_UNDEFINED, &w);
    if (JS_IsException(obj)) return JS_EXCEPTION;

    ttui_id_t id = ttui_add_list(win, x, y, wpx, hpx, cb_list_select, cb_list_activate, w);
    if (id < 0) {
        JS_FreeValue(ctx, obj);
        return qjs_throw_oserror(ctx, id);
    }
    w->id = id;

    if (argc >= 5 && !JS_IsUndefined(argv[4]) && !JS_IsNull(argv[4])) {
        if (JS_IsArray(ctx, argv[4]) <= 0) {
            JS_FreeValue(ctx, obj);
            return JS_ThrowTypeError(ctx, "columns muss ein Array sein");
        }
        JSValue len_v = JS_GetPropertyStr(ctx, argv[4], "length");
        uint32_t cnt = 0;
        if (JS_ToUint32(ctx, &cnt, len_v) < 0) {
            JS_FreeValue(ctx, len_v);
            JS_FreeValue(ctx, obj);
            return JS_EXCEPTION;
        }
        JS_FreeValue(ctx, len_v);
        if (cnt > TTUI_LIST_MAX_COLS) {
            JS_FreeValue(ctx, obj);
            return qjs_throw_oserror(ctx, TTOS_ERR_INVAL);
        }
        if (cnt > 0) {
            const char* titles[TTUI_LIST_MAX_COLS];
            int32_t     widths[TTUI_LIST_MAX_COLS];
            for (uint32_t i = 0; i < cnt; ++i) {
                JSValue pair = JS_GetPropertyUint32(ctx, argv[4], i);
                if (JS_IsException(pair) || JS_IsArray(ctx, pair) <= 0) {
                    JS_FreeValue(ctx, pair);
                    for (uint32_t j = 0; j < i; ++j) JS_FreeCString(ctx, titles[j]);
                    JS_FreeValue(ctx, obj);
                    return JS_ThrowTypeError(ctx, "Spalte muss [titel, breite] sein");
                }
                JSValue tv = JS_GetPropertyUint32(ctx, pair, 0);
                JSValue wv = JS_GetPropertyUint32(ctx, pair, 1);
                JS_FreeValue(ctx, pair);
                const char* ts = JS_ToCString(ctx, tv);
                int32_t cw = 0;
                int werr = JS_ToInt32(ctx, &cw, wv);
                JS_FreeValue(ctx, tv);
                JS_FreeValue(ctx, wv);
                if (!ts || werr < 0) {
                    if (ts) JS_FreeCString(ctx, ts);
                    for (uint32_t j = 0; j < i; ++j) JS_FreeCString(ctx, titles[j]);
                    JS_FreeValue(ctx, obj);
                    return JS_EXCEPTION;
                }
                titles[i] = ts;
                widths[i] = cw;
            }
            int64_t rc = ttui_list_set_columns(win, id, titles, widths, (int32_t)cnt);
            for (uint32_t i = 0; i < cnt; ++i) JS_FreeCString(ctx, titles[i]);
            if (rc < 0) {
                JS_FreeValue(ctx, obj);
                return qjs_throw_oserror(ctx, rc);
            }
        }
    }

    if (window_attach_widget(ctx, pw, obj) < 0) {
        JS_FreeValue(ctx, obj);
        return JS_EXCEPTION;
    }
    return obj;
}

static JSValue js_win_add_tabs(JSContext* ctx, JSValueConst this_val,
                               int argc, JSValueConst* argv) {
    QjsWindow*     pw  = NULL;
    ttui_window_t* win = require_window(ctx, this_val, &pw);
    if (!win) return JS_EXCEPTION;
    if (argc < 5) return JS_ThrowTypeError(ctx, "add_tabs erwartet (x, y, w, h, labels, on_change?)");
    int32_t x = 0, y = 0, wpx = 0, hpx = 0;
    if (JS_ToInt32(ctx, &x, argv[0]) < 0 || JS_ToInt32(ctx, &y, argv[1]) < 0 ||
        JS_ToInt32(ctx, &wpx, argv[2]) < 0 || JS_ToInt32(ctx, &hpx, argv[3]) < 0) {
        return JS_EXCEPTION;
    }
    const char* labels[TTUI_TABS_MAX];
    int32_t count = 0;
    if (read_str_array(ctx, argv[4], TTUI_TABS_MAX, labels, &count) < 0) {
        return JS_EXCEPTION;
    }
    JSValue cb = JS_UNDEFINED;
    if (argc >= 6 && arg_to_opt_callback(ctx, argv[5], &cb) < 0) {
        free_str_array(ctx, labels, count);
        return JS_EXCEPTION;
    }

    QjsWidget* w = NULL;
    JSValue obj = create_js_widget(ctx, this_val, pw, g_widget_class_id,
                                   TTUI_TABS, cb, &w);
    if (JS_IsException(obj)) {
        free_str_array(ctx, labels, count);
        return JS_EXCEPTION;
    }
    ttui_id_t id = ttui_add_tabs(win, x, y, wpx, hpx, labels, count,
                                 JS_IsUndefined(w->callback) ? NULL : cb_tabs_change, w);
    free_str_array(ctx, labels, count);
    if (id < 0) {
        JS_FreeValue(ctx, obj);
        return qjs_throw_oserror(ctx, id);
    }
    w->id = id;
    if (window_attach_widget(ctx, pw, obj) < 0) {
        JS_FreeValue(ctx, obj);
        return JS_EXCEPTION;
    }
    return obj;
}

static JSValue js_win_add_scroll(JSContext* ctx, JSValueConst this_val,
                                 int argc, JSValueConst* argv) {
    QjsWindow*     pw  = NULL;
    ttui_window_t* win = require_window(ctx, this_val, &pw);
    if (!win) return JS_EXCEPTION;
    if (argc < 4) return JS_ThrowTypeError(ctx, "add_scroll erwartet (x, y, w, h)");
    int32_t x = 0, y = 0, wpx = 0, hpx = 0;
    if (JS_ToInt32(ctx, &x, argv[0]) < 0 || JS_ToInt32(ctx, &y, argv[1]) < 0 ||
        JS_ToInt32(ctx, &wpx, argv[2]) < 0 || JS_ToInt32(ctx, &hpx, argv[3]) < 0) {
        return JS_EXCEPTION;
    }
    ttui_id_t id = ttui_add_scroll(win, x, y, wpx, hpx);
    if (id < 0) return qjs_throw_oserror(ctx, id);
    QjsWidget* w = NULL;
    JSValue obj = create_js_widget(ctx, this_val, pw, g_widget_class_id,
                                   TTUI_SCROLL, JS_UNDEFINED, &w);
    if (JS_IsException(obj)) return JS_EXCEPTION;
    w->id = id;
    if (window_attach_widget(ctx, pw, obj) < 0) {
        JS_FreeValue(ctx, obj);
        return JS_EXCEPTION;
    }
    return obj;
}

static JSValue js_win_add_menu_button(JSContext* ctx, JSValueConst this_val,
                                      int argc, JSValueConst* argv) {
    QjsWindow*     pw  = NULL;
    ttui_window_t* win = require_window(ctx, this_val, &pw);
    if (!win) return JS_EXCEPTION;
    if (argc < 6) return JS_ThrowTypeError(ctx, "add_menu_button erwartet (text, x, y, w, items, on_pick)");
    const char* text = JS_ToCString(ctx, argv[0]);
    if (!text) return JS_EXCEPTION;
    int32_t x = 0, y = 0, wpx = 0;
    if (JS_ToInt32(ctx, &x, argv[1]) < 0 || JS_ToInt32(ctx, &y, argv[2]) < 0 ||
        JS_ToInt32(ctx, &wpx, argv[3]) < 0) {
        JS_FreeCString(ctx, text);
        return JS_EXCEPTION;
    }
    const char* items[TTUI_MENU_MAX_ITEMS];
    int32_t count = 0;
    if (read_str_array(ctx, argv[4], TTUI_MENU_MAX_ITEMS, items, &count) < 0) {
        JS_FreeCString(ctx, text);
        return JS_EXCEPTION;
    }
    JSValue cb = JS_UNDEFINED;
    if (arg_to_opt_callback(ctx, argv[5], &cb) < 0) {
        free_str_array(ctx, items, count);
        JS_FreeCString(ctx, text);
        return JS_EXCEPTION;
    }
    QjsWidget* w = NULL;
    JSValue obj = create_js_widget(ctx, this_val, pw, g_widget_class_id,
                                   TTUI_MENU_BUTTON, cb, &w);
    if (JS_IsException(obj)) {
        free_str_array(ctx, items, count);
        JS_FreeCString(ctx, text);
        return JS_EXCEPTION;
    }
    ttui_id_t id = ttui_add_menu_button(win, text, x, y, wpx, items, count,
                                        JS_IsUndefined(w->callback) ? NULL : cb_menu_btn_pick, w);
    free_str_array(ctx, items, count);
    JS_FreeCString(ctx, text);
    if (id < 0) {
        JS_FreeValue(ctx, obj);
        return qjs_throw_oserror(ctx, id);
    }
    w->id = id;
    if (window_attach_widget(ctx, pw, obj) < 0) {
        JS_FreeValue(ctx, obj);
        return JS_EXCEPTION;
    }
    return obj;
}

static JSValue js_win_add_editor(JSContext* ctx, JSValueConst this_val,
                                 int argc, JSValueConst* argv) {
    QjsWindow*     pw  = NULL;
    ttui_window_t* win = require_window(ctx, this_val, &pw);
    if (!win) return JS_EXCEPTION;
    if (argc < 4) return JS_ThrowTypeError(ctx, "add_editor erwartet (x, y, w, h, flags?, on_change?)");
    int32_t x = 0, y = 0, wpx = 0, hpx = 0, flags = 0;
    if (JS_ToInt32(ctx, &x, argv[0]) < 0 || JS_ToInt32(ctx, &y, argv[1]) < 0 ||
        JS_ToInt32(ctx, &wpx, argv[2]) < 0 || JS_ToInt32(ctx, &hpx, argv[3]) < 0) {
        return JS_EXCEPTION;
    }
    if (argc >= 5 && !JS_IsUndefined(argv[4])) {
        if (JS_ToInt32(ctx, &flags, argv[4]) < 0) return JS_EXCEPTION;
    }
    JSValue cb = JS_UNDEFINED;
    if (argc >= 6 && arg_to_opt_callback(ctx, argv[5], &cb) < 0) {
        return JS_EXCEPTION;
    }
    QjsWidget* w = NULL;
    JSValue obj = create_js_widget(ctx, this_val, pw, g_widget_class_id,
                                   TTUI_EDITOR, cb, &w);
    if (JS_IsException(obj)) return JS_EXCEPTION;

    ttui_id_t id = ttui_add_editor(win, x, y, wpx, hpx, (uint32_t)flags,
                                   JS_IsUndefined(w->callback) ? NULL : cb_editor_change, w);
    if (id < 0) {
        JS_FreeValue(ctx, obj);
        return qjs_throw_oserror(ctx, id);
    }
    w->id = id;
    if (window_attach_widget(ctx, pw, obj) < 0) {
        JS_FreeValue(ctx, obj);
        return JS_EXCEPTION;
    }
    return obj;
}

static JSValue js_win_popup_menu(JSContext* ctx, JSValueConst this_val,
                                 int argc, JSValueConst* argv) {
    QjsWindow*     pw  = NULL;
    ttui_window_t* win = require_window(ctx, this_val, &pw);
    if (!win) return JS_EXCEPTION;
    if (argc < 4) return JS_ThrowTypeError(ctx, "popup_menu erwartet (x, y, items, on_pick)");
    int32_t x = 0, y = 0;
    if (JS_ToInt32(ctx, &x, argv[0]) < 0 || JS_ToInt32(ctx, &y, argv[1]) < 0) {
        return JS_EXCEPTION;
    }
    const char* items[TTUI_MENU_MAX_ITEMS];
    int32_t count = 0;
    if (read_str_array(ctx, argv[2], TTUI_MENU_MAX_ITEMS, items, &count) < 0) {
        return JS_EXCEPTION;
    }
    JSValue cb = JS_UNDEFINED;
    if (arg_to_opt_callback(ctx, argv[3], &cb) < 0) {
        free_str_array(ctx, items, count);
        return JS_EXCEPTION;
    }
    QjsOneShotCb* oc = oneshot_alloc(ctx, pw, cb);
    if (!oc) {
        free_str_array(ctx, items, count);
        return JS_EXCEPTION;
    }
    int64_t rc = ttui_popup_menu(win, x, y, items, count, cb_oneshot_menu, oc);
    free_str_array(ctx, items, count);
    if (rc < 0) {
        oneshot_unlink(oc);
        JS_FreeValue(ctx, oc->cb);
        js_free(ctx, oc);
        return qjs_throw_oserror(ctx, rc);
    }
    return JS_UNDEFINED;
}

static JSValue js_win_file_dialog(JSContext* ctx, JSValueConst this_val,
                                  int argc, JSValueConst* argv) {
    QjsWindow*     pw  = NULL;
    ttui_window_t* win = require_window(ctx, this_val, &pw);
    if (!win) return JS_EXCEPTION;
    if (argc < 5) return JS_ThrowTypeError(ctx, "file_dialog erwartet (mode, title, start_dir, extensions, on_done)");
    int32_t mode = 0;
    if (JS_ToInt32(ctx, &mode, argv[0]) < 0) return JS_EXCEPTION;
    const char* title = JS_IsNull(argv[1]) || JS_IsUndefined(argv[1]) ? NULL : JS_ToCString(ctx, argv[1]);
    if (!title && !JS_IsNull(argv[1]) && !JS_IsUndefined(argv[1])) return JS_EXCEPTION;
    const char* start_dir = JS_IsNull(argv[2]) || JS_IsUndefined(argv[2]) ? NULL : JS_ToCString(ctx, argv[2]);
    if (!start_dir && !JS_IsNull(argv[2]) && !JS_IsUndefined(argv[2])) {
        if (title) JS_FreeCString(ctx, title);
        return JS_EXCEPTION;
    }
    const char* exts = JS_IsNull(argv[3]) || JS_IsUndefined(argv[3]) ? NULL : JS_ToCString(ctx, argv[3]);
    if (!exts && !JS_IsNull(argv[3]) && !JS_IsUndefined(argv[3])) {
        if (title) JS_FreeCString(ctx, title);
        if (start_dir) JS_FreeCString(ctx, start_dir);
        return JS_EXCEPTION;
    }
    JSValue cb = JS_UNDEFINED;
    if (arg_to_opt_callback(ctx, argv[4], &cb) < 0) {
        if (title) JS_FreeCString(ctx, title);
        if (start_dir) JS_FreeCString(ctx, start_dir);
        if (exts) JS_FreeCString(ctx, exts);
        return JS_EXCEPTION;
    }
    QjsOneShotCb* oc = oneshot_alloc(ctx, pw, cb);
    if (!oc) {
        if (title) JS_FreeCString(ctx, title);
        if (start_dir) JS_FreeCString(ctx, start_dir);
        if (exts) JS_FreeCString(ctx, exts);
        return JS_EXCEPTION;
    }
    int64_t rc = ttui_file_dialog(win, (int)mode, title, start_dir, exts, cb_oneshot_text, oc);
    if (title) JS_FreeCString(ctx, title);
    if (start_dir) JS_FreeCString(ctx, start_dir);
    if (exts) JS_FreeCString(ctx, exts);
    if (rc < 0) {
        oneshot_unlink(oc);
        JS_FreeValue(ctx, oc->cb);
        js_free(ctx, oc);
        return qjs_throw_oserror(ctx, rc);
    }
    return JS_UNDEFINED;
}

static JSValue js_win_confirm(JSContext* ctx, JSValueConst this_val,
                              int argc, JSValueConst* argv) {
    QjsWindow*     pw  = NULL;
    ttui_window_t* win = require_window(ctx, this_val, &pw);
    if (!win) return JS_EXCEPTION;
    if (argc < 4) return JS_ThrowTypeError(ctx, "confirm erwartet (title, text, buttons, on_done)");
    const char* title = JS_IsNull(argv[0]) || JS_IsUndefined(argv[0]) ? NULL : JS_ToCString(ctx, argv[0]);
    if (!title && !JS_IsNull(argv[0]) && !JS_IsUndefined(argv[0])) return JS_EXCEPTION;
    const char* text = JS_IsNull(argv[1]) || JS_IsUndefined(argv[1]) ? NULL : JS_ToCString(ctx, argv[1]);
    if (!text && !JS_IsNull(argv[1]) && !JS_IsUndefined(argv[1])) {
        if (title) JS_FreeCString(ctx, title);
        return JS_EXCEPTION;
    }
    const char* buttons[3];
    int32_t count = 0;
    if (read_str_array(ctx, argv[2], 3, buttons, &count) < 0) {
        if (title) JS_FreeCString(ctx, title);
        if (text) JS_FreeCString(ctx, text);
        return JS_EXCEPTION;
    }
    JSValue cb = JS_UNDEFINED;
    if (arg_to_opt_callback(ctx, argv[3], &cb) < 0) {
        free_str_array(ctx, buttons, count);
        if (title) JS_FreeCString(ctx, title);
        if (text) JS_FreeCString(ctx, text);
        return JS_EXCEPTION;
    }
    QjsOneShotCb* oc = oneshot_alloc(ctx, pw, cb);
    if (!oc) {
        free_str_array(ctx, buttons, count);
        if (title) JS_FreeCString(ctx, title);
        if (text) JS_FreeCString(ctx, text);
        return JS_EXCEPTION;
    }
    int64_t rc = ttui_confirm(win, title, text, buttons, count, cb_oneshot_choice, oc);
    free_str_array(ctx, buttons, count);
    if (title) JS_FreeCString(ctx, title);
    if (text) JS_FreeCString(ctx, text);
    if (rc < 0) {
        oneshot_unlink(oc);
        JS_FreeValue(ctx, oc->cb);
        js_free(ctx, oc);
        return qjs_throw_oserror(ctx, rc);
    }
    return JS_UNDEFINED;
}

static JSValue js_win_input_dialog(JSContext* ctx, JSValueConst this_val,
                                   int argc, JSValueConst* argv) {
    QjsWindow*     pw  = NULL;
    ttui_window_t* win = require_window(ctx, this_val, &pw);
    if (!win) return JS_EXCEPTION;
    if (argc < 4) return JS_ThrowTypeError(ctx, "input_dialog erwartet (title, label, initial, on_done)");
    const char* title = JS_IsNull(argv[0]) || JS_IsUndefined(argv[0]) ? NULL : JS_ToCString(ctx, argv[0]);
    if (!title && !JS_IsNull(argv[0]) && !JS_IsUndefined(argv[0])) return JS_EXCEPTION;
    const char* label = JS_IsNull(argv[1]) || JS_IsUndefined(argv[1]) ? NULL : JS_ToCString(ctx, argv[1]);
    if (!label && !JS_IsNull(argv[1]) && !JS_IsUndefined(argv[1])) {
        if (title) JS_FreeCString(ctx, title);
        return JS_EXCEPTION;
    }
    const char* initial = JS_IsNull(argv[2]) || JS_IsUndefined(argv[2]) ? NULL : JS_ToCString(ctx, argv[2]);
    if (!initial && !JS_IsNull(argv[2]) && !JS_IsUndefined(argv[2])) {
        if (title) JS_FreeCString(ctx, title);
        if (label) JS_FreeCString(ctx, label);
        return JS_EXCEPTION;
    }
    JSValue cb = JS_UNDEFINED;
    if (arg_to_opt_callback(ctx, argv[3], &cb) < 0) {
        if (title) JS_FreeCString(ctx, title);
        if (label) JS_FreeCString(ctx, label);
        if (initial) JS_FreeCString(ctx, initial);
        return JS_EXCEPTION;
    }
    QjsOneShotCb* oc = oneshot_alloc(ctx, pw, cb);
    if (!oc) {
        if (title) JS_FreeCString(ctx, title);
        if (label) JS_FreeCString(ctx, label);
        if (initial) JS_FreeCString(ctx, initial);
        return JS_EXCEPTION;
    }
    int64_t rc = ttui_input_dialog(win, title, label, initial, cb_oneshot_text, oc);
    if (title) JS_FreeCString(ctx, title);
    if (label) JS_FreeCString(ctx, label);
    if (initial) JS_FreeCString(ctx, initial);
    if (rc < 0) {
        oneshot_unlink(oc);
        JS_FreeValue(ctx, oc->cb);
        js_free(ctx, oc);
        return qjs_throw_oserror(ctx, rc);
    }
    return JS_UNDEFINED;
}

static JSValue js_win_every(JSContext* ctx, JSValueConst this_val,
                            int argc, JSValueConst* argv) {
    QjsWindow*     pw  = NULL;
    ttui_window_t* win = require_window(ctx, this_val, &pw);
    if (!win) {
        return JS_EXCEPTION;
    }
    if (argc < 2) {
        return JS_ThrowTypeError(ctx, "every erwartet (ms, callback)");
    }
    int32_t ms = 0;
    if (JS_ToInt32(ctx, &ms, argv[0]) < 0) {
        return JS_EXCEPTION;
    }
    if (!JS_IsFunction(ctx, argv[1])) {
        return JS_ThrowTypeError(ctx, "Callback muss eine Funktion sein");
    }
    if (ms < 10) {
        return qjs_throw_oserror(ctx, TTOS_ERR_INVAL);
    }

    QjsTimerEntry* pt = (QjsTimerEntry*)js_mallocz(ctx, sizeof(QjsTimerEntry));
    if (!pt) {
        return JS_EXCEPTION;
    }
    pt->win_obj  = pw;
    pt->callback = JS_DupValue(ctx, argv[1]);

    int64_t tid = ttui_add_timer(win, (uint32_t)ms, cb_timer, pt);
    if (tid < 0) {
        JS_FreeValue(ctx, pt->callback);
        js_free(ctx, pt);
        return qjs_throw_oserror(ctx, tid);
    }
    pt->timer_id = tid;
    pt->next     = pw->timers;
    pw->timers   = pt;
    return JS_NewInt64(ctx, tid);
}

static JSValue js_win_cancel(JSContext* ctx, JSValueConst this_val,
                             int argc, JSValueConst* argv) {
    QjsWindow*     pw  = NULL;
    ttui_window_t* win = require_window(ctx, this_val, &pw);
    if (!win) {
        return JS_EXCEPTION;
    }
    if (argc < 1) {
        return JS_ThrowTypeError(ctx, "fehlendes Argument timer_id");
    }
    int64_t tid = 0;
    if (JS_ToInt64(ctx, &tid, argv[0]) < 0) {
        return JS_EXCEPTION;
    }
    int64_t rc = ttui_remove_timer(win, tid);
    if (rc < 0) {
        return qjs_throw_oserror(ctx, rc);
    }

    QjsTimerEntry** pp = &pw->timers;
    while (*pp) {
        QjsTimerEntry* pt = *pp;
        if (pt->timer_id == tid) {
            *pp = pt->next;
            JS_FreeValue(ctx, pt->callback);
            js_free(ctx, pt);
            break;
        }
        pp = &pt->next;
    }
    return JS_UNDEFINED;
}

static JSValue js_win_set_title(JSContext* ctx, JSValueConst this_val,
                                int argc, JSValueConst* argv) {
    ttui_window_t* win = require_window(ctx, this_val, NULL);
    if (!win) {
        return JS_EXCEPTION;
    }
    if (argc < 1) {
        return JS_ThrowTypeError(ctx, "fehlendes Argument text");
    }
    const char* title = JS_ToCString(ctx, argv[0]);
    if (!title) {
        return JS_EXCEPTION;
    }
    int64_t rc = ttui_set_title(win, title);
    JS_FreeCString(ctx, title);
    if (rc < 0) {
        return qjs_throw_oserror(ctx, rc);
    }
    return JS_UNDEFINED;
}

static JSValue js_win_close(JSContext* ctx, JSValueConst this_val,
                            int argc, JSValueConst* argv) {
    (void)argc;
    (void)argv;
    QjsWindow* pw = get_window_obj(ctx, this_val);
    if (!pw) {
        return JS_EXCEPTION;
    }
    if (pw->win) {
        ttui_close(pw->win);
    }
    prune_closed_windows();
    return JS_UNDEFINED;
}

static JSValue js_win_run(JSContext* ctx, JSValueConst this_val,
                          int argc, JSValueConst* argv) {
    (void)argc;
    (void)argv;
    QjsWindow* pw = get_window_obj(ctx, this_val);
    if (!pw) {
        return JS_EXCEPTION;
    }
    if (g_in_cb > 0) {
        return qjs_throw_oserror(ctx, TTOS_ERR_INVAL);
    }
    if (!pw->win || !ttui_is_open(pw->win)) {
        return qjs_throw_oserror(ctx, TTOS_ERR_BADF);
    }

    /* Spec rev 10 §7.32: drive qjs_loop_step so event sources (promise sockets)
     * make progress while Window.run() is active. */
    while (pw->win && ttui_is_open(pw->win)) {
        int step = qjs_loop_step(ctx, -1);
        prune_closed_windows();
        if (step < 0) {
            break;
        }
    }
    return JS_UNDEFINED;
}

static JSValue js_win_is_dark(JSContext* ctx, JSValueConst this_val,
                              int argc, JSValueConst* argv) {
    (void)argc;
    (void)argv;
    ttui_window_t* win = require_window(ctx, this_val, NULL);
    if (!win) {
        return JS_EXCEPTION;
    }
    return JS_NewBool(ctx, ttui_is_dark(win));
}

static JSValue js_win_get_width(JSContext* ctx, JSValueConst this_val) {
    QjsWindow* pw = get_window_obj(ctx, this_val);
    if (!pw) {
        return JS_EXCEPTION;
    }
    return JS_NewInt32(ctx, pw->win ? ttui_width(pw->win) : 0);
}

static JSValue js_win_get_height(JSContext* ctx, JSValueConst this_val) {
    QjsWindow* pw = get_window_obj(ctx, this_val);
    if (!pw) {
        return JS_EXCEPTION;
    }
    return JS_NewInt32(ctx, pw->win ? ttui_height(pw->win) : 0);
}

static const JSCFunctionListEntry g_window_proto_funcs[] = {
    JS_CFUNC_DEF("add_label",       3, js_win_add_label),
    JS_CFUNC_DEF("add_button",      5, js_win_add_button),
    JS_CFUNC_DEF("add_input",       5, js_win_add_input),
    JS_CFUNC_DEF("add_checkbox",    4, js_win_add_checkbox),
    JS_CFUNC_DEF("add_textbox",     4, js_win_add_textbox),
    JS_CFUNC_DEF("add_progress",    3, js_win_add_progress),
    JS_CFUNC_DEF("add_canvas",      5, js_win_add_canvas),
    /* Rev 10 (§7.31) */
    JS_CFUNC_DEF("add_list",        5, js_win_add_list),
    JS_CFUNC_DEF("add_tabs",        6, js_win_add_tabs),
    JS_CFUNC_DEF("add_scroll",      4, js_win_add_scroll),
    JS_CFUNC_DEF("add_menu_button", 6, js_win_add_menu_button),
    JS_CFUNC_DEF("add_editor",      6, js_win_add_editor),
    JS_CFUNC_DEF("popup_menu",      4, js_win_popup_menu),
    JS_CFUNC_DEF("file_dialog",     5, js_win_file_dialog),
    JS_CFUNC_DEF("confirm",         4, js_win_confirm),
    JS_CFUNC_DEF("input_dialog",    4, js_win_input_dialog),
    JS_CFUNC_DEF("on_key",          1, js_win_on_key),
    JS_CFUNC_DEF("on_close",        1, js_win_on_close),
    JS_CFUNC_DEF("on_resize",       1, js_win_on_resize),
    JS_CFUNC_DEF("every",           2, js_win_every),
    JS_CFUNC_DEF("cancel",          1, js_win_cancel),
    JS_CFUNC_DEF("set_title",       1, js_win_set_title),
    JS_CFUNC_DEF("close",           0, js_win_close),
    JS_CFUNC_DEF("run",             0, js_win_run),
    JS_CFUNC_DEF("is_dark",         0, js_win_is_dark),
    JS_CGETSET_DEF("width",  js_win_get_width,  NULL),
    JS_CGETSET_DEF("height", js_win_get_height, NULL),
};

/* ---- Constructors --------------------------------------------------------- */

static JSValue js_window_ctor(JSContext* ctx, JSValueConst new_target,
                              int argc, JSValueConst* argv) {
    static const ArgSpec specs[] = {
        { "title",     false, false },
        { "width",     false, false },
        { "height",    false, false },
        { "resizable", false, false },
    };
    if (JS_IsUndefined(new_target)) {
        return JS_ThrowTypeError(ctx, "Window muss mit new aufgerufen werden");
    }

    JSValue vals[countof(specs)];
    if (parse_args(ctx, argc, argv, specs, countof(specs), vals) < 0) {
        return JS_EXCEPTION;
    }

    const char* title      = NULL;
    bool        free_title = false;
    int32_t     width      = 360;
    int32_t     height     = 220;
    bool        resizable  = false;
    int         err        = 0;

    if (JS_IsUndefined(vals[0])) {
        title = "TT-UI";
    } else {
        title = JS_ToCString(ctx, vals[0]);
        if (!title) {
            err = -1;
        } else {
            free_title = true;
        }
    }
    if (err == 0) err = arg_to_int32_default(ctx, vals[1], 360, &width);
    if (err == 0) err = arg_to_int32_default(ctx, vals[2], 220, &height);
    if (err == 0 && !JS_IsUndefined(vals[3])) {
        int b = JS_ToBool(ctx, vals[3]);
        if (b < 0) err = -1;
        else resizable = (b != 0);
    }
    free_parsed_args(ctx, vals, countof(specs));
    if (err < 0) {
        if (free_title) JS_FreeCString(ctx, title);
        return JS_EXCEPTION;
    }

    ttui_window_t* win = ttui_window_create_ex(title, width, height,
                                               resizable ? TTUI_WIN_RESIZABLE : 0u);
    if (free_title) {
        JS_FreeCString(ctx, title);
    }
    if (!win) {
        return qjs_throw_oserror(ctx, ttui_last_error());
    }

    JSValue proto = JS_GetPropertyStr(ctx, new_target, "prototype");
    if (JS_IsException(proto)) {
        ttui_window_destroy(win);
        return JS_EXCEPTION;
    }
    if (!JS_IsObject(proto)) {
        JS_FreeValue(ctx, proto);
        proto = JS_GetClassProto(ctx, g_window_class_id);
    }
    JSValue obj = JS_NewObjectProtoClass(ctx, proto, g_window_class_id);
    JS_FreeValue(ctx, proto);
    if (JS_IsException(obj)) {
        ttui_window_destroy(win);
        return JS_EXCEPTION;
    }

    QjsWindow* pw = (QjsWindow*)js_mallocz(ctx, sizeof(QjsWindow));
    if (!pw) {
        ttui_window_destroy(win);
        JS_FreeValue(ctx, obj);
        return JS_EXCEPTION;
    }
    pw->ctx         = ctx;
    pw->win         = win;
    pw->self_ref     = JS_UNDEFINED;
    pw->on_key_cb    = JS_UNDEFINED;
    pw->on_close_cb  = JS_UNDEFINED;
    pw->on_resize_cb = JS_UNDEFINED;
    JS_SetOpaque(obj, pw);

    open_list_add(pw, obj);
    return obj;
}

static JSValue js_non_constructible_ctor(JSContext* ctx, JSValueConst new_target,
                                         int argc, JSValueConst* argv) {
    (void)new_target;
    (void)argc;
    (void)argv;
    return JS_ThrowTypeError(ctx, "Widget/Canvas kann nicht direkt konstruiert werden");
}

/* ---- Module-level functions ----------------------------------------------- */

static JSValue js_tt_ui_pump(JSContext* ctx, JSValueConst this_val,
                             int argc, JSValueConst* argv) {
    (void)this_val;
    static const ArgSpec specs[] = {
        { "timeout_ms", false, false },
    };
    if (g_in_cb > 0) {
        return qjs_throw_oserror(ctx, TTOS_ERR_INVAL);
    }

    JSValue vals[countof(specs)];
    if (parse_args(ctx, argc, argv, specs, countof(specs), vals) < 0) {
        return JS_EXCEPTION;
    }
    int32_t timeout_ms = 0;
    int     err        = arg_to_int32_default(ctx, vals[0], 0, &timeout_ms);
    free_parsed_args(ctx, vals, countof(specs));
    if (err < 0) {
        return JS_EXCEPTION;
    }

    int64_t req = (int64_t)timeout_ms;
    int64_t jt  = qjs_next_timer_ms();
    int64_t eff = req;
    if (jt >= 0 && (req < 0 || jt < req)) {
        eff = jt;
    }

    int64_t rc = ttui_pump(eff);
    prune_closed_windows();
    if (rc < 0) {
        return qjs_throw_oserror(ctx, rc);
    }
    qjs_run_due_timers(ctx);
    qjs_run_jobs(ctx);
    prune_closed_windows();
    return JS_NewInt64(ctx, rc);
}

static JSValue js_tt_ui_color(JSContext* ctx, JSValueConst this_val,
                              int argc, JSValueConst* argv) {
    (void)this_val;
    if (argc < 1) {
        return JS_ThrowTypeError(ctx, "fehlendes Argument role");
    }
    int32_t role = 0;
    if (JS_ToInt32(ctx, &role, argv[0]) < 0) {
        return JS_EXCEPTION;
    }
    if (g_open_windows && g_open_windows->win) {
        return JS_NewUint32(ctx, ttui_color(g_open_windows->win, (int)role));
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
    return JS_NewUint32(ctx, dark ? PALETTE_DARK[role] : PALETTE_LIGHT[role]);
}

static JSValue js_tt_ui_clipboard_get(JSContext* ctx, JSValueConst this_val,
                                      int argc, JSValueConst* argv) {
    (void)this_val;
    (void)argc;
    (void)argv;
    int64_t sz = ttui_clipboard_get(NULL, 0);
    if (sz < 0) {
        return qjs_throw_oserror(ctx, sz);
    }
    if (sz == 0) {
        return JS_NewStringLen(ctx, "", 0);
    }
    size_t cap = (size_t)sz + 1u;
    char* buf = (char*)js_malloc(ctx, cap);
    if (!buf) {
        return JS_EXCEPTION;
    }
    int64_t got = ttui_clipboard_get(buf, cap);
    if (got < 0) {
        js_free(ctx, buf);
        return qjs_throw_oserror(ctx, got);
    }
    size_t actual = (size_t)got;
    if (actual >= cap) {
        actual = cap - 1u;
    }
    JSValue res = JS_NewStringLen(ctx, buf, actual);
    js_free(ctx, buf);
    return res;
}

static JSValue js_tt_ui_clipboard_set(JSContext* ctx, JSValueConst this_val,
                                      int argc, JSValueConst* argv) {
    (void)this_val;
    if (argc < 1) {
        return JS_ThrowTypeError(ctx, "fehlendes Argument s");
    }
    size_t len = 0;
    const char* s = JS_ToCStringLen(ctx, &len, argv[0]);
    if (!s) {
        return JS_EXCEPTION;
    }
    int64_t rc = ttui_clipboard_set(s, len);
    JS_FreeCString(ctx, s);
    if (rc < 0) {
        return qjs_throw_oserror(ctx, rc);
    }
    return JS_UNDEFINED;
}

static const JSCFunctionListEntry g_module_funcs[] = {
    JS_CFUNC_DEF("pump",          1, js_tt_ui_pump),
    JS_CFUNC_DEF("color",         1, js_tt_ui_color),
    JS_CFUNC_DEF("clipboard_get", 0, js_tt_ui_clipboard_get),
    JS_CFUNC_DEF("clipboard_set", 1, js_tt_ui_clipboard_set),

    /* Keys (TTOS_KEY_*) */
    JS_PROP_INT32_DEF("KEY_ENTER",     TTOS_KEY_ENTER,     JS_PROP_ENUMERABLE),
    JS_PROP_INT32_DEF("KEY_ESCAPE",    TTOS_KEY_ESCAPE,    JS_PROP_ENUMERABLE),
    JS_PROP_INT32_DEF("KEY_TAB",       TTOS_KEY_TAB,       JS_PROP_ENUMERABLE),
    JS_PROP_INT32_DEF("KEY_BACKSPACE", TTOS_KEY_BACKSPACE, JS_PROP_ENUMERABLE),
    JS_PROP_INT32_DEF("KEY_UP",        TTOS_KEY_UP,        JS_PROP_ENUMERABLE),
    JS_PROP_INT32_DEF("KEY_DOWN",      TTOS_KEY_DOWN,      JS_PROP_ENUMERABLE),
    JS_PROP_INT32_DEF("KEY_LEFT",      TTOS_KEY_LEFT,      JS_PROP_ENUMERABLE),
    JS_PROP_INT32_DEF("KEY_RIGHT",     TTOS_KEY_RIGHT,     JS_PROP_ENUMERABLE),
    JS_PROP_INT32_DEF("KEY_HOME",      TTOS_KEY_HOME,      JS_PROP_ENUMERABLE),
    JS_PROP_INT32_DEF("KEY_END",       TTOS_KEY_END,       JS_PROP_ENUMERABLE),
    JS_PROP_INT32_DEF("KEY_PAGE_UP",   TTOS_KEY_PAGE_UP,   JS_PROP_ENUMERABLE),
    JS_PROP_INT32_DEF("KEY_PAGE_DOWN", TTOS_KEY_PAGE_DOWN, JS_PROP_ENUMERABLE),
    JS_PROP_INT32_DEF("KEY_DELETE",    TTOS_KEY_DELETE,    JS_PROP_ENUMERABLE),
    JS_PROP_INT32_DEF("KEY_F5",        TTOS_KEY_F5,        JS_PROP_ENUMERABLE),

    /* Modifiers (TTOS_MOD_*) */
    JS_PROP_INT32_DEF("MOD_SHIFT",     TTOS_MOD_SHIFT,     JS_PROP_ENUMERABLE),
    JS_PROP_INT32_DEF("MOD_CTRL",      TTOS_MOD_CTRL,      JS_PROP_ENUMERABLE),
    JS_PROP_INT32_DEF("MOD_ALT",       TTOS_MOD_ALT,       JS_PROP_ENUMERABLE),

    /* Anchors (TTUI_ANCHOR_*) */
    JS_PROP_INT32_DEF("ANCHOR_LEFT",   TTUI_ANCHOR_LEFT,   JS_PROP_ENUMERABLE),
    JS_PROP_INT32_DEF("ANCHOR_TOP",    TTUI_ANCHOR_TOP,    JS_PROP_ENUMERABLE),
    JS_PROP_INT32_DEF("ANCHOR_RIGHT",  TTUI_ANCHOR_RIGHT,  JS_PROP_ENUMERABLE),
    JS_PROP_INT32_DEF("ANCHOR_BOTTOM", TTUI_ANCHOR_BOTTOM, JS_PROP_ENUMERABLE),

    /* File dialog modes (TTUI_FD_*) */
    JS_PROP_INT32_DEF("FD_OPEN",       TTUI_FD_OPEN,       JS_PROP_ENUMERABLE),
    JS_PROP_INT32_DEF("FD_SAVE",       TTUI_FD_SAVE,       JS_PROP_ENUMERABLE),
    JS_PROP_INT32_DEF("FD_DIR",        TTUI_FD_DIR,        JS_PROP_ENUMERABLE),

    /* Editor languages (TTUI_LANG_*) */
    JS_PROP_INT32_DEF("LANG_NONE",     TTUI_LANG_NONE,     JS_PROP_ENUMERABLE),
    JS_PROP_INT32_DEF("LANG_PY",       TTUI_LANG_PY,       JS_PROP_ENUMERABLE),
    JS_PROP_INT32_DEF("LANG_JS",       TTUI_LANG_JS,       JS_PROP_ENUMERABLE),
    JS_PROP_INT32_DEF("LANG_C",        TTUI_LANG_C,        JS_PROP_ENUMERABLE),
    JS_PROP_INT32_DEF("LANG_RS",       TTUI_LANG_RS,       JS_PROP_ENUMERABLE),
    JS_PROP_INT32_DEF("LANG_TTSH",     TTUI_LANG_TTSH,     JS_PROP_ENUMERABLE),

    /* Editor flags (TTUI_ED_*) */
    JS_PROP_INT32_DEF("ED_READONLY",   TTUI_ED_READONLY,   JS_PROP_ENUMERABLE),
    JS_PROP_INT32_DEF("ED_WRAP",       TTUI_ED_WRAP,       JS_PROP_ENUMERABLE),
    JS_PROP_INT32_DEF("ED_NO_GUTTER",  TTUI_ED_NO_GUTTER,  JS_PROP_ENUMERABLE),

    /* Highlight classes (TTUI_HL_*) */
    JS_PROP_INT32_DEF("HL_TEXT",       TTUI_HL_TEXT,       JS_PROP_ENUMERABLE),
    JS_PROP_INT32_DEF("HL_KEYWORD",    TTUI_HL_KEYWORD,    JS_PROP_ENUMERABLE),
    JS_PROP_INT32_DEF("HL_STRING",     TTUI_HL_STRING,     JS_PROP_ENUMERABLE),
    JS_PROP_INT32_DEF("HL_COMMENT",    TTUI_HL_COMMENT,    JS_PROP_ENUMERABLE),
    JS_PROP_INT32_DEF("HL_NUMBER",     TTUI_HL_NUMBER,     JS_PROP_ENUMERABLE),
    JS_PROP_INT32_DEF("HL_PREPROC",    TTUI_HL_PREPROC,    JS_PROP_ENUMERABLE),
    JS_PROP_INT32_DEF("HL_ACCENT",     TTUI_HL_ACCENT,     JS_PROP_ENUMERABLE),

    /* Theme colour roles (TTUI_COLOR_*) */
    JS_PROP_INT32_DEF("BG",            TTUI_COLOR_BG,      JS_PROP_ENUMERABLE),
    JS_PROP_INT32_DEF("FG",            TTUI_COLOR_FG,      JS_PROP_ENUMERABLE),
    JS_PROP_INT32_DEF("MUTED",         TTUI_COLOR_MUTED,   JS_PROP_ENUMERABLE),
    JS_PROP_INT32_DEF("ACCENT",        TTUI_COLOR_ACCENT,  JS_PROP_ENUMERABLE),
    JS_PROP_INT32_DEF("PANEL",         TTUI_COLOR_PANEL,   JS_PROP_ENUMERABLE),
    JS_PROP_INT32_DEF("OK",            TTUI_COLOR_OK,      JS_PROP_ENUMERABLE),
    JS_PROP_INT32_DEF("WARN",          TTUI_COLOR_WARN,    JS_PROP_ENUMERABLE),
    JS_PROP_INT32_DEF("DANGER",        TTUI_COLOR_DANGER,  JS_PROP_ENUMERABLE),
};

/* ---- Module initialization (§7.9.2) --------------------------------------- */

int qjs_tt_ui_init(JSContext* ctx, JSValue ns) {
    JSRuntime* rt = JS_GetRuntime(ctx);

    if (g_window_class_id == 0) {
        JS_NewClassID(&g_window_class_id);
    }
    if (g_widget_class_id == 0) {
        JS_NewClassID(&g_widget_class_id);
    }
    if (g_canvas_class_id == 0) {
        JS_NewClassID(&g_canvas_class_id);
    }

    if (!JS_IsRegisteredClass(rt, g_window_class_id)) {
        if (JS_NewClass(rt, g_window_class_id, &g_window_class_def) < 0) {
            return -1;
        }
    }
    if (!JS_IsRegisteredClass(rt, g_widget_class_id)) {
        if (JS_NewClass(rt, g_widget_class_id, &g_widget_class_def) < 0) {
            return -1;
        }
    }
    if (!JS_IsRegisteredClass(rt, g_canvas_class_id)) {
        if (JS_NewClass(rt, g_canvas_class_id, &g_canvas_class_def) < 0) {
            return -1;
        }
    }

    /* Widget prototype & constructor */
    JSValue widget_proto = JS_NewObject(ctx);
    if (JS_IsException(widget_proto)) {
        return -1;
    }
    JS_SetPropertyFunctionList(ctx, widget_proto, g_widget_proto_funcs,
                               countof(g_widget_proto_funcs));
    JSValue widget_ctor = JS_NewCFunction2(ctx, js_non_constructible_ctor,
                                           "Widget", 0, JS_CFUNC_constructor, 0);
    if (JS_IsException(widget_ctor)) {
        JS_FreeValue(ctx, widget_proto);
        return -1;
    }
    JS_SetConstructor(ctx, widget_ctor, widget_proto);

    /* Canvas prototype (inherits Widget.prototype) & constructor (inherits Widget) */
    JSValue canvas_proto = JS_NewObjectProto(ctx, widget_proto);
    if (JS_IsException(canvas_proto)) {
        JS_FreeValue(ctx, widget_ctor);
        JS_FreeValue(ctx, widget_proto);
        return -1;
    }
    JS_SetPropertyFunctionList(ctx, canvas_proto, g_canvas_proto_funcs,
                               countof(g_canvas_proto_funcs));
    JSValue canvas_ctor = JS_NewCFunction2(ctx, js_non_constructible_ctor,
                                           "Canvas", 0, JS_CFUNC_constructor, 0);
    if (JS_IsException(canvas_ctor)) {
        JS_FreeValue(ctx, canvas_proto);
        JS_FreeValue(ctx, widget_ctor);
        JS_FreeValue(ctx, widget_proto);
        return -1;
    }
    JS_SetConstructor(ctx, canvas_ctor, canvas_proto);
    if (JS_SetPrototype(ctx, canvas_ctor, widget_ctor) < 0) {
        JS_FreeValue(ctx, canvas_ctor);
        JS_FreeValue(ctx, canvas_proto);
        JS_FreeValue(ctx, widget_ctor);
        JS_FreeValue(ctx, widget_proto);
        return -1;
    }

    /* Window prototype & constructor */
    JSValue window_proto = JS_NewObject(ctx);
    if (JS_IsException(window_proto)) {
        JS_FreeValue(ctx, canvas_ctor);
        JS_FreeValue(ctx, canvas_proto);
        JS_FreeValue(ctx, widget_ctor);
        JS_FreeValue(ctx, widget_proto);
        return -1;
    }
    JS_SetPropertyFunctionList(ctx, window_proto, g_window_proto_funcs,
                               countof(g_window_proto_funcs));
    JSValue window_ctor = JS_NewCFunction2(ctx, js_window_ctor,
                                           "Window", 3, JS_CFUNC_constructor, 0);
    if (JS_IsException(window_ctor)) {
        JS_FreeValue(ctx, window_proto);
        JS_FreeValue(ctx, canvas_ctor);
        JS_FreeValue(ctx, canvas_proto);
        JS_FreeValue(ctx, widget_ctor);
        JS_FreeValue(ctx, widget_proto);
        return -1;
    }
    JS_SetConstructor(ctx, window_ctor, window_proto);

    /* Register class prototypes (takes ownership of each proto reference). */
    JS_SetClassProto(ctx, g_widget_class_id, widget_proto);
    JS_SetClassProto(ctx, g_canvas_class_id, canvas_proto);
    JS_SetClassProto(ctx, g_window_class_id, window_proto);

    /* Populate namespace object `ns`. JS_SetPropertyStr consumes its value arg. */
    if (JS_SetPropertyStr(ctx, ns, "Window", window_ctor) < 0) {
        JS_FreeValue(ctx, widget_ctor);
        JS_FreeValue(ctx, canvas_ctor);
        return -1;
    }
    if (JS_SetPropertyStr(ctx, ns, "Widget", widget_ctor) < 0) {
        JS_FreeValue(ctx, canvas_ctor);
        return -1;
    }
    if (JS_SetPropertyStr(ctx, ns, "Canvas", canvas_ctor) < 0) {
        return -1;
    }
    JS_SetPropertyFunctionList(ctx, ns, g_module_funcs, countof(g_module_funcs));

    return 0;
}
