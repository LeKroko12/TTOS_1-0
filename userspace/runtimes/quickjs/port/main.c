/* TTOS 1.0 - QuickJS port: entry point /bin/qjs.elf (spec rev 5 §7.9.3, §7.9.5, §7.9.11).
 *
 *   qjs <file> [args...]                 run a script / ES module (.ts is stripped)
 *   qjs                                  REPL
 *   qjs --version                        "QuickJS 2025-04-26 (TTOS)"
 *   qjs --strip <file.ts>                print the strip result
 *   qjs --strip-check <in.ts> <exp.js>   strip test helper (spec §7.10.6)
 *
 * The very first memory request of the process is the 1-MiB JS stack
 * (ttos_mmap_anon, lowest address of the anonymous region, nothing mapped below:
 * an overflow faults instead of corrupting memory). Everything else runs on it.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ttos.h"
#include "qjs_internal.h"

typedef struct qjs_args {
    int    argc;
    char** argv;
} qjs_args_t;

static void write_err3(const char* a, const char* b, const char* c) {
    qjs_write_str(TTOS_FD_STDERR, a);
    qjs_write_str(TTOS_FD_STDERR, b);
    qjs_write_str(TTOS_FD_STDERR, c);
}

static void report_nomem(void) {
    qjs_write_str(TTOS_FD_STDERR, "qjs: kein Speicher\n");
}

static void report_read_error(const char* path, int64_t rc) {
    qjs_write_str(TTOS_FD_STDERR, "qjs: ");
    qjs_write_str(TTOS_FD_STDERR, path);
    qjs_write_str(TTOS_FD_STDERR, ": ");
    qjs_write_str(TTOS_FD_STDERR, ttos_strerror(rc));
    qjs_write_str(TTOS_FD_STDERR, "\n");
}

static void report_ts_error(const char* path, const ts_strip_error_t* err) {
    char line[TTOS_PATH_MAX + 160];
    snprintf(line, sizeof(line), "TypeScript: %s (%s:%u:%u)\n",
             err->reason ? err->reason : "Fehler", path,
             (unsigned)err->line, (unsigned)err->column);
    qjs_write_str(TTOS_FD_STDERR, line);
}

/* Main file path after spec §7.9.3: relative -> "/home/" prefix, textual "."/"..". */
static bool main_path(const char* arg, char* out, size_t cap) {
    return qjs_path_normalize("/home", arg, out, cap);
}

/* ---- --strip / --strip-check -------------------------------------------------- */

static int read_and_strip(const char* arg, char* path, size_t cap, char** src, size_t* len, char** out) {
    *src = NULL;
    *out = NULL;
    if (!main_path(arg, path, cap)) {
        report_read_error(arg, TTOS_ERR_NAMETOOLONG);
        return QJS_EXIT_USAGE;
    }
    int64_t rc = qjs_read_file(path, src, len);
    if (rc < 0) {
        report_read_error(path, rc);
        return QJS_EXIT_USAGE;
    }
    ts_strip_error_t err;
    int s = qjs_ts_strip_alloc(*src, *len, out, &err);
    if (s == -1) {
        report_ts_error(path, &err);
        return QJS_EXIT_TYPESCRIPT;
    }
    if (s != 0) {
        report_nomem();
        return QJS_EXIT_NOMEM;
    }
    return QJS_EXIT_OK;
}

static int cmd_strip(const char* arg) {
    char path[TTOS_PATH_MAX];
    char* src = NULL;
    char* out = NULL;
    size_t len = 0;
    int rc = read_and_strip(arg, path, sizeof(path), &src, &len, &out);
    if (rc == QJS_EXIT_OK) {
        qjs_write_all(TTOS_FD_STDOUT, out, len);
    }
    free(src);
    free(out);
    return rc;
}

