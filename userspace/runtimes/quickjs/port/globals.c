/* TTOS 1.0 - QuickJS port: global objects and value formatting (spec rev 5 §7.9.8).
 *
 * console.log/info/debug (fd 1), console.warn/error (fd 2), print, scriptArgs,
 * setTimeout/setInterval/clearTimeout/clearInterval, queueMicrotask (the pinned
 * QuickJS has none of its own) and the globals ttos / tt_ui.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ttos.h"
#include "qjs_internal.h"

#define FORMAT_MAX_DEPTH  2     /* deeper containers -> [Array] / [Object] */
#define FORMAT_MAX_ITEMS  100   /* more -> "... <n> more items" */
#define FORMAT_MAX_NEST   (FORMAT_MAX_DEPTH + 2)

/* ---- output / input --------------------------------------------------------- */

void qjs_write_all(int fd, const char* data, size_t len) {
    size_t off = 0;
    while (off < len) {
        int64_t r = ttos_write(fd, data + off, len - off);
        if (r <= 0) {
            break;
        }
        off += (size_t)r;
    }
}

void qjs_write_str(int fd, const char* s) {
    qjs_write_all(fd, s, strlen(s));
}

int64_t qjs_read_line(char* buf, size_t cap) {
    if (!buf || cap == 0) {
        return -1;
    }
    fflush(stdout);
    size_t pos = 0;
    bool got_any = false;
    for (;;) {
        char c = 0;
        int64_t r = ttos_read(TTOS_FD_STDIN, &c, 1);
        if (r <= 0) {
            buf[pos] = '\0';
            return got_any ? (int64_t)pos : -1;
        }
        got_any = true;
        if (c == '\n') {
            buf[pos] = '\0';
            return (int64_t)pos;
        }
        if (c == '\r') {
            continue;
        }
        if (pos + 1u < cap) {
            buf[pos++] = c;
        }
    }
}

/* ---- dynamic buffer ------------------------------------------------------------ */

void qjs_dbuf_init(qjs_dbuf_t* b) {
    b->data = NULL;
    b->len = 0;
    b->cap = 0;
    b->oom = false;
}

void qjs_dbuf_free(qjs_dbuf_t* b) {
    free(b->data);
    qjs_dbuf_init(b);
}

void qjs_dbuf_put(qjs_dbuf_t* b, const char* data, size_t len) {
    if (b->oom || len == 0) {
        return;
    }
    if (b->len + len + 1u > b->cap) {
        size_t ncap = b->cap ? b->cap : 128u;
        while (ncap < b->len + len + 1u) {
            ncap *= 2u;
        }
        char* nd = (char*)realloc(b->data, ncap);
        if (!nd) {
            b->oom = true;
            return;
        }
        b->data = nd;
        b->cap = ncap;
    }
    memcpy(b->data + b->len, data, len);
    b->len += len;
    b->data[b->len] = '\0';
}

void qjs_dbuf_puts(qjs_dbuf_t* b, const char* s) {
    qjs_dbuf_put(b, s, strlen(s));
}

void qjs_dbuf_putc(qjs_dbuf_t* b, char c) {
    qjs_dbuf_put(b, &c, 1);
}

/* ---- value formatting (§7.9.8) ------------------------------------------------- */

typedef struct fmt_state {
    JSContext*  ctx;
    qjs_dbuf_t* out;
    void*       ancestors[FORMAT_MAX_NEST + 1];
    int         nest;
} fmt_state_t;

static void clear_exception(JSContext* ctx) {
    JSValue e = JS_GetException(ctx);
    JS_FreeValue(ctx, e);
}

static void put_tostring(fmt_state_t* st, JSValueConst v) {
    size_t len = 0;
    const char* s = JS_ToCStringLen(st->ctx, &len, v);
    if (!s) {
        clear_exception(st->ctx);
        qjs_dbuf_puts(st->out, "[object]");
        return;
    }
    qjs_dbuf_put(st->out, s, len);
    JS_FreeCString(st->ctx, s);
}

