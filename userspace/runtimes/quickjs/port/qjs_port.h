/* TTOS 1.0 - QuickJS port internal interface (spec rev 5 §7.9.2). FROZEN. */
#ifndef TTOS_QJS_PORT_H
#define TTOS_QJS_PORT_H

#include <stdbool.h>
#include <stdint.h>
#include "quickjs.h"

#define QJS_TTOS_VERSION     "2025-04-26"

#define QJS_EXIT_OK          0   /* normal end                                    */
#define QJS_EXIT_EXCEPTION   1   /* uncaught exception / unhandled rejection      */
#define QJS_EXIT_USAGE       2   /* bad arguments, script not readable            */
#define QJS_EXIT_NOMEM       3   /* stack, heap or runtime could not be created   */
#define QJS_EXIT_TYPESCRIPT  4   /* ts_strip rejected the source (spec §7.10)     */

/* ---- implemented by sched_abi (stack.S, main.c, loop.c, mod_ttos.c) ---------- */

/* Calls fn(arg) on the stack whose highest address is stack_top (16-byte aligned)
 * and returns its result on the original stack. */
int     qjs_call_on_stack(void* stack_top, int (*fn)(void* arg), void* arg);

/* Prints the pending exception of ctx to fd 2 (spec §7.9.7) and clears it. */
void    qjs_report_exception(JSContext* ctx);

/* Throws a ttos.OSError for a negative TTOS_ERR_* code. Always returns JS_EXCEPTION. */
JSValue qjs_throw_oserror(JSContext* ctx, int64_t ttos_err);

/* Runs all pending promise jobs; exceptions are reported and do not stop the loop. */
void    qjs_run_jobs(JSContext* ctx);

/* Milliseconds until the next JS timer (setTimeout/setInterval) is due:
 * 0 = due now, -1 = no active JS timer. */
int64_t qjs_next_timer_ms(void);

/* Calls every JS timer that is due (each at most once per call). */
void    qjs_run_due_timers(JSContext* ctx);

/* Flushes stdio and terminates the process with code. Never returns. */
__attribute__((noreturn)) void qjs_exit(int code);

/* ---- event sources of the main loop (spec rev 9 §7.25, sched_abi loop.c) ------- */
#define QJS_MAX_EVENT_SOURCES  24
#define QJS_EV_TIMEOUT   0x100u   /* revents: deadline reached                        */
#define QJS_EV_CANCEL    0x200u   /* revents: cancelled (socket closed)               */

/* One-shot: the source is removed before cb runs. revents = TTOS_POLL_* bits,
 * QJS_EV_TIMEOUT or QJS_EV_CANCEL. */
typedef void (*qjs_event_fn)(JSContext* ctx, int id, uint32_t revents, void* opaque);

/* kind = TTOS_POLL_SOCKET / _AI, events = TTOS_POLL_IN / _OUT,
 * deadline_ms = absolute uptime or -1. Returns id >= 1 or -1 (table full). */
int     qjs_add_event_source(uint32_t kind, int64_t handle, uint32_t events,
                             int64_t deadline_ms, qjs_event_fn cb, void* opaque);
void    qjs_remove_event_source(int id);
/* Calls cb with QJS_EV_CANCEL for every source of handle (before NET_CLOSE). */
void    qjs_cancel_event_sources_for(int64_t handle);

/* One iteration of the main loop for blocking callers such as tt_ui Window.run()
 * (spec rev 10 §7.32): runs jobs and due JS timers, waits at most max_wait_ms
 * (-1 = until something happens) on TT-UI windows/timers, JS timers and event
 * sources, dispatches what became ready. Returns 1 if anything ran, 0 on timeout,
 * -1 if nothing is left to wait for. Not from a callback of the loop itself. */
int     qjs_loop_step(JSContext* ctx, int64_t max_wait_ms);

/* ---- implemented by wm (mod_tt_ui.c) ------------------------------------------ */

/* Fills the plain object ns with the tt_ui API (spec §7.11). 0 = ok,
 * -1 = exception pending in ctx. Called exactly once per process. */
int     qjs_tt_ui_init(JSContext* ctx, JSValue ns);

/* Number of tt_ui windows of this process that are still open. */
int     qjs_tt_ui_open_windows(void);

#endif /* TTOS_QJS_PORT_H */
