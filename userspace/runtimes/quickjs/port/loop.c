/* TTOS 1.0 - QuickJS port: event loop, job queue, JS timers, event sources,
 * exception output (spec rev 5 §7.9.3, §7.9.7, rev 9 §7.25, rev 10 §7.32).
 *
 * qjs_loop_step() is one iteration of the main loop (jobs, due JS timers, one
 * NET_POLL over TT-UI windows and event sources with a combined deadline, then
 * TT-UI pump and source callbacks). qjs_loop_run() and tt_ui Window.run() both
 * drive the loop through it, so promise sockets also progress during run().
 *
 * Event sources (qjs_port.h): one-shot entries (kind, handle, events, absolute
 * deadline) that the loop waits for with exactly one NET_POLL together with
 * the TT-UI windows (ttui_poll_items). A source is removed before its callback
 * runs; the callback gets the TTOS_POLL_* bits of the poll, QJS_EV_TIMEOUT
 * (deadline reached) or QJS_EV_CANCEL (qjs_cancel_event_sources_for).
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

typedef struct qjs_evsrc {
    int          id;          /* 0 = free slot */
    uint32_t     kind;        /* TTOS_POLL_SOCKET / _WINDOW / _AI */
    int64_t      handle;
    uint32_t     events;      /* TTOS_POLL_IN | TTOS_POLL_OUT */
    int64_t      deadline_ms; /* absolute uptime, -1 = none */
    qjs_event_fn cb;
    void*        opaque;
} qjs_evsrc_t;

static qjs_timer_t      g_timers[QJS_MAX_TIMERS];
static qjs_evsrc_t      g_sources[QJS_MAX_EVENT_SOURCES];
static int              g_next_source_id = 1;
static JSContext*       g_events_ctx;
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

/* ---- event sources (spec rev 9 §7.25) ------------------------------------------- */

void qjs_loop_bind_context(JSContext* ctx) {
    g_events_ctx = ctx;
}

static qjs_evsrc_t* source_by_id(int id) {
    if (id <= 0) {
        return NULL;
    }
    for (int i = 0; i < QJS_MAX_EVENT_SOURCES; ++i) {
        if (g_sources[i].id == id) {
            return &g_sources[i];
        }
    }
    return NULL;
}

static int source_count(void) {
    int n = 0;
    for (int i = 0; i < QJS_MAX_EVENT_SOURCES; ++i) {
        if (g_sources[i].id != 0) {
            ++n;
        }
    }
    return n;
}

int qjs_add_event_source(uint32_t kind, int64_t handle, uint32_t events,
                         int64_t deadline_ms, qjs_event_fn cb, void* opaque) {
    if (!cb || (kind != TTOS_POLL_SOCKET && kind != TTOS_POLL_WINDOW && kind != TTOS_POLL_AI)) {
        return -1;
    }
    qjs_evsrc_t* slot = NULL;
    for (int i = 0; i < QJS_MAX_EVENT_SOURCES; ++i) {
        if (g_sources[i].id == 0) {
            slot = &g_sources[i];
            break;
        }
    }
    if (!slot) {
        return -1;   /* more than QJS_MAX_EVENT_SOURCES */
    }
    /* Ids grow monotonically (wrapping to 1) and are never reused while in use. */
    int id = g_next_source_id;
    while (source_by_id(id) != NULL) {
        id = (id >= 0x7FFFFFFF) ? 1 : id + 1;
    }
    g_next_source_id = (id >= 0x7FFFFFFF) ? 1 : id + 1;

    slot->id = id;
    slot->kind = kind;
    slot->handle = handle;
    slot->events = events & (TTOS_POLL_IN | TTOS_POLL_OUT);
    slot->deadline_ms = (deadline_ms < 0) ? -1 : deadline_ms;
    slot->cb = cb;
    slot->opaque = opaque;
    return id;
}

void qjs_remove_event_source(int id) {
    qjs_evsrc_t* s = source_by_id(id);
    if (s) {
        memset(s, 0, sizeof(*s));
    }
}

/* One-shot: the slot is freed before the callback runs, so the callback may add
 * new sources (also for the same handle) or remove others. */
static void fire_source(JSContext* ctx, qjs_evsrc_t* s, uint32_t revents) {
    const int id = s->id;
    qjs_event_fn cb = s->cb;
    void* opaque = s->opaque;
    memset(s, 0, sizeof(*s));
    cb(ctx, id, revents, opaque);
}

