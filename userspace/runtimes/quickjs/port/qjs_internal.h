/* TTOS 1.0 - QuickJS port, internal declarations of the sched_abi files
 * (main.c, alloc.c, loop.c, globals.c, loader.c, mod_ttos.c, mod_socket.c).
 * Spec rev 5 §7.9, rev 6 §7.13.
 * Not part of the FROZEN contract (qjs_port.h); only included by those files. */
#ifndef TTOS_QJS_INTERNAL_H
#define TTOS_QJS_INTERNAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* The upstream header quickjs.h (pulled in by the FROZEN qjs_port.h) defines
 * static inline helpers that trigger -Wunused-parameter and
 * -Wcast-function-type-mismatch. Port sources must build without -Wno-...
 * flags (spec §2.2), so the diagnostics are silenced only for the upstream
 * header itself; all port code below stays fully checked. */
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-parameter"
#pragma clang diagnostic ignored "-Wcast-function-type-mismatch"
#include "quickjs.h"
#pragma clang diagnostic pop

#include "qjs_port.h"
#include "ts_strip.h"

#define QJS_STACK_SIZE      (1024u * 1024u)          /* spec §7.9.5 */
#define QJS_MAX_STACK_SIZE  (768u * 1024u)           /* JS_SetMaxStackSize */
#define QJS_MEMORY_LIMIT    (64u * 1024u * 1024u)    /* JS_SetMemoryLimit (§7.9.6) */
#define QJS_MAX_TIMERS      64                       /* spec §7.9.7 */
#define QJS_LINE_MAX        1024                     /* console line input */

/* ---- alloc.c ---------------------------------------------------------------- */

/* JSMallocFunctions for JS_NewRuntime2 (spec §7.9.6). */
extern const JSMallocFunctions qjs_malloc_funcs;

/* ---- output & input helpers (globals.c) -------------------------------------- */

/* Writes all bytes to fd (1 or 2); stops silently on a kernel error. */
void qjs_write_all(int fd, const char* data, size_t len);
void qjs_write_str(int fd, const char* s);

/* Reads one line from fd 0 without '\n' ('\r' is dropped, overlong lines are
 * truncated). Returns the length (0 = empty line), -1 on EOF / no console. */
int64_t qjs_read_line(char* buf, size_t cap);

/* Growable byte buffer (libttos malloc). On allocation failure `oom` is set and
 * further appends are ignored. */
typedef struct qjs_dbuf {
    char*  data;
    size_t len;
    size_t cap;
    bool   oom;
} qjs_dbuf_t;

void qjs_dbuf_init(qjs_dbuf_t* b);
void qjs_dbuf_free(qjs_dbuf_t* b);
void qjs_dbuf_put(qjs_dbuf_t* b, const char* data, size_t len);
void qjs_dbuf_puts(qjs_dbuf_t* b, const char* s);
void qjs_dbuf_putc(qjs_dbuf_t* b, char c);

/* Appends v formatted after spec §7.9.8. raw_top: top-level strings without
 * quotes (console.*) or quoted (REPL results). Never leaves an exception. */
void qjs_format_value(JSContext* ctx, JSValueConst v, qjs_dbuf_t* out, bool raw_top);

/* Installs console, print, scriptArgs, timers, queueMicrotask and the globals
 * ttos / tt_ui (spec §7.9.8). 0 = ok, -1 = exception pending. */
int qjs_globals_init(JSContext* ctx, JSValueConst script_args,
                     JSValueConst ttos_ns, JSValueConst tt_ui_ns);

/* ---- loop.c ------------------------------------------------------------------- */

/* Installs the host promise rejection tracker. */
void qjs_loop_init(JSRuntime* rt);

/* Registers the evaluation promise of the main module: its rejection ends the
 * program with exit code 1 (spec §7.9.3) instead of an "in promise" report. */
void qjs_loop_set_main_promise(JSContext* ctx, JSValueConst promise);

/* Returns true (and reports the reason) if the main module promise is rejected. */
bool qjs_loop_main_failed(JSContext* ctx);

/* Runs the event loop of spec §7.9.7 / rev 9 §7.25 and returns the exit code (0 or 1). */
int qjs_loop_run(JSContext* ctx);

/* Context passed to event source callbacks that run outside the loop
 * (qjs_cancel_event_sources_for). Set once after JS_NewContext. */
void qjs_loop_bind_context(JSContext* ctx);

