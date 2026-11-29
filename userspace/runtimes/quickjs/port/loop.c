/* TTOS 1.0 - QuickJS port: event loop, job queue, JS timers, exception output
 * (spec rev 5 §7.9.3, §7.9.7).
 *
 * Unhandled promise rejections: the host tracker records rejected promises
 * without handler; a later handler (is_handled = true) removes the record.
 * After every job batch (qjs_run_jobs) the remaining records are reported as
 * "Uncaught (in promise) ..." and the run ends with exit code 1. The promise of
 * the main module is not reported this way: its rejection ends the program
 * immediately with exit code 1 (spec §7.9.3).
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ttos.h"
#include "tt_ui.h"
#include "qjs_internal.h"

/* ---- state ---------------------------------------------------------------- */

typedef struct qjs_timer {
    int64_t  id;          /* 0 = free slot */
    uint64_t due_ms;
    uint64_t interval_ms; /* 0 = one-shot */
    JSValue  fn;
    int      argc;
    JSValue* argv;        /* libttos malloc, argc entries */
} qjs_timer_t;

typedef struct qjs_rejection {
    struct qjs_rejection* next;
    JSValue promise;
    JSValue reason;
} qjs_rejection_t;

static qjs_timer_t      g_timers[QJS_MAX_TIMERS];
static int64_t          g_next_timer_id = 1;
static qjs_rejection_t* g_rejections;
static JSValue          g_main_promise;
static bool             g_have_main_promise;
static bool             g_failed;

/* ---- exception output ------------------------------------------------------- */

static void put_cstring_of(JSContext* ctx, qjs_dbuf_t* b, JSValueConst v) {
    size_t len = 0;
    const char* s = JS_ToCStringLen(ctx, &len, v);
    if (s) {
        qjs_dbuf_put(b, s, len);
        JS_FreeCString(ctx, s);
    } else {
        JSValue e = JS_GetException(ctx);
        JS_FreeValue(ctx, e);
        qjs_dbuf_puts(b, "?");
    }
}

void qjs_report_value(JSContext* ctx, JSValueConst v, const char* prefix) {
    qjs_dbuf_t b;
    qjs_dbuf_init(&b);
    if (prefix) {
        qjs_dbuf_puts(&b, prefix);
    }
    if (JS_IsError(ctx, v)) {
        JSValue name = JS_GetPropertyStr(ctx, v, "name");
        JSValue msg = JS_GetPropertyStr(ctx, v, "message");
        JSValue stack = JS_GetPropertyStr(ctx, v, "stack");
        if (JS_IsException(name) || JS_IsException(msg) || JS_IsException(stack)) {
            JSValue e = JS_GetException(ctx);
            JS_FreeValue(ctx, e);
        }
        if (JS_IsString(name) || JS_IsNumber(name)) {
            put_cstring_of(ctx, &b, name);
        } else {
            qjs_dbuf_puts(&b, "Error");
        }
        qjs_dbuf_puts(&b, ": ");
        if (!JS_IsUndefined(msg) && !JS_IsException(msg)) {
            put_cstring_of(ctx, &b, msg);
        }
        qjs_dbuf_putc(&b, '\n');
        if (JS_IsString(stack)) {
            size_t before = b.len;
            put_cstring_of(ctx, &b, stack);
            if (b.len > before && b.data && b.data[b.len - 1] != '\n') {
                qjs_dbuf_putc(&b, '\n');
            }
        }
        JS_FreeValue(ctx, name);
        JS_FreeValue(ctx, msg);
        JS_FreeValue(ctx, stack);
    } else {
        qjs_dbuf_puts(&b, "Uncaught ");
        if (JS_IsSymbol(v)) {
            qjs_format_value(ctx, v, &b, true);
        } else {
            put_cstring_of(ctx, &b, v);
        }
        qjs_dbuf_putc(&b, '\n');
    }
    if (b.oom) {
        qjs_write_str(2, "qjs: kein Speicher\n");
    } else {
        qjs_write_all(2, b.data, b.len);
    }
    qjs_dbuf_free(&b);
}

void qjs_report_exception(JSContext* ctx) {
    JSValue exc = JS_GetException(ctx);
    qjs_report_value(ctx, exc, NULL);
    JS_FreeValue(ctx, exc);
}

void qjs_loop_mark_failed(void) {
    g_failed = true;
}

/* ---- promise rejection tracking ------------------------------------------------ */