static void put_quoted(qjs_dbuf_t* out, const char* s, size_t len) {
    static const char hex[] = "0123456789abcdef";
    qjs_dbuf_putc(out, '"');
    for (size_t i = 0; i < len; ++i) {
        unsigned char c = (unsigned char)s[i];
        switch (c) {
            case '"':  qjs_dbuf_puts(out, "\\\""); break;
            case '\\': qjs_dbuf_puts(out, "\\\\"); break;
            case '\n': qjs_dbuf_puts(out, "\\n"); break;
            case '\r': qjs_dbuf_puts(out, "\\r"); break;
            case '\t': qjs_dbuf_puts(out, "\\t"); break;
            case '\b': qjs_dbuf_puts(out, "\\b"); break;
            case '\f': qjs_dbuf_puts(out, "\\f"); break;
            default:
                if (c < 0x20u || c == 0x7Fu) {
                    char esc[6] = { '\\', 'u', '0', '0', hex[c >> 4], hex[c & 15u] };
                    qjs_dbuf_put(out, esc, sizeof(esc));
                } else {
                    qjs_dbuf_putc(out, (char)c);
                }
                break;
        }
    }
    qjs_dbuf_putc(out, '"');
}

static void put_string_value(fmt_state_t* st, JSValueConst v, bool raw) {
    size_t len = 0;
    const char* s = JS_ToCStringLen(st->ctx, &len, v);
    if (!s) {
        clear_exception(st->ctx);
        qjs_dbuf_puts(st->out, raw ? "" : "\"\"");
        return;
    }
    if (raw) {
        qjs_dbuf_put(st->out, s, len);
    } else {
        put_quoted(st->out, s, len);
    }
    JS_FreeCString(st->ctx, s);
}

static bool is_identifier(const char* s, size_t len) {
    if (len == 0) {
        return false;
    }
    for (size_t i = 0; i < len; ++i) {
        unsigned char c = (unsigned char)s[i];
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == '$' ||
                  (i > 0 && c >= '0' && c <= '9');
        if (!ok) {
            return false;
        }
    }
    return true;
}

/* "[object X]" of Object.prototype.toString, written into buf. */
static bool object_tag(JSContext* ctx, JSValueConst v, char* buf, size_t cap) {
    buf[0] = '\0';
    JSValue global = JS_GetGlobalObject(ctx);
    JSValue object = JS_GetPropertyStr(ctx, global, "Object");
    JSValue proto = JS_GetPropertyStr(ctx, object, "prototype");
    JSValue tostr = JS_GetPropertyStr(ctx, proto, "toString");
    JSValue res = JS_Call(ctx, tostr, v, 0, NULL);
    bool ok = false;
    if (!JS_IsException(res)) {
        const char* s = JS_ToCString(ctx, res);
        if (s) {
            strlcpy(buf, s, cap);
            JS_FreeCString(ctx, s);
            ok = true;
        }
    }
    if (!ok) {
        clear_exception(ctx);
    }
    JS_FreeValue(ctx, res);
    JS_FreeValue(ctx, tostr);
    JS_FreeValue(ctx, proto);
    JS_FreeValue(ctx, object);
    JS_FreeValue(ctx, global);
    return ok;
}

static void format_inner(fmt_state_t* st, JSValueConst v, int depth, bool raw);

static void put_symbol(fmt_state_t* st, JSValueConst v) {
    JSValue desc = JS_GetPropertyStr(st->ctx, v, "description");
    qjs_dbuf_puts(st->out, "Symbol(");
    if (JS_IsException(desc)) {
        clear_exception(st->ctx);
    } else if (!JS_IsUndefined(desc)) {
        put_string_value(st, desc, true);
    }
    qjs_dbuf_putc(st->out, ')');
    JS_FreeValue(st->ctx, desc);
}