/* REPL: polls all event sources once without waiting and runs the callbacks of
 * ready or expired sources (spec rev 9 §7.25). */
void qjs_events_dispatch_nowait(JSContext* ctx);

/* Prints v to fd 2 after spec §7.9.7 with an optional prefix (e.g.
 * "Uncaught (in promise) "). Does not touch the pending exception. */
void qjs_report_value(JSContext* ctx, JSValueConst v, const char* prefix);

/* Marks the run as failed (exit code 1 at the end, e.g. an exception in a timer). */
void qjs_loop_mark_failed(void);

/* setTimeout/setInterval: returns the id >= 1, or -1 with a pending exception
 * (RangeError when QJS_MAX_TIMERS timers are active). */
int64_t qjs_timer_create(JSContext* ctx, JSValueConst fn, int64_t delay_ms, bool repeat,
                         int argc, JSValueConst* argv);
void    qjs_timer_clear(JSContext* ctx, int64_t id);

/* ---- loader.c ------------------------------------------------------------------ */

/* Installs the module normalizer and loader (spec §7.9.9). */
void qjs_loader_install(JSRuntime* rt);

/* Registers the native ES module `name` exporting every own property of obj and
 * `default` (= obj). obj must be filled already. 0 = ok, -1 = exception pending. */
int qjs_loader_register_native(JSContext* ctx, const char* name, JSValueConst obj);

/* Creates and registers the native ES module "socket" (mod_socket.c, spec rev 6
 * §7.13). 0 = ok, -1 = exception pending. */
int qjs_loader_register_socket(JSContext* ctx);

/* Textual path normalization: `path` relative to `base_dir` (absolute) unless it
 * starts with '/'; resolves ".", ".." (not above "/") and "//". Result has no
 * trailing '/' (except "/"). false if the result does not fit into cap bytes. */
bool qjs_path_normalize(const char* base_dir, const char* path, char* out, size_t cap);

/* Case-insensitive check of a file name extension (ext includes the dot). */
bool qjs_has_ext(const char* path, const char* ext);

/* Reads a whole file (<= TTOS_FILE_MAX) into a malloc buffer with a trailing NUL.
 * Returns 0 or a negative TTOS_ERR_* code. */
int64_t qjs_read_file(const char* path, char** out, size_t* out_len);

/* Strips TypeScript in place into a new malloc buffer (len + 1 bytes).
 * 0 = ok, -1 = strip error (err filled), -2 = out of memory. */
int qjs_ts_strip_alloc(const char* src, size_t len, char** out, ts_strip_error_t* err);

/* Loads and runs the main file (spec §7.9.3) including the event loop.
 * Returns the process exit code. */
int qjs_run_main_file(JSContext* ctx, const char* abs_path);

/* ---- mod_ttos.c ----------------------------------------------------------------- */

/* Fills ns with the module ttos (spec §7.9.10); argv is the scriptArgs array.
 * 0 = ok, -1 = exception pending. */
int qjs_ttos_init(JSContext* ctx, JSValueConst ns, JSValueConst argv);

/* Helpers shared by the native modules of this port. */
JSValue qjs_new_function(JSContext* ctx, JSCFunction* fn, const char* name, int length);
int     qjs_set_function(JSContext* ctx, JSValueConst obj, const char* name,
                         JSCFunction* fn, int length);

/* ---- mod_socket.c (spec rev 6 §7.13) --------------------------------------------- */

/* Fills ns with the native ES module "socket" (functions connect, listen, udp,
 * resolve, ping and the classes TcpSocket, TcpServer, UdpSocket).
 * 0 = ok, -1 = exception pending. Called exactly once per process. */
int     qjs_socket_init(JSContext* ctx, JSValueConst ns);

/* Network helpers shared by mod_socket.c and mod_ttos.c. */
int64_t qjs_net_resolve_host(const char* host, uint8_t out[4]);   /* dotted or DNS (5000 ms) */
JSValue qjs_new_ipv4_string(JSContext* ctx, const uint8_t addr[4]);
JSValue qjs_new_string_lossy(JSContext* ctx, const uint8_t* data, size_t len); /* bad UTF-8 -> U+FFFD */
/* ping(host, timeout_ms=2000) -> rtt ms (ttos.ping and socket.ping). */
JSValue qjs_net_ping_value(JSContext* ctx, int argc, JSValueConst* argv, const char* what);

#endif /* TTOS_QJS_INTERNAL_H */