static void rejection_tracker(JSContext* ctx, JSValueConst promise, JSValueConst reason,
                              JS_BOOL is_handled, void* opaque) {
    (void)opaque;
    if (!is_handled) {
        qjs_rejection_t* r = (qjs_rejection_t*)malloc(sizeof(*r));
        if (!r) {
            /* Cannot defer: report right away (never silently drop a rejection). */
            qjs_report_value(ctx, reason, "Uncaught (in promise) ");
            g_failed = true;
            return;
        }
        r->promise = JS_DupValue(ctx, promise);
        r->reason = JS_DupValue(ctx, reason);
        r->next = NULL;
        qjs_rejection_t** tail = &g_rejections;
        while (*tail) {
            tail = &(*tail)->next;
        }
        *tail = r;
        return;
    }
    qjs_rejection_t** pp = &g_rejections;
    while (*pp) {
        qjs_rejection_t* r = *pp;
        if (JS_VALUE_GET_PTR(r->promise) == JS_VALUE_GET_PTR(promise)) {
            *pp = r->next;
            JS_FreeValue(ctx, r->promise);
            JS_FreeValue(ctx, r->reason);
            free(r);
            continue;
        }
        pp = &r->next;
    }
}

static bool is_main_promise(JSValueConst p) {
    return g_have_main_promise && JS_VALUE_GET_PTR(p) == JS_VALUE_GET_PTR(g_main_promise);
}

static void report_rejections(JSContext* ctx) {
    while (g_rejections) {
        qjs_rejection_t* r = g_rejections;
        g_rejections = r->next;
        if (!is_main_promise(r->promise)) {
            qjs_report_value(ctx, r->reason, "Uncaught (in promise) ");
            g_failed = true;
        }
        JS_FreeValue(ctx, r->promise);
        JS_FreeValue(ctx, r->reason);
        free(r);
    }
}

void qjs_loop_init(JSRuntime* rt) {
    JS_SetHostPromiseRejectionTracker(rt, rejection_tracker, NULL);
}

void qjs_loop_set_main_promise(JSContext* ctx, JSValueConst promise) {
    if (g_have_main_promise) {
        JS_FreeValue(ctx, g_main_promise);
    }
    g_main_promise = JS_DupValue(ctx, promise);
    g_have_main_promise = true;
}

bool qjs_loop_main_failed(JSContext* ctx) {
    if (!g_have_main_promise || JS_PromiseState(ctx, g_main_promise) != JS_PROMISE_REJECTED) {
        return false;
    }
    JSValue reason = JS_PromiseResult(ctx, g_main_promise);
    qjs_report_value(ctx, reason, NULL);
    JS_FreeValue(ctx, reason);
    return true;
}

/* ---- job queue ------------------------------------------------------------------- */

void qjs_run_jobs(JSContext* ctx) {
    JSRuntime* rt = JS_GetRuntime(ctx);
    for (;;) {
        JSContext* jctx = NULL;
        int r = JS_ExecutePendingJob(rt, &jctx);
        if (r == 0) {
            break;
        }
        if (r < 0) {
            qjs_report_exception(jctx ? jctx : ctx);
            g_failed = true;
        }
    }
    report_rejections(ctx);
}

/* ---- JS timers ----------------------------------------------------------------- */

static void timer_release(JSContext* ctx, qjs_timer_t* t) {
    JS_FreeValue(ctx, t->fn);
    for (int i = 0; i < t->argc; ++i) {
        JS_FreeValue(ctx, t->argv[i]);
    }
    free(t->argv);
    memset(t, 0, sizeof(*t));
}

int64_t qjs_timer_create(JSContext* ctx, JSValueConst fn, int64_t delay_ms, bool repeat,
                         int argc, JSValueConst* argv) {
    qjs_timer_t* slot = NULL;
    for (int i = 0; i < QJS_MAX_TIMERS; ++i) {
        if (g_timers[i].id == 0) {
            slot = &g_timers[i];
            break;
        }
    }
    if (!slot) {
        JS_ThrowRangeError(ctx, "zu viele Timer (hoechstens %d)", QJS_MAX_TIMERS);
        return -1;
    }
    JSValue* copy = NULL;
    if (argc > 0) {
        copy = (JSValue*)malloc(sizeof(JSValue) * (size_t)argc);
        if (!copy) {
            JS_ThrowOutOfMemory(ctx);
            return -1;
        }
        for (int i = 0; i < argc; ++i) {
            copy[i] = JS_DupValue(ctx, argv[i]);
        }
    }
    if (delay_ms < 0) {
        delay_ms = 0;
    }
    if (repeat && delay_ms < 1) {
        delay_ms = 1;
    }
    slot->id = g_next_timer_id++;
    slot->due_ms = ttos_uptime_ms() + (uint64_t)delay_ms;
    slot->interval_ms = repeat ? (uint64_t)delay_ms : 0;
    slot->fn = JS_DupValue(ctx, fn);
    slot->argc = argc;
    slot->argv = copy;
    return slot->id;
}