static void put_function(fmt_state_t* st, JSValueConst v) {
    JSValue name = JS_GetPropertyStr(st->ctx, v, "name");
    size_t len = 0;
    const char* s = NULL;
    if (JS_IsException(name)) {
        clear_exception(st->ctx);
    } else if (JS_IsString(name)) {
        s = JS_ToCStringLen(st->ctx, &len, name);
        if (!s) {
            clear_exception(st->ctx);
        }
    }
    if (s && len > 0) {
        qjs_dbuf_puts(st->out, "[Function: ");
        qjs_dbuf_put(st->out, s, len);
        qjs_dbuf_putc(st->out, ']');
    } else {
        qjs_dbuf_puts(st->out, "[Function (anonymous)]");
    }
    if (s) {
        JS_FreeCString(st->ctx, s);
    }
    JS_FreeValue(st->ctx, name);
}

static void put_error(fmt_state_t* st, JSValueConst v) {
    JSContext* ctx = st->ctx;
    JSValue name = JS_GetPropertyStr(ctx, v, "name");
    JSValue msg = JS_GetPropertyStr(ctx, v, "message");
    JSValue stack = JS_GetPropertyStr(ctx, v, "stack");
    if (JS_IsException(name) || JS_IsException(msg) || JS_IsException(stack)) {
        clear_exception(ctx);
    }
    if (JS_IsException(name) || JS_IsUndefined(name)) {
        qjs_dbuf_puts(st->out, "Error");
    } else {
        put_string_value(st, name, true);
    }
    qjs_dbuf_puts(st->out, ": ");
    if (!JS_IsException(msg) && !JS_IsUndefined(msg)) {
        put_string_value(st, msg, true);
    }
    if (JS_IsString(stack)) {
        size_t len = 0;
        const char* s = JS_ToCStringLen(ctx, &len, stack);
        if (s) {
            while (len > 0 && (s[len - 1] == '\n' || s[len - 1] == '\r')) {
                --len;
            }
            if (len > 0) {
                qjs_dbuf_putc(st->out, '\n');
                qjs_dbuf_put(st->out, s, len);
            }
            JS_FreeCString(ctx, s);
        } else {
            clear_exception(ctx);
        }
    }
    JS_FreeValue(ctx, name);
    JS_FreeValue(ctx, msg);
    JS_FreeValue(ctx, stack);
}

static bool is_ancestor(const fmt_state_t* st, void* p) {
    for (int i = 0; i < st->nest; ++i) {
        if (st->ancestors[i] == p) {
            return true;
        }
    }
    return false;
}

static void put_array(fmt_state_t* st, JSValueConst v, int depth) {
    JSContext* ctx = st->ctx;
    JSValue lenv = JS_GetPropertyStr(ctx, v, "length");
    int64_t len = 0;
    if (JS_IsException(lenv) || JS_ToInt64(ctx, &len, lenv) < 0) {
        clear_exception(ctx);
        len = 0;
    }
    JS_FreeValue(ctx, lenv);
    if (len <= 0) {
        qjs_dbuf_puts(st->out, "[]");
        return;
    }
    qjs_dbuf_puts(st->out, "[ ");
    int64_t shown = len > FORMAT_MAX_ITEMS ? FORMAT_MAX_ITEMS : len;
    for (int64_t i = 0; i < shown; ++i) {
        if (i > 0) {
            qjs_dbuf_puts(st->out, ", ");
        }
        JSValue el = JS_GetPropertyUint32(ctx, v, (uint32_t)i);
        if (JS_IsException(el)) {
            clear_exception(ctx);
            qjs_dbuf_puts(st->out, "?");
        } else {
            format_inner(st, el, depth + 1, false);
        }
        JS_FreeValue(ctx, el);
    }
    if (len > shown) {
        char tail[48];
        snprintf(tail, sizeof(tail), ", ... %lld more items", (long long)(len - shown));
        qjs_dbuf_puts(st->out, tail);
    }
    qjs_dbuf_puts(st->out, " ]");
}