static bool is_ws(char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

static int report_mismatch(size_t pos) {
    char line[64];
    snprintf(line, sizeof(line), "strip-check: Abweichung bei Byte %lu\n", (unsigned long)pos);
    qjs_write_str(TTOS_FD_STDERR, line);
    return QJS_EXIT_EXCEPTION;
}

static int cmd_strip_check(const char* in_arg, const char* exp_arg) {
    char in_path[TTOS_PATH_MAX];
    char exp_path[TTOS_PATH_MAX];
    char* src = NULL;
    char* out = NULL;
    char* exp = NULL;
    size_t len = 0;
    size_t exp_len = 0;
    int rc = read_and_strip(in_arg, in_path, sizeof(in_path), &src, &len, &out);
    if (rc != QJS_EXIT_OK) {
        goto done;
    }
    if (!main_path(exp_arg, exp_path, sizeof(exp_path))) {
        report_read_error(exp_arg, TTOS_ERR_NAMETOOLONG);
        rc = QJS_EXIT_USAGE;
        goto done;
    }
    int64_t r = qjs_read_file(exp_path, &exp, &exp_len);
    if (r < 0) {
        report_read_error(exp_path, r);
        rc = QJS_EXIT_USAGE;
        goto done;
    }

    /* (a) same length as the input (ts_strip guarantee, checked on the bytes) */
    size_t out_len = len;
    for (size_t i = 0; i < len; ++i) {
        if (out[i] == '\0') {
            out_len = i;
            break;
        }
    }
    if (out_len != len) {
        rc = report_mismatch(out_len);
        goto done;
    }
    /* (b) '\n' and '\r' at the same positions */
    for (size_t i = 0; i < len; ++i) {
        bool in_nl = src[i] == '\n' || src[i] == '\r';
        bool out_nl = out[i] == '\n' || out[i] == '\r';
        if (in_nl != out_nl || (in_nl && src[i] != out[i])) {
            rc = report_mismatch(i);
            goto done;
        }
    }
    /* (c) equal to the expectation after removing 0x20 0x09 0x0D 0x0A in both */
    size_t i = 0;
    size_t j = 0;
    for (;;) {
        while (i < len && is_ws(out[i])) {
            ++i;
        }
        while (j < exp_len && is_ws(exp[j])) {
            ++j;
        }
        if (i >= len || j >= exp_len) {
            break;
        }
        if (out[i] != exp[j]) {
            rc = report_mismatch(i);
            goto done;
        }
        ++i;
        ++j;
    }
    if (i < len || j < exp_len) {
        rc = report_mismatch(i);
        goto done;
    }
    rc = QJS_EXIT_OK;
done:
    free(src);
    free(out);
    free(exp);
    return rc;
}

/* ---- REPL (§7.9.11) --------------------------------------------------------------- */

/* true while (, [ or { are open outside strings, template literals and comments
 * (an unterminated template literal or block comment also continues the input). */
static bool repl_incomplete(const char* s, size_t len) {
    enum { MAX_NEST = 64 };
    char stack[MAX_NEST];     /* '(' '[' '{' or '`' (template) or '$' (template ${) */
    int sp = 0;
    int depth = 0;
    size_t i = 0;
    bool in_template = false;
    while (i < len) {
        char c = s[i];
        if (in_template) {
            if (c == '\\') {
                i += 2;
                continue;
            }
            if (c == '`') {
                in_template = false;
                if (sp > 0 && stack[sp - 1] == '`') {
                    --sp;
                }
            } else if (c == '$' && i + 1 < len && s[i + 1] == '{') {
                in_template = false;
                if (sp < MAX_NEST) {
                    stack[sp++] = '$';
                }
                ++i;
            }
            ++i;
            continue;
        }
        if (c == '/' && i + 1 < len && s[i + 1] == '/') {
            while (i < len && s[i] != '\n') {
                ++i;
            }
            continue;
        }
        if (c == '/' && i + 1 < len && s[i + 1] == '*') {
            i += 2;
            while (i + 1 < len && !(s[i] == '*' && s[i + 1] == '/')) {
                ++i;
            }
            if (i + 1 >= len) {
                return true;  /* open block comment */
            }
            i += 2;
            continue;
        }
        if (c == '"' || c == '\'') {
            ++i;
            while (i < len && s[i] != c && s[i] != '\n') {
                if (s[i] == '\\') {
                    ++i;
                }
                ++i;
            }
            ++i;
            continue;
        }
        if (c == '`') {
            in_template = true;
            if (sp < MAX_NEST) {
                stack[sp++] = '`';
            }
            ++i;
            continue;
        }
        if (c == '(' || c == '[' || c == '{') {
            ++depth;
            if (sp < MAX_NEST) {
                stack[sp++] = c;
            }
        } else if (c == ')' || c == ']' || c == '}') {
            if (depth > 0) {
                --depth;
            }
            if (sp > 0) {
                char top = stack[sp - 1];
                if (top == '$' && c == '}') {
                    --sp;
                    in_template = true;   /* back inside the template literal */
                } else if (top == '(' || top == '[' || top == '{') {
                    --sp;
                }
            }
        }
        ++i;
    }
    return depth > 0 || in_template || sp > 0;
}

static int run_repl(JSContext* ctx) {
    qjs_write_str(TTOS_FD_STDOUT, "QuickJS " QJS_TTOS_VERSION " on TTOS 1.0 (Ctrl+D to exit)\n");
    qjs_dbuf_t src;
    qjs_dbuf_init(&src);
    char line[QJS_LINE_MAX];
    for (;;) {
        qjs_write_str(TTOS_FD_STDOUT, src.len == 0 ? "> " : "... ");
        int64_t n = qjs_read_line(line, sizeof(line));
        if (n < 0) {
            qjs_write_str(TTOS_FD_STDOUT, "\n");
            break;
        }
        qjs_dbuf_put(&src, line, (size_t)n);
        qjs_dbuf_putc(&src, '\n');
        if (src.oom) {
            report_nomem();
            qjs_dbuf_free(&src);
            continue;
        }
        if (repl_incomplete(src.data, src.len)) {
            continue;
        }
        JSValue res = JS_Eval(ctx, src.data, src.len, "<repl>", JS_EVAL_TYPE_GLOBAL);
        qjs_dbuf_free(&src);
        if (JS_IsException(res)) {
            qjs_report_exception(ctx);
        } else {
            if (!JS_IsUndefined(res)) {
                qjs_dbuf_t out;
                qjs_dbuf_init(&out);
                qjs_format_value(ctx, res, &out, false);
                qjs_dbuf_putc(&out, '\n');
                if (out.oom) {
                    report_nomem();
                } else {
                    qjs_write_all(TTOS_FD_STDOUT, out.data, out.len);
                }
                qjs_dbuf_free(&out);
            }
            JS_FreeValue(ctx, res);
        }
        qjs_run_jobs(ctx);
        qjs_run_due_timers(ctx);
        qjs_events_dispatch_nowait(ctx);   /* promise sockets (spec rev 9 §7.25) */
        qjs_run_jobs(ctx);
    }
    qjs_dbuf_free(&src);
    return QJS_EXIT_OK;
}

/* ---- runtime ---------------------------------------------------------------------- */

static JSValue make_script_args(JSContext* ctx, const char* path, int argc, char** argv) {
    JSValue arr = JS_NewArray(ctx);
    if (JS_IsException(arr)) {
        return arr;
    }
    if (JS_SetPropertyUint32(ctx, arr, 0, JS_NewString(ctx, path)) < 0) {
        JS_FreeValue(ctx, arr);
        return JS_EXCEPTION;
    }
    for (int i = 0; i < argc; ++i) {
        if (JS_SetPropertyUint32(ctx, arr, (uint32_t)i + 1u, JS_NewString(ctx, argv[i])) < 0) {
            JS_FreeValue(ctx, arr);
            return JS_EXCEPTION;
        }
    }
    return arr;
}

/* Creates runtime + context with all globals and native modules, then runs
 * the script (path != NULL) or the REPL. */
static int run_js(const char* path, int extra_argc, char** extra_argv) {
    JSRuntime* rt = JS_NewRuntime2(&qjs_malloc_funcs, NULL);
    if (!rt) {
        report_nomem();
        return QJS_EXIT_NOMEM;
    }
    JS_SetMemoryLimit(rt, QJS_MEMORY_LIMIT);
    JS_SetMaxStackSize(rt, QJS_MAX_STACK_SIZE);
    JSContext* ctx = JS_NewContext(rt);
    if (!ctx) {
        report_nomem();
        return QJS_EXIT_NOMEM;
    }
    qjs_loop_init(rt);
    qjs_loop_bind_context(ctx);
    qjs_loader_install(rt);

    JSValue args = make_script_args(ctx, path ? path : "", extra_argc, extra_argv);
    JSValue ttos_ns = JS_NewObject(ctx);
    JSValue tt_ui_ns = JS_NewObject(ctx);
    if (JS_IsException(args) || JS_IsException(ttos_ns) || JS_IsException(tt_ui_ns)) {
        report_nomem();
        return QJS_EXIT_NOMEM;
    }
    if (qjs_ttos_init(ctx, ttos_ns, args) < 0 ||
        qjs_tt_ui_init(ctx, tt_ui_ns) < 0 ||
        qjs_globals_init(ctx, args, ttos_ns, tt_ui_ns) < 0 ||
        qjs_loader_register_native(ctx, "ttos", ttos_ns) < 0 ||
        qjs_loader_register_native(ctx, "tt_ui", tt_ui_ns) < 0 ||
        qjs_loader_register_socket(ctx) < 0) {
        qjs_report_exception(ctx);
        return QJS_EXIT_EXCEPTION;
    }
    JS_FreeValue(ctx, args);
    JS_FreeValue(ctx, ttos_ns);
    JS_FreeValue(ctx, tt_ui_ns);

    /* The process ends with qjs_exit; the kernel reclaims all memory, so the
     * runtime is not torn down (TT-UI windows may still reference JS objects). */
    return path ? qjs_run_main_file(ctx, path) : run_repl(ctx);
}

static int main_on_stack(void* opaque) {
    const qjs_args_t* a = (const qjs_args_t*)opaque;
    if (a->argc < 2) {
        return run_js(NULL, 0, NULL);
    }
    const char* first = a->argv[1];
    if (strncmp(first, "--", 2) == 0) {
        if (strcmp(first, "--version") == 0) {
            qjs_write_str(TTOS_FD_STDOUT, "QuickJS " QJS_TTOS_VERSION " (TTOS)\n");
            return QJS_EXIT_OK;
        }
        if (strcmp(first, "--strip") == 0) {
            if (a->argc != 3) {
                qjs_write_str(TTOS_FD_STDERR, "qjs: Aufruf: qjs --strip <datei.ts>\n");
                return QJS_EXIT_USAGE;
            }
            return cmd_strip(a->argv[2]);
        }
        if (strcmp(first, "--strip-check") == 0) {
            if (a->argc != 4) {
                qjs_write_str(TTOS_FD_STDERR, "qjs: Aufruf: qjs --strip-check <in.ts> <erwartet.js>\n");
                return QJS_EXIT_USAGE;
            }
            return cmd_strip_check(a->argv[2], a->argv[3]);
        }
        write_err3("qjs: unbekannte Option ", first, "\n");
        return QJS_EXIT_USAGE;
    }
    char path[TTOS_PATH_MAX];
    if (!main_path(first, path, sizeof(path))) {
        report_read_error(first, TTOS_ERR_NAMETOOLONG);
        return QJS_EXIT_USAGE;
    }
    return run_js(path, a->argc - 2, a->argv + 2);
}

int main(int argc, char** argv) {
    /* Spec §7.9.5: first memory request of the process. */
    void* stack = ttos_mmap_anon(QJS_STACK_SIZE);
    if (!stack) {
        report_nomem();
        return QJS_EXIT_NOMEM;
    }
    qjs_args_t a = { argc, argv };
    int rc = qjs_call_on_stack((char*)stack + QJS_STACK_SIZE, main_on_stack, &a);
    qjs_exit(rc);
}