void qjs_timer_clear(JSContext* ctx, int64_t id) {
    if (id <= 0) {
        return;
    }
    for (int i = 0; i < QJS_MAX_TIMERS; ++i) {
        if (g_timers[i].id == id) {
            timer_release(ctx, &g_timers[i]);
            return;
        }
    }
}

int64_t qjs_next_timer_ms(void) {
    bool any = false;
    uint64_t best = 0;
    for (int i = 0; i < QJS_MAX_TIMERS; ++i) {
        if (g_timers[i].id != 0 && (!any || g_timers[i].due_ms < best)) {
            best = g_timers[i].due_ms;
            any = true;
        }
    }
    if (!any) {
        return -1;
    }
    uint64_t now = ttos_uptime_ms();
    return best <= now ? 0 : (int64_t)(best - now);
}

void qjs_run_due_timers(JSContext* ctx) {
    /* Timers created by a callback during this call get ids >= limit and wait
     * for the next call (each timer at most once per call). */
    const int64_t limit = g_next_timer_id;
    for (int i = 0; i < QJS_MAX_TIMERS; ++i) {
        qjs_timer_t* t = &g_timers[i];
        if (t->id == 0 || t->id >= limit) {
            continue;
        }
        uint64_t now = ttos_uptime_ms();
        if (t->due_ms > now) {
            continue;
        }
        JSValue fn;
        int argc = t->argc;
        JSValue* argv = NULL;
        if (t->interval_ms == 0) {
            /* One-shot: take ownership of fn/args and free the slot first, so a
             * clearTimeout or a new timer inside the callback sees a clean table. */
            fn = t->fn;
            argv = t->argv;
            memset(t, 0, sizeof(*t));
        } else {
            /* Interval: skip missed periods, keep own references for the call. */
            uint64_t next = t->due_ms + t->interval_ms;
            if (next <= now) {
                uint64_t missed = (now - t->due_ms) / t->interval_ms;
                next = t->due_ms + (missed + 1u) * t->interval_ms;
            }
            t->due_ms = next;
            fn = JS_DupValue(ctx, t->fn);
            if (argc > 0) {
                argv = (JSValue*)malloc(sizeof(JSValue) * (size_t)argc);
                if (!argv) {
                    JS_FreeValue(ctx, fn);
                    JS_ThrowOutOfMemory(ctx);
                    qjs_report_exception(ctx);
                    g_failed = true;
                    continue;
                }
                for (int k = 0; k < argc; ++k) {
                    argv[k] = JS_DupValue(ctx, t->argv[k]);
                }
            }
        }
        JSValue ret = JS_Call(ctx, fn, JS_UNDEFINED, argc, (JSValueConst*)argv);
        if (JS_IsException(ret)) {
            qjs_report_exception(ctx);
            g_failed = true;
        }
        JS_FreeValue(ctx, ret);
        JS_FreeValue(ctx, fn);
        for (int k = 0; k < argc; ++k) {
            JS_FreeValue(ctx, argv[k]);
        }
        free(argv);
    }
}

/* ---- event loop ------------------------------------------------------------------ */

int qjs_loop_run(JSContext* ctx) {
    qjs_run_jobs(ctx);
    if (qjs_loop_main_failed(ctx)) {
        return QJS_EXIT_EXCEPTION;
    }
    for (;;) {
        int64_t t = qjs_next_timer_ms();
        int windows = qjs_tt_ui_open_windows();
        if (windows <= 0 && t < 0) {
            break;
        }
        if (windows > 0) {
            (void)ttui_pump(t < 0 ? (int64_t)TTOS_POLL_INFINITE : t);
        } else if (t == 0) {
            ttos_yield();
        } else {
            ttos_sleep_ms((uint64_t)t);
        }
        qjs_run_due_timers(ctx);
        qjs_run_jobs(ctx);
        if (qjs_loop_main_failed(ctx)) {
            return QJS_EXIT_EXCEPTION;
        }
    }
    return g_failed ? QJS_EXIT_EXCEPTION : QJS_EXIT_OK;
}

__attribute__((noreturn)) void qjs_exit(int code) {
    fflush(NULL);
    exit(code);
    ttos_exit(code);
}