static void put_object(fmt_state_t* st, JSValueConst v, int depth) {
    JSContext* ctx = st->ctx;
    JSPropertyEnum* tab = NULL;
    uint32_t count = 0;
    if (JS_GetOwnPropertyNames(ctx, &tab, &count, v, JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY) < 0) {
        clear_exception(ctx);
        qjs_dbuf_puts(st->out, "{}");
        return;
    }
    if (count == 0) {
        qjs_dbuf_puts(st->out, "{}");
    } else {
        qjs_dbuf_puts(st->out, "{ ");
        uint32_t shown = count > FORMAT_MAX_ITEMS ? FORMAT_MAX_ITEMS : count;
        for (uint32_t i = 0; i < shown; ++i) {
            if (i > 0) {
                qjs_dbuf_puts(st->out, ", ");
            }
            const char* key = JS_AtomToCString(ctx, tab[i].atom);
            if (key) {
                size_t klen = strlen(key);
                if (is_identifier(key, klen)) {
                    qjs_dbuf_put(st->out, key, klen);
                } else {
                    put_quoted(st->out, key, klen);
                }
                JS_FreeCString(ctx, key);
            } else {
                clear_exception(ctx);
                qjs_dbuf_puts(st->out, "?");
            }
            qjs_dbuf_puts(st->out, ": ");
            JSValue val = JS_GetProperty(ctx, v, tab[i].atom);
            if (JS_IsException(val)) {
                clear_exception(ctx);
                qjs_dbuf_puts(st->out, "?");
            } else {
                format_inner(st, val, depth + 1, false);
            }
            JS_FreeValue(ctx, val);
        }
        if (count > shown) {
            char tail[48];
            snprintf(tail, sizeof(tail), ", ... %u more items", (unsigned)(count - shown));
            qjs_dbuf_puts(st->out, tail);
        }
        qjs_dbuf_puts(st->out, " }");
    }
    for (uint32_t i = 0; i < count; ++i) {
        JS_FreeAtom(ctx, tab[i].atom);
    }
    js_free(ctx, tab);
}

static void put_date(fmt_state_t* st, JSValueConst v) {
    JSValue fn = JS_GetPropertyStr(st->ctx, v, "toISOString");
    JSValue res = JS_IsException(fn) ? JS_EXCEPTION : JS_Call(st->ctx, fn, v, 0, NULL);
    if (JS_IsException(res)) {
        clear_exception(st->ctx);
        qjs_dbuf_puts(st->out, "Invalid Date");
    } else {
        put_string_value(st, res, true);
    }
    JS_FreeValue(st->ctx, res);
    JS_FreeValue(st->ctx, fn);
}

static void format_inner(fmt_state_t* st, JSValueConst v, int depth, bool raw) {
    JSContext* ctx = st->ctx;
    if (JS_IsString(v)) {
        put_string_value(st, v, raw);
        return;
    }
    if (JS_IsSymbol(v)) {
        put_symbol(st, v);
        return;
    }
    if (JS_IsBigInt(ctx, v)) {
        put_tostring(st, v);
        qjs_dbuf_putc(st->out, 'n');
        return;
    }
    if (!JS_IsObject(v)) {
        /* numbers (ToString), booleans, null, undefined */
        put_tostring(st, v);
        return;
    }
    if (JS_IsFunction(ctx, v)) {
        put_function(st, v);
        return;
    }
    if (JS_IsError(ctx, v)) {
        put_error(st, v);
        return;
    }

    void* self = JS_VALUE_GET_PTR(v);
    int is_array = JS_IsArray(ctx, v);
    if (is_array < 0) {
        clear_exception(ctx);
        is_array = 0;
    }
    char tag[64];
    bool plain = false;
    if (!is_array) {
        if (!object_tag(ctx, v, tag, sizeof(tag))) {
            strlcpy(tag, "[object Object]", sizeof(tag));
        }
        if (strcmp(tag, "[object Date]") == 0) {
            put_date(st, v);
            return;
        }
        plain = strcmp(tag, "[object Object]") == 0;
        if (!plain) {
            qjs_dbuf_puts(st->out, tag);
            return;
        }
    }
    if (is_ancestor(st, self)) {
        qjs_dbuf_puts(st->out, "[Circular]");
        return;
    }
    if (depth > FORMAT_MAX_DEPTH || st->nest >= FORMAT_MAX_NEST) {
        qjs_dbuf_puts(st->out, is_array ? "[Array]" : "[Object]");
        return;
    }
    st->ancestors[st->nest++] = self;
    if (is_array) {
        put_array(st, v, depth);
    } else {
        put_object(st, v, depth);
    }
    st->nest--;
}

