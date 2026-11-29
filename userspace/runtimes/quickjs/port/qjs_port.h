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

/* ---- implemented by wm (mod_tt_ui.c) ------------------------------------------ */

/* Fills the plain object ns with the tt_ui API (spec §7.11). 0 = ok,
 * -1 = exception pending in ctx. Called exactly once per process. */
int     qjs_tt_ui_init(JSContext* ctx, JSValue ns);

/* Number of tt_ui windows of this process that are still open. */
int     qjs_tt_ui_open_windows(void);

#endif /* TTOS_QJS_PORT_H */