void qjs_cancel_event_sources_for(int64_t handle) {
    JSContext* ctx = g_events_ctx;
    /* Snapshot of the ids first: callbacks may change the table. */
    int ids[QJS_MAX_EVENT_SOURCES];
    int n = 0;
    for (int i = 0; i < QJS_MAX_EVENT_SOURCES; ++i) {
        if (g_sources[i].id != 0 && g_sources[i].handle == handle) {
            ids[n++] = g_sources[i].id;
        }
    }
    for (int k = 0; k < n; ++k) {
        qjs_evsrc_t* s = source_by_id(ids[k]);
        if (s && s->handle == handle) {
            if (ctx) {
                fire_source(ctx, s, QJS_EV_CANCEL);
            } else {
                memset(s, 0, sizeof(*s));
            }
        }
    }
}

/* Milliseconds until the earliest source deadline: 0 = reached, -1 = none. */
static int64_t next_source_deadline_ms(uint64_t now) {
    bool any = false;
    int64_t best = 0;
    for (int i = 0; i < QJS_MAX_EVENT_SOURCES; ++i) {
        if (g_sources[i].id != 0 && g_sources[i].deadline_ms >= 0 &&
            (!any || g_sources[i].deadline_ms < best)) {
            best = g_sources[i].deadline_ms;
            any = true;
        }
    }
    if (!any) {
        return -1;
    }
    return ((uint64_t)best <= now) ? 0 : (int64_t)((uint64_t)best - now);
}

/* Minimum of two waits where -1 means "unlimited". */
static int64_t min_wait(int64_t a, int64_t b) {
    if (a < 0) {
        return b;
    }
    if (b < 0) {
        return a;
    }
    return (a < b) ? a : b;
}

/* One wait step of the loop (spec rev 9 §7.25 steps 3-5, rev 10 §7.32). wait_ms:
 * -1 = unlimited, otherwise the upper bound of the caller (max_wait_ms, JS timers,
 * pending jobs). Polls the TT-UI windows and all sources with one NET_POLL, then
 * pumps TT-UI and calls the callbacks of ready or expired sources. Returns the
 * number of handled window events/TT-UI timers plus fired sources (>= 0). */
static int64_t wait_and_dispatch(JSContext* ctx, int64_t wait_ms) {
    int64_t handled = 0;

    /* Present dirty windows and handle what is already queued before waiting;
     * callbacks that ran may have queued jobs, so do not wait then. */
    if (qjs_tt_ui_open_windows() > 0) {
        const int64_t pre = ttui_pump(0);
        if (pre > 0) {
            handled += pre;
            wait_ms = 0;
        }
    }

    ttos_poll_item_t items[TTOS_POLL_MAX];
    int          src_ids[TTOS_POLL_MAX];
    const size_t nwin = ttui_poll_items(items, TTOS_WIN_MAX_PER_PROC);
    size_t n = nwin;
    for (int i = 0; i < QJS_MAX_EVENT_SOURCES && n < TTOS_POLL_MAX; ++i) {
        const qjs_evsrc_t* s = &g_sources[i];
        if (s->id == 0) {
            continue;
        }
        items[n].handle = s->handle;
        items[n].kind = (uint16_t)s->kind;
        items[n].events = (uint16_t)s->events;
        items[n].revents = 0;
        items[n]._pad = 0;
        src_ids[n] = s->id;
        ++n;
    }

    uint64_t now = ttos_uptime_ms();
    int64_t to = min_wait(wait_ms, next_source_deadline_ms(now));
    if (nwin > 0) {
        to = min_wait(to, ttui_next_timer_ms());
    }
    if (to > (int64_t)TTOS_NET_TIMEOUT_MAX) {
        to = (int64_t)TTOS_NET_TIMEOUT_MAX;   /* the caller simply polls again */
    }

    int64_t ready = 0;
    if (n > 0) {
        ready = ttos_net_poll(items, n, to);
        if (ready < 0) {
            /* Cannot happen with a well-formed item list; never spin. */
            for (size_t k = 0; k < n; ++k) {
                items[k].revents = 0;
            }
            ttos_sleep_ms(1);
        }
    } else if (to > 0) {
        ttos_sleep_ms((uint64_t)to);
    } else if (to == 0) {
        ttos_yield();
    }

    /* Windows: ready window or due TT-UI timer -> ttui_pump(0). */
    if (nwin > 0) {
        bool win_ready = false;
        for (size_t k = 0; k < nwin; ++k) {
            if (ready > 0 && items[k].revents != 0) {
                win_ready = true;
            }
        }
        if (win_ready || ttui_next_timer_ms() == 0) {
            const int64_t got = ttui_pump(0);
            if (got > 0) {
                handled += got;
            }
        }
    }

    /* Sources that were part of the poll: ready -> revents, else deadline. */
    now = ttos_uptime_ms();
    for (size_t k = nwin; k < n; ++k) {
        qjs_evsrc_t* s = source_by_id(src_ids[k]);
        if (!s) {
            continue;   /* removed or cancelled by an earlier callback */
        }
        if (ready > 0 && items[k].revents != 0) {
            fire_source(ctx, s, items[k].revents);
            ++handled;
        } else if (s->deadline_ms >= 0 && (uint64_t)s->deadline_ms <= now) {
            fire_source(ctx, s, QJS_EV_TIMEOUT);
            ++handled;
        }
    }
    return handled;
}