void qjs_format_value(JSContext* ctx, JSValueConst v, qjs_dbuf_t* out, bool raw_top) {
    fmt_state_t st;
    memset(&st, 0, sizeof(st));
    st.ctx = ctx;
    st.out = out;
    format_inner(&st, v, 0, raw_top);
}

/* ---- console / print ------------------------------------------------------------ */

static JSValue print_args(JSContext* ctx, int fd, int argc, JSValueConst* argv) {
    qjs_dbuf_t b;
    qjs_dbuf_init(&b);
    for (int i = 0; i < argc; ++i) {
        if (i > 0) {
            qjs_dbuf_putc(&b, ' ');
        }
        qjs_format_value(ctx, argv[i], &b, true);
    }
    qjs_dbuf_putc(&b, '\n');
    if (b.oom) {
        qjs_dbuf_free(&b);
        return JS_ThrowOutOfMemory(ctx);
    }
    qjs_write_all(fd, b.data, b.len);
    qjs_dbuf_free(&b);
    return JS_UNDEFINED;
}

static JSValue js_console_out(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    (void)this_val;
    return print_args(ctx, TTOS_FD_STDOUT, argc, argv);
}

static JSValue js_console_err(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    (void)this_val;
    return print_args(ctx, TTOS_FD_STDERR, argc, argv);
}

/* ---- timers ------------------------------------------------------------------------ */

static JSValue timer_start(JSContext* ctx, int argc, JSValueConst* argv, bool repeat) {
    if (argc < 1 || !JS_IsFunction(ctx, argv[0])) {
        return JS_ThrowTypeError(ctx, "%s: Funktion erwartet", repeat ? "setInterval" : "setTimeout");
    }
    int64_t delay = 0;
    if (argc >= 2 && !JS_IsUndefined(argv[1])) {
        double d = 0.0;
        if (JS_ToFloat64(ctx, &d, argv[1]) < 0) {
            return JS_EXCEPTION;
        }
        if (d != d || d < 0.0) {
            d = 0.0;
        }
        if (d > 2147483647.0) {
            d = 2147483647.0;   /* ~24.8 days, like browsers */
        }
        delay = (int64_t)d;
    }
    int extra = argc > 2 ? argc - 2 : 0;
    int64_t id = qjs_timer_create(ctx, argv[0], delay, repeat, extra, extra ? argv + 2 : NULL);
    if (id < 0) {
        return JS_EXCEPTION;
    }
    return JS_NewInt64(ctx, id);
}

static JSValue js_set_timeout(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    (void)this_val;
    return timer_start(ctx, argc, argv, false);
}

static JSValue js_set_interval(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    (void)this_val;
    return timer_start(ctx, argc, argv, true);
}

static JSValue js_clear_timer(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    (void)this_val;
    if (argc >= 1 && JS_IsNumber(argv[0])) {
        double d = 0.0;
        if (JS_ToFloat64(ctx, &d, argv[0]) < 0) {
            return JS_EXCEPTION;
        }
        if (d >= 1.0 && d < 9007199254740992.0) {
            qjs_timer_clear(ctx, (int64_t)d);
        }
    }
    return JS_UNDEFINED;
}