void qjs_events_dispatch_nowait(JSContext* ctx) {
    if (source_count() > 0) {
        (void)wait_and_dispatch(ctx, 0);
    }
}

/* ---- event loop ------------------------------------------------------------------ */

/* Number of JS timers that are due now (before qjs_run_due_timers). */
static int due_timer_count(void) {
    const uint64_t now = ttos_uptime_ms();
    int n = 0;
    for (int i = 0; i < QJS_MAX_TIMERS; ++i) {
        if (g_timers[i].id != 0 && g_timers[i].due_ms <= now) {
            ++n;
        }
    }
    return n;
}

/* Promise of the main module rejected: the caller reports and ends (no waiting). */
static bool main_promise_rejected(JSContext* ctx) {
    return g_have_main_promise && JS_PromiseState(ctx, g_main_promise) == JS_PROMISE_REJECTED;
}

static bool g_in_step;

/* Spec rev 10 §7.32: one iteration of the main loop of rev 9 §7.25. */
int qjs_loop_step(JSContext* ctx, int64_t max_wait_ms) {
    if (!ctx || g_in_step) {
        return -1;   /* not from a callback of the loop itself */
    }
    g_in_step = true;
    g_events_ctx = ctx;
    JSRuntime* rt = JS_GetRuntime(ctx);
    if (max_wait_ms < -1) {
        max_wait_ms = -1;
    }

    /* 1. jobs and due JS timers */
    bool ran = JS_IsJobPending(rt) != 0 || due_timer_count() > 0;
    qjs_run_jobs(ctx);
    qjs_run_due_timers(ctx);
    qjs_run_jobs(ctx);
    if (main_promise_rejected(ctx)) {
        g_in_step = false;
        return 1;
    }

    /* 2. nothing left to wait for: no jobs, no timers, no open windows, no sources */
    const bool jobs = JS_IsJobPending(rt) != 0;
    const int64_t t = qjs_next_timer_ms();
    const int windows = qjs_tt_ui_open_windows();
    if (!jobs && t < 0 && windows <= 0 && source_count() == 0) {
        g_in_step = false;
        return ran ? 1 : -1;
    }

    /* 3.-5. one NET_POLL over windows and sources with the combined deadline
     * min(max_wait_ms, next JS timer, TT-UI timer, source deadline, 0 with
     * pending jobs). After work in step 1 the step does not block, so a caller
     * like Window.run() sees closed windows at once. */
    int64_t wait_ms = max_wait_ms;
    wait_ms = min_wait(wait_ms, t);
    if (jobs || ran) {
        wait_ms = 0;
    }
    const int64_t handled = wait_and_dispatch(ctx, wait_ms);

    /* Promise continuations of the callbacks (e.g. a resolved socket promise). */
    if (handled > 0 && JS_IsJobPending(rt) != 0) {
        qjs_run_jobs(ctx);
    }
    g_in_step = false;
    return (ran || handled > 0) ? 1 : 0;
}

int qjs_loop_run(JSContext* ctx) {
    g_events_ctx = ctx;
    qjs_run_jobs(ctx);
    if (qjs_loop_main_failed(ctx)) {
        return QJS_EXIT_EXCEPTION;
    }
    for (;;) {
        const int r = qjs_loop_step(ctx, -1);
        if (qjs_loop_main_failed(ctx)) {
            return QJS_EXIT_EXCEPTION;
        }
        if (r < 0) {
            break;   /* no jobs, no timers, no open windows, no event sources */
        }
    }
    return g_failed ? QJS_EXIT_EXCEPTION : QJS_EXIT_OK;
}

__attribute__((noreturn)) void qjs_exit(int code) {
    fflush(NULL);
    exit(code);
    ttos_exit(code);
}