static JSValue microtask_job(JSContext* ctx, int argc, JSValueConst* argv) {
    if (argc < 1) {
        return JS_UNDEFINED;
    }
    JSValue r = JS_Call(ctx, argv[0], JS_UNDEFINED, 0, NULL);
    if (JS_IsException(r)) {
        return JS_EXCEPTION;
    }
    JS_FreeValue(ctx, r);
    return JS_UNDEFINED;
}

static JSValue js_queue_microtask(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    (void)this_val;
    if (argc < 1 || !JS_IsFunction(ctx, argv[0])) {
        return JS_ThrowTypeError(ctx, "queueMicrotask: Funktion erwartet");
    }
    if (JS_EnqueueJob(ctx, microtask_job, 1, argv) < 0) {
        return JS_EXCEPTION;
    }
    return JS_UNDEFINED;
}

/* ---- helpers shared with mod_ttos.c ------------------------------------------------- */

JSValue qjs_new_function(JSContext* ctx, JSCFunction* fn, const char* name, int length) {
    return JS_NewCFunction2(ctx, fn, name, length, JS_CFUNC_generic, 0);
}

int qjs_set_function(JSContext* ctx, JSValueConst obj, const char* name, JSCFunction* fn, int length) {
    JSValue f = qjs_new_function(ctx, fn, name, length);
    if (JS_IsException(f)) {
        return -1;
    }
    return JS_DefinePropertyValueStr(ctx, obj, name, f, JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE) < 0 ? -1 : 0;
}

int qjs_globals_init(JSContext* ctx, JSValueConst script_args, JSValueConst ttos_ns, JSValueConst tt_ui_ns) {
    JSValue global = JS_GetGlobalObject(ctx);
    int rc = -1;

    JSValue console = JS_NewObject(ctx);
    if (JS_IsException(console)) {
        goto out;
    }
    if (qjs_set_function(ctx, console, "log", js_console_out, 0) < 0 ||
        qjs_set_function(ctx, console, "info", js_console_out, 0) < 0 ||
        qjs_set_function(ctx, console, "debug", js_console_out, 0) < 0 ||
        qjs_set_function(ctx, console, "warn", js_console_err, 0) < 0 ||
        qjs_set_function(ctx, console, "error", js_console_err, 0) < 0) {
        JS_FreeValue(ctx, console);
        goto out;
    }
    if (JS_DefinePropertyValueStr(ctx, global, "console", console,
                                  JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE) < 0) {
        goto out;
    }
    if (qjs_set_function(ctx, global, "print", js_console_out, 0) < 0 ||
        qjs_set_function(ctx, global, "setTimeout", js_set_timeout, 2) < 0 ||
        qjs_set_function(ctx, global, "setInterval", js_set_interval, 2) < 0 ||
        qjs_set_function(ctx, global, "clearTimeout", js_clear_timer, 1) < 0 ||
        qjs_set_function(ctx, global, "clearInterval", js_clear_timer, 1) < 0) {
        goto out;
    }
    JSValue existing = JS_GetPropertyStr(ctx, global, "queueMicrotask");
    if (JS_IsException(existing)) {
        goto out;
    }
    bool have_qm = JS_IsFunction(ctx, existing);
    JS_FreeValue(ctx, existing);
    if (!have_qm && qjs_set_function(ctx, global, "queueMicrotask", js_queue_microtask, 1) < 0) {
        goto out;
    }
    if (JS_DefinePropertyValueStr(ctx, global, "scriptArgs", JS_DupValue(ctx, script_args),
                                  JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE) < 0 ||
        JS_DefinePropertyValueStr(ctx, global, "ttos", JS_DupValue(ctx, ttos_ns),
                                  JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE) < 0 ||
        JS_DefinePropertyValueStr(ctx, global, "tt_ui", JS_DupValue(ctx, tt_ui_ns),
                                  JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE) < 0) {
        goto out;
    }
    rc = 0;
out:
    JS_FreeValue(ctx, global);
    return rc;
}
