/* TTOS 1.0 - QuickJS port: module `ttos` for JavaScript (spec rev 5 §7.9.10,
 * network & AI bridge functions rev 6 §7.9, clipboard rev 7 §7.9).
 *
 * Mirrors the Python module ttos (spec §7.7) with snake_case names and adds
 * file helpers, readline, exit, argv, platform and the class ttos.OSError.
 * All syscall errors throw ttos.OSError (qjs_throw_oserror); wrong argument
 * types throw TypeError.
 */

#include <stdlib.h>
#include <string.h>

#include "ttos.h"
#include "qjs_internal.h"

static JSValue g_oserror_ctor = JS_UNDEFINED;   /* ttos.OSError */
static JSValue g_error_ctor = JS_UNDEFINED;     /* global Error */
static bool    g_oserror_ready;

/* ---- ttos.OSError ------------------------------------------------------------- */

static JSValue js_oserror_ctor(JSContext* ctx, JSValueConst new_target, int argc, JSValueConst* argv) {
    int64_t code = 0;
    if (argc >= 1 && !JS_IsUndefined(argv[0]) && JS_ToInt64(ctx, &code, argv[0]) < 0) {
        return JS_EXCEPTION;
    }
    JSValue msg;
    if (argc >= 2 && !JS_IsUndefined(argv[1])) {
        msg = JS_ToString(ctx, argv[1]);
    } else {
        msg = JS_NewString(ctx, ttos_strerror(code));
    }
    if (JS_IsException(msg)) {
        return JS_EXCEPTION;
    }
    JSValueConst target = JS_IsUndefined(new_target) ? (JSValueConst)g_oserror_ctor : new_target;
    JSValue obj = JS_CallConstructor2(ctx, g_error_ctor, target, 1, (JSValueConst*)&msg);
    JS_FreeValue(ctx, msg);
    if (JS_IsException(obj)) {
        return obj;
    }
    if (JS_DefinePropertyValueStr(ctx, obj, "code", JS_NewInt64(ctx, code),
                                  JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE | JS_PROP_ENUMERABLE) < 0) {
        JS_FreeValue(ctx, obj);
        return JS_EXCEPTION;
    }
    return obj;
}

static int oserror_init(JSContext* ctx, JSValueConst ns) {
    JSValue global = JS_GetGlobalObject(ctx);
    JSValue error = JS_GetPropertyStr(ctx, global, "Error");
    JS_FreeValue(ctx, global);
    if (JS_IsException(error)) {
        return -1;
    }
    JSValue error_proto = JS_GetPropertyStr(ctx, error, "prototype");
    if (JS_IsException(error_proto)) {
        JS_FreeValue(ctx, error);
        return -1;
    }
    JSValue ctor = JS_NewCFunction2(ctx, (JSCFunction*)js_oserror_ctor, "OSError", 2,
                                    JS_CFUNC_constructor_or_func, 0);
    JSValue proto = JS_NewObjectProto(ctx, error_proto);
    JS_FreeValue(ctx, error_proto);
    if (JS_IsException(ctor) || JS_IsException(proto)) {
        JS_FreeValue(ctx, ctor);
        JS_FreeValue(ctx, proto);
        JS_FreeValue(ctx, error);
        return -1;
    }
    if (JS_DefinePropertyValueStr(ctx, proto, "name", JS_NewString(ctx, "OSError"),
                                  JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE) < 0 ||
        JS_SetPrototype(ctx, ctor, error) < 0) {
        JS_FreeValue(ctx, ctor);
        JS_FreeValue(ctx, proto);
        JS_FreeValue(ctx, error);
        return -1;
    }
    JS_SetConstructor(ctx, ctor, proto);
    JS_FreeValue(ctx, proto);

    g_error_ctor = error;   /* keeps the reference */
    g_oserror_ctor = JS_DupValue(ctx, ctor);
    g_oserror_ready = true;
    return JS_DefinePropertyValueStr(ctx, ns, "OSError", ctor, JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE) < 0
        ? -1 : 0;
}

JSValue qjs_throw_oserror(JSContext* ctx, int64_t ttos_err) {
    if (!g_oserror_ready) {
        return JS_ThrowInternalError(ctx, "%s", ttos_strerror(ttos_err));
    }
    JSValue args[2] = { JS_NewInt64(ctx, ttos_err), JS_NewString(ctx, ttos_strerror(ttos_err)) };
    JSValue err = JS_CallConstructor(ctx, g_oserror_ctor, 2, (JSValueConst*)args);
    JS_FreeValue(ctx, args[0]);
    JS_FreeValue(ctx, args[1]);
    if (JS_IsException(err)) {
        return JS_EXCEPTION;
    }
    return JS_Throw(ctx, err);
}

/* ---- argument helpers -------------------------------------------------------------- */

/* Required string argument -> C string (free with JS_FreeCString) or NULL + TypeError. */
static const char* arg_string(JSContext* ctx, int argc, JSValueConst* argv, int idx, const char* what) {
    if (idx >= argc || !JS_IsString(argv[idx])) {
        JS_ThrowTypeError(ctx, "%s: Zeichenkette erwartet", what);
        return NULL;
    }
    return JS_ToCString(ctx, argv[idx]);
}

/* Optional string argument with default. */
static const char* arg_string_opt(JSContext* ctx, int argc, JSValueConst* argv, int idx,
                                  const char* what, const char* def, bool* allocated) {
    *allocated = false;
    if (idx >= argc || JS_IsUndefined(argv[idx])) {
        return def;
    }
    const char* s = arg_string(ctx, argc, argv, idx, what);
    if (s) {
        *allocated = true;
    }
    return s;
}

static int set_prop(JSContext* ctx, JSValueConst obj, const char* name, JSValue v) {
    return JS_DefinePropertyValueStr(ctx, obj, name, v, JS_PROP_C_W_E);
}

/* ---- functions ------------------------------------------------------------------------ */

static JSValue js_getpid(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    (void)this_val; (void)argc; (void)argv;
    return JS_NewInt64(ctx, (int64_t)ttos_getpid());
}

static JSValue js_uptime_ms(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    (void)this_val; (void)argc; (void)argv;
    return JS_NewInt64(ctx, (int64_t)ttos_uptime_ms());
}

static JSValue js_time(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    (void)this_val; (void)argc; (void)argv;
    int64_t t = ttos_time();
    if (t < 0) {
        return qjs_throw_oserror(ctx, t);
    }
    return JS_NewInt64(ctx, t);
}

static JSValue js_sleep_ms(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    (void)this_val;
    if (argc < 1 || !JS_IsNumber(argv[0])) {
        return JS_ThrowTypeError(ctx, "sleep_ms: Zahl erwartet");
    }
    int64_t ms = 0;
    if (JS_ToInt64(ctx, &ms, argv[0]) < 0) {
        return JS_EXCEPTION;
    }
    if (ms < 0) {
        ms = 0;
    }
    if (ms > 3600000) {
        return qjs_throw_oserror(ctx, TTOS_ERR_INVAL);
    }
    if (ms == 0) {
        ttos_yield();
    } else {
        ttos_sleep_ms((uint64_t)ms);
    }
    return JS_UNDEFINED;
}

static JSValue js_log(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    (void)this_val;
    if (argc < 1) {
        return JS_ThrowTypeError(ctx, "log: Argument erwartet");
    }
    const char* s = JS_ToCString(ctx, argv[0]);
    if (!s) {
        return JS_EXCEPTION;
    }
    ttos_log(s);
    JS_FreeCString(ctx, s);
    return JS_UNDEFINED;
}

static JSValue js_sysinfo(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    (void)this_val; (void)argc; (void)argv;
    ttos_sysinfo_t si;
    memset(&si, 0, sizeof(si));
    int64_t rc = ttos_sysinfo(&si);
    if (rc < 0) {
        return qjs_throw_oserror(ctx, rc);
    }
    JSValue o = JS_NewObject(ctx);
    if (JS_IsException(o)) {
        return o;
    }
    size_t vlen = strnlen(si.version, sizeof(si.version));
    if (set_prop(ctx, o, "uptime_ms", JS_NewInt64(ctx, (int64_t)si.uptime_ms)) < 0 ||
        set_prop(ctx, o, "mem_total", JS_NewInt64(ctx, (int64_t)si.mem_total)) < 0 ||
        set_prop(ctx, o, "mem_used", JS_NewInt64(ctx, (int64_t)si.mem_used)) < 0 ||
        set_prop(ctx, o, "heap_total", JS_NewInt64(ctx, (int64_t)si.heap_total)) < 0 ||
        set_prop(ctx, o, "heap_used", JS_NewInt64(ctx, (int64_t)si.heap_used)) < 0 ||
        set_prop(ctx, o, "proc_count", JS_NewInt64(ctx, (int64_t)si.proc_count)) < 0 ||
        set_prop(ctx, o, "cpu_load_permille", JS_NewInt64(ctx, (int64_t)si.cpu_load_permille)) < 0 ||
        set_prop(ctx, o, "screen_w", JS_NewInt64(ctx, (int64_t)si.screen_w)) < 0 ||
        set_prop(ctx, o, "screen_h", JS_NewInt64(ctx, (int64_t)si.screen_h)) < 0 ||
        set_prop(ctx, o, "stealth", JS_NewBool(ctx, si.stealth != 0)) < 0 ||
        set_prop(ctx, o, "ttfs_unlocked", JS_NewBool(ctx, si.ttfs_unlocked != 0)) < 0 ||
        set_prop(ctx, o, "theme_dark", JS_NewBool(ctx, si.theme_dark != 0)) < 0 ||
        set_prop(ctx, o, "version", JS_NewStringLen(ctx, si.version, vlen)) < 0) {
        JS_FreeValue(ctx, o);
        return JS_EXCEPTION;
    }
    return o;
}

static JSValue js_procs(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    (void)this_val; (void)argc; (void)argv;
    enum { MAX_PROCS = 32 };
    ttos_proc_info_t* infos = (ttos_proc_info_t*)calloc(MAX_PROCS, sizeof(ttos_proc_info_t));
    if (!infos) {
        return JS_ThrowOutOfMemory(ctx);
    }
    int64_t cnt = ttos_proc_list(infos, MAX_PROCS);
    if (cnt < 0) {
        free(infos);
        return qjs_throw_oserror(ctx, cnt);
    }
    JSValue arr = JS_NewArray(ctx);
    if (JS_IsException(arr)) {
        free(infos);
        return arr;
    }
    for (int64_t i = 0; i < cnt; ++i) {
        JSValue o = JS_NewObject(ctx);
        if (JS_IsException(o)) {
            goto fail;
        }
        size_t nlen = strnlen(infos[i].name, sizeof(infos[i].name));
        if (set_prop(ctx, o, "pid", JS_NewInt64(ctx, infos[i].pid)) < 0 ||
            set_prop(ctx, o, "parent", JS_NewInt64(ctx, infos[i].parent_pid)) < 0 ||
            set_prop(ctx, o, "state", JS_NewInt64(ctx, infos[i].state)) < 0 ||
            set_prop(ctx, o, "name", JS_NewStringLen(ctx, infos[i].name, nlen)) < 0 ||
            set_prop(ctx, o, "cpu_ticks", JS_NewInt64(ctx, (int64_t)infos[i].cpu_ticks)) < 0 ||
            set_prop(ctx, o, "mem_bytes", JS_NewInt64(ctx, (int64_t)infos[i].mem_bytes)) < 0) {
            JS_FreeValue(ctx, o);
            goto fail;
        }
        /* JS_SetPropertyUint32 takes ownership of o, also on failure. */
        if (JS_SetPropertyUint32(ctx, arr, (uint32_t)i, o) < 0) {
            goto fail;
        }
    }
    free(infos);
    return arr;
fail:
    free(infos);
    JS_FreeValue(ctx, arr);
    return JS_EXCEPTION;
}

static JSValue js_listdir(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    (void)this_val;
    bool alloc = false;
    const char* path = arg_string_opt(ctx, argc, argv, 0, "listdir", "/home", &alloc);
    if (!path) {
        return JS_EXCEPTION;
    }
    enum { BATCH = 32 };
    ttos_dirent_t* batch = (ttos_dirent_t*)malloc(sizeof(ttos_dirent_t) * BATCH);
    JSValue arr = JS_NewArray(ctx);
    if (!batch || JS_IsException(arr)) {
        free(batch);
        if (alloc) JS_FreeCString(ctx, path);
        if (JS_IsException(arr)) return arr;
        JS_FreeValue(ctx, arr);
        return JS_ThrowOutOfMemory(ctx);
    }
    size_t start = 0;
    uint32_t idx = 0;
    for (;;) {
        memset(batch, 0, sizeof(ttos_dirent_t) * BATCH);
        int64_t cnt = ttos_readdir(path, batch, BATCH, start);
        if (cnt < 0) {
            free(batch);
            if (alloc) JS_FreeCString(ctx, path);
            JS_FreeValue(ctx, arr);
            return qjs_throw_oserror(ctx, cnt);
        }
        if (cnt == 0) {
            break;
        }
        for (int64_t i = 0; i < cnt; ++i) {
            size_t nlen = strnlen(batch[i].name, sizeof(batch[i].name));
            if (JS_SetPropertyUint32(ctx, arr, idx++, JS_NewStringLen(ctx, batch[i].name, nlen)) < 0) {
                free(batch);
                if (alloc) JS_FreeCString(ctx, path);
                JS_FreeValue(ctx, arr);
                return JS_EXCEPTION;
            }
        }
        start += (size_t)cnt;
    }
    free(batch);
    if (alloc) JS_FreeCString(ctx, path);
    return arr;
}

static const char* type_name(uint8_t t) {
    switch (t) {
        case TTOS_FT_FILE: return "file";
        case TTOS_FT_DIR:  return "dir";
        case TTOS_FT_LINK: return "link";
        case TTOS_FT_APP:  return "app";
        default:           return "none";
    }
}

static JSValue js_stat(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    (void)this_val;
    const char* path = arg_string(ctx, argc, argv, 0, "stat");
    if (!path) {
        return JS_EXCEPTION;
    }
    ttos_stat_t st;
    memset(&st, 0, sizeof(st));
    int64_t rc = ttos_stat(path, &st);
    JS_FreeCString(ctx, path);
    if (rc < 0) {
        return qjs_throw_oserror(ctx, rc);
    }
    JSValue o = JS_NewObject(ctx);
    if (JS_IsException(o)) {
        return o;
    }
    if (set_prop(ctx, o, "size", JS_NewInt64(ctx, (int64_t)st.size)) < 0 ||
        set_prop(ctx, o, "type", JS_NewString(ctx, type_name(st.type))) < 0 ||
        set_prop(ctx, o, "read_only", JS_NewBool(ctx, st.read_only != 0)) < 0) {
        JS_FreeValue(ctx, o);
        return JS_EXCEPTION;
    }
    return o;
}

static JSValue js_exists(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    (void)this_val;
    const char* path = arg_string(ctx, argc, argv, 0, "exists");
    if (!path) {
        return JS_EXCEPTION;
    }
    ttos_stat_t st;
    memset(&st, 0, sizeof(st));
    int64_t rc = ttos_stat(path, &st);
    JS_FreeCString(ctx, path);
    if (rc == TTOS_ERR_NOENT) {
        return JS_FALSE;
    }
    if (rc < 0) {
        return qjs_throw_oserror(ctx, rc);
    }
    return JS_TRUE;
}

typedef int64_t (*path_op_fn)(const char* path);

static JSValue path_op(JSContext* ctx, int argc, JSValueConst* argv, const char* what, path_op_fn op) {
    const char* path = arg_string(ctx, argc, argv, 0, what);
    if (!path) {
        return JS_EXCEPTION;
    }
    int64_t rc = op(path);
    JS_FreeCString(ctx, path);
    if (rc < 0) {
        return qjs_throw_oserror(ctx, rc);
    }
    return JS_UNDEFINED;
}

static JSValue js_mkdir(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    (void)this_val;
    return path_op(ctx, argc, argv, "mkdir", ttos_mkdir);
}

static JSValue js_remove(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    (void)this_val;
    return path_op(ctx, argc, argv, "remove", ttos_unlink);
}

static JSValue js_rename(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    (void)this_val;
    const char* from = arg_string(ctx, argc, argv, 0, "rename");
    if (!from) {
        return JS_EXCEPTION;
    }
    const char* to = arg_string(ctx, argc, argv, 1, "rename");
    if (!to) {
        JS_FreeCString(ctx, from);
        return JS_EXCEPTION;
    }
    int64_t rc = ttos_rename(from, to);
    JS_FreeCString(ctx, from);
    JS_FreeCString(ctx, to);
    if (rc < 0) {
        return qjs_throw_oserror(ctx, rc);
    }
    return JS_UNDEFINED;
}

static JSValue js_read_file(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    (void)this_val;
    const char* path = arg_string(ctx, argc, argv, 0, "read_file");
    if (!path) {
        return JS_EXCEPTION;
    }
    char* data = NULL;
    size_t len = 0;
    int64_t rc = qjs_read_file(path, &data, &len);
    JS_FreeCString(ctx, path);
    if (rc < 0) {
        return qjs_throw_oserror(ctx, rc);
    }
    /* JS_NewStringLen decodes UTF-8 and maps invalid sequences to U+FFFD. */
    JSValue s = JS_NewStringLen(ctx, data, len);
    free(data);
    return s;
}

static JSValue write_common(JSContext* ctx, int argc, JSValueConst* argv, const char* what, uint32_t flags) {
    const char* path = arg_string(ctx, argc, argv, 0, what);
    if (!path) {
        return JS_EXCEPTION;
    }
    if (argc < 2) {
        JS_FreeCString(ctx, path);
        return JS_ThrowTypeError(ctx, "%s: Text erwartet", what);
    }
    size_t len = 0;
    const char* text = JS_ToCStringLen(ctx, &len, argv[1]);
    if (!text) {
        JS_FreeCString(ctx, path);
        return JS_EXCEPTION;
    }
    int64_t fd = ttos_open(path, flags);
    JS_FreeCString(ctx, path);
    if (fd < 0) {
        JS_FreeCString(ctx, text);
        return qjs_throw_oserror(ctx, fd);
    }
    size_t off = 0;
    int64_t err = 0;
    while (off < len) {
        int64_t r = ttos_write((int)fd, text + off, len - off);
        if (r < 0) {
            err = r;
            break;
        }
        if (r == 0) {
            err = TTOS_ERR_IO;
            break;
        }
        off += (size_t)r;
    }
    JS_FreeCString(ctx, text);
    int64_t crc = ttos_close((int)fd);
    if (err == 0 && crc < 0) {
        err = crc;
    }
    if (err < 0) {
        return qjs_throw_oserror(ctx, err);
    }
    return JS_NewInt64(ctx, (int64_t)off);
}

static JSValue js_write_file(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    (void)this_val;
    return write_common(ctx, argc, argv, "write_file", TTOS_O_WRITE | TTOS_O_CREATE | TTOS_O_TRUNC);
}

static JSValue js_append_file(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    (void)this_val;
    return write_common(ctx, argc, argv, "append_file", TTOS_O_WRITE | TTOS_O_CREATE | TTOS_O_APPEND);
}

static JSValue js_readline(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    (void)this_val;
    if (argc >= 1 && !JS_IsUndefined(argv[0])) {
        size_t plen = 0;
        const char* prompt = JS_ToCStringLen(ctx, &plen, argv[0]);
        if (!prompt) {
            return JS_EXCEPTION;
        }
        qjs_write_all(TTOS_FD_STDOUT, prompt, plen);
        JS_FreeCString(ctx, prompt);
    }
    char buf[QJS_LINE_MAX];
    int64_t n = qjs_read_line(buf, sizeof(buf));
    if (n < 0) {
        return JS_NULL;
    }
    return JS_NewStringLen(ctx, buf, (size_t)n);
}

static JSValue js_cap_request(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    (void)this_val;
    static const struct { const char* kw; uint64_t cap; } caps[] = {
        { "console", TTOS_CAP_CONSOLE },   { "gui", TTOS_CAP_GUI },
        { "fs_read", TTOS_CAP_FS_READ },   { "fs_write", TTOS_CAP_FS_WRITE },
        { "fs_system", TTOS_CAP_FS_SYSTEM }, { "proc", TTOS_CAP_PROC },
        { "sysinfo", TTOS_CAP_SYSINFO },   { "net", TTOS_CAP_NET },
        { "vault", TTOS_CAP_VAULT },       { "clipboard", TTOS_CAP_CLIPBOARD },
        { "ai", TTOS_CAP_AI },             { "net_raw", TTOS_CAP_NET_RAW },
        { "sys_admin", TTOS_CAP_SYS_ADMIN },   /* spec rev 9 §7.7, §9.2 */
    };
    const char* kw = arg_string(ctx, argc, argv, 0, "cap_request");
    if (!kw) {
        return JS_EXCEPTION;
    }
    uint64_t cap = 0;
    for (size_t i = 0; i < sizeof(caps) / sizeof(caps[0]); ++i) {
        if (strcmp(kw, caps[i].kw) == 0) {
            cap = caps[i].cap;
            break;
        }
    }
    if (cap == 0) {
        JSValue e = JS_ThrowTypeError(ctx, "cap_request: unbekannte Berechtigung %s", kw);
        JS_FreeCString(ctx, kw);
        return e;
    }
    JS_FreeCString(ctx, kw);
    int64_t rc = ttos_cap_request(cap);
    if (rc == 1) {
        return JS_TRUE;
    }
    if (rc == TTOS_ERR_PERM || rc >= 0) {
        return JS_FALSE;
    }
    return qjs_throw_oserror(ctx, rc);
}

static JSValue js_exit(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    (void)this_val;
    int32_t code = 0;
    if (argc >= 1 && !JS_IsUndefined(argv[0]) && JS_ToInt32(ctx, &code, argv[0]) < 0) {
        return JS_EXCEPTION;
    }
    qjs_exit(code);
}

/* ---- network & AI bridge (spec rev 6 §7.9) -------------------------------------------
 * Same keys as the Python module (spec §7.7), truth values as boolean. Errors
 * throw ttos.OSError with the negative TTOS_ERR_* code. */

#define TTOS_JS_AI_DEFAULT_MS 60000

static JSValue mac_string(JSContext* ctx, const uint8_t mac[6]) {
    static const char hex[] = "0123456789abcdef";
    char buf[17];
    for (size_t i = 0; i < 6; ++i) {
        buf[i * 3]      = hex[(mac[i] >> 4) & 0x0Fu];
        buf[i * 3 + 1u] = hex[mac[i] & 0x0Fu];
        if (i < 5) {
            buf[i * 3 + 2u] = ':';
        }
    }
    return JS_NewStringLen(ctx, buf, sizeof(buf));
}

static JSValue js_net_info(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    (void)this_val; (void)argc; (void)argv;
    ttos_net_info_t ni;
    memset(&ni, 0, sizeof(ni));
    int64_t rc = ttos_net_info(&ni);
    if (rc < 0) {
        return qjs_throw_oserror(ctx, rc);
    }
    JSValue o = JS_NewObject(ctx);
    if (JS_IsException(o)) {
        return o;
    }
    size_t nlen = strnlen(ni.nic, sizeof(ni.nic));
    if (set_prop(ctx, o, "present", JS_NewBool(ctx, ni.present != 0)) < 0 ||
        set_prop(ctx, o, "link_up", JS_NewBool(ctx, ni.link_up != 0)) < 0 ||
        set_prop(ctx, o, "configured", JS_NewBool(ctx, ni.configured != 0)) < 0 ||
        set_prop(ctx, o, "killswitch", JS_NewBool(ctx, ni.killswitch != 0)) < 0 ||
        set_prop(ctx, o, "mac", mac_string(ctx, ni.mac)) < 0 ||
        set_prop(ctx, o, "ip", qjs_new_ipv4_string(ctx, ni.ip)) < 0 ||
        set_prop(ctx, o, "gateway", qjs_new_ipv4_string(ctx, ni.gateway)) < 0 ||
        set_prop(ctx, o, "dns", qjs_new_ipv4_string(ctx, ni.dns)) < 0 ||
        set_prop(ctx, o, "prefix_len", JS_NewInt64(ctx, ni.prefix_len)) < 0 ||
        set_prop(ctx, o, "dhcp_state", JS_NewInt64(ctx, ni.dhcp_state)) < 0 ||
        set_prop(ctx, o, "active_conns", JS_NewInt64(ctx, ni.active_conns)) < 0 ||
        set_prop(ctx, o, "rx_packets", JS_NewInt64(ctx, (int64_t)ni.rx_packets)) < 0 ||
        set_prop(ctx, o, "tx_packets", JS_NewInt64(ctx, (int64_t)ni.tx_packets)) < 0 ||
        set_prop(ctx, o, "rx_bytes", JS_NewInt64(ctx, (int64_t)ni.rx_bytes)) < 0 ||
        set_prop(ctx, o, "tx_bytes", JS_NewInt64(ctx, (int64_t)ni.tx_bytes)) < 0 ||
        set_prop(ctx, o, "in_blocked", JS_NewInt64(ctx, (int64_t)ni.in_blocked)) < 0 ||
        set_prop(ctx, o, "out_blocked", JS_NewInt64(ctx, (int64_t)ni.out_blocked)) < 0 ||
        set_prop(ctx, o, "rx_rate", JS_NewInt64(ctx, ni.rx_rate)) < 0 ||
        set_prop(ctx, o, "tx_rate", JS_NewInt64(ctx, ni.tx_rate)) < 0 ||
        set_prop(ctx, o, "last_block_ms", JS_NewInt64(ctx, (int64_t)ni.last_block_ms)) < 0 ||
        set_prop(ctx, o, "nic", JS_NewStringLen(ctx, ni.nic, nlen)) < 0) {
        JS_FreeValue(ctx, o);
        return JS_EXCEPTION;
    }
    return o;
}

static JSValue js_connections(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    (void)this_val; (void)argc; (void)argv;
    ttos_net_conn_t* conns = (ttos_net_conn_t*)calloc(TTOS_NET_CONN_MAX, sizeof(ttos_net_conn_t));
    if (!conns) {
        return JS_ThrowOutOfMemory(ctx);
    }
    int64_t cnt = ttos_net_conns(conns, TTOS_NET_CONN_MAX);
    if (cnt < 0) {
        free(conns);
        return qjs_throw_oserror(ctx, cnt);
    }
    if (cnt > (int64_t)TTOS_NET_CONN_MAX) {
        cnt = (int64_t)TTOS_NET_CONN_MAX;
    }
    JSValue arr = JS_NewArray(ctx);
    if (JS_IsException(arr)) {
        free(conns);
        return arr;
    }
    for (int64_t i = 0; i < cnt; ++i) {
        const ttos_net_conn_t* c = &conns[i];
        JSValue o = JS_NewObject(ctx);
        if (JS_IsException(o)) {
            goto fail;
        }
        size_t alen = strnlen(c->app, sizeof(c->app));
        if (set_prop(ctx, o, "id", JS_NewInt64(ctx, c->id)) < 0 ||
            set_prop(ctx, o, "pid", JS_NewInt64(ctx, c->pid)) < 0 ||
            set_prop(ctx, o, "app", JS_NewStringLen(ctx, c->app, alen)) < 0 ||
            set_prop(ctx, o, "proto", JS_NewString(ctx, c->proto == TTOS_NET_TCP ? "tcp" : "udp")) < 0 ||
            set_prop(ctx, o, "state", JS_NewInt64(ctx, c->state)) < 0 ||
            set_prop(ctx, o, "local_port", JS_NewInt64(ctx, c->local_port)) < 0 ||
            set_prop(ctx, o, "remote", qjs_new_ipv4_string(ctx, c->remote_addr)) < 0 ||
            set_prop(ctx, o, "remote_port", JS_NewInt64(ctx, c->remote_port)) < 0 ||
            set_prop(ctx, o, "rx_bytes", JS_NewInt64(ctx, (int64_t)c->rx_bytes)) < 0 ||
            set_prop(ctx, o, "tx_bytes", JS_NewInt64(ctx, (int64_t)c->tx_bytes)) < 0) {
            JS_FreeValue(ctx, o);
            goto fail;
        }
        /* JS_SetPropertyUint32 takes ownership of o, also on failure. */
        if (JS_SetPropertyUint32(ctx, arr, (uint32_t)i, o) < 0) {
            goto fail;
        }
    }
    free(conns);
    return arr;
fail:
    free(conns);
    JS_FreeValue(ctx, arr);
    return JS_EXCEPTION;
}

static JSValue js_ping(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    (void)this_val;
    return qjs_net_ping_value(ctx, argc, argv, "ping");
}

static JSValue js_killswitch(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    (void)this_val; (void)argc; (void)argv;
    int64_t rc = ttos_net_killswitch(TTOS_NET_KILL_ON);   /* ring 3 can only switch it on */
    if (rc < 0) {
        return qjs_throw_oserror(ctx, rc);
    }
    return JS_UNDEFINED;
}

static JSValue js_ai_ask(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    (void)this_val;
    if (argc < 1 || !JS_IsString(argv[0])) {
        return JS_ThrowTypeError(ctx, "ai_ask: Zeichenkette erwartet");
    }
    int64_t tmo = TTOS_JS_AI_DEFAULT_MS;
    if (argc >= 2 && !JS_IsUndefined(argv[1])) {
        if (!JS_IsNumber(argv[1])) {
            return JS_ThrowTypeError(ctx, "ai_ask: Zahl erwartet");
        }
        if (JS_ToInt64(ctx, &tmo, argv[1]) < 0) {
            return JS_EXCEPTION;
        }
    }
    size_t plen = 0;
    const char* prompt = JS_ToCStringLen(ctx, &plen, argv[0]);
    if (!prompt) {
        return JS_EXCEPTION;
    }
    char* out = (char*)malloc(TTOS_AI_ANSWER_MAX);
    if (!out) {
        JS_FreeCString(ctx, prompt);
        return JS_ThrowOutOfMemory(ctx);
    }
    int64_t rc = ttos_ai_ask(prompt, plen, out, TTOS_AI_ANSWER_MAX, tmo);
    JS_FreeCString(ctx, prompt);
    if (rc < 0) {
        free(out);
        return qjs_throw_oserror(ctx, rc);
    }
    size_t n = (rc > (int64_t)TTOS_AI_ANSWER_MAX) ? TTOS_AI_ANSWER_MAX : (size_t)rc;
    JSValue s = qjs_new_string_lossy(ctx, (const uint8_t*)out, n);
    free(out);
    return s;
}

/* ---- clipboard (spec rev 7 §4.7, §7.9) --------------------------------------------------
 * Errors throw ttos.OSError (negative TTOS_ERR_*), wrong argument types TypeError.
 * Temporary buffers are zeroed before they are freed. */

/* clipboard_get() -> string (UTF-8, invalid sequences replaced). One syscall with a
 * TTOS_CLIP_MAX buffer, so the content cannot change between size and copy. */
static JSValue js_clipboard_get(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    (void)this_val;
    (void)argc;
    (void)argv;
    char* buf = (char*)malloc(TTOS_CLIP_MAX);
    if (!buf) {
        return JS_ThrowOutOfMemory(ctx);
    }
    int64_t rc = ttos_clipboard_get(buf, TTOS_CLIP_MAX);
    if (rc < 0) {
        memset(buf, 0, TTOS_CLIP_MAX);
        free(buf);
        return qjs_throw_oserror(ctx, rc);
    }
    size_t n = (rc > (int64_t)TTOS_CLIP_MAX) ? (size_t)TTOS_CLIP_MAX : (size_t)rc;
    JSValue s = qjs_new_string_lossy(ctx, (const uint8_t*)buf, n);
    memset(buf, 0, TTOS_CLIP_MAX);
    free(buf);
    return s;
}

/* clipboard_set(s): s must be a string. */
static JSValue js_clipboard_set(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    (void)this_val;
    if (argc < 1 || !JS_IsString(argv[0])) {
        return JS_ThrowTypeError(ctx, "clipboard_set: Zeichenkette erwartet");
    }
    size_t len = 0;
    const char* data = JS_ToCStringLen(ctx, &len, argv[0]);
    if (!data) {
        return JS_EXCEPTION;
    }
    int64_t rc = ttos_clipboard_set(data, len);
    JS_FreeCString(ctx, data);
    if (rc < 0) {
        return qjs_throw_oserror(ctx, rc);
    }
    return JS_UNDEFINED;
}

static JSValue js_clipboard_clear(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    (void)this_val;
    (void)argc;
    (void)argv;
    int64_t rc = ttos_clipboard_clear();
    if (rc < 0) {
        return qjs_throw_oserror(ctx, rc);
    }
    return JS_UNDEFINED;
}

/* ---- init ------------------------------------------------------------------------------- */

int qjs_ttos_init(JSContext* ctx, JSValueConst ns, JSValueConst argv) {
    static const struct {
        const char*  name;
        JSCFunction* fn;
        int          length;
    } funcs[] = {
        { "getpid", js_getpid, 0 },         { "uptime_ms", js_uptime_ms, 0 },
        { "time", js_time, 0 },             { "sleep_ms", js_sleep_ms, 1 },
        { "log", js_log, 1 },               { "sysinfo", js_sysinfo, 0 },
        { "procs", js_procs, 0 },           { "listdir", js_listdir, 0 },
        { "stat", js_stat, 1 },             { "exists", js_exists, 1 },
        { "mkdir", js_mkdir, 1 },           { "remove", js_remove, 1 },
        { "rename", js_rename, 2 },         { "read_file", js_read_file, 1 },
        { "write_file", js_write_file, 2 }, { "append_file", js_append_file, 2 },
        { "readline", js_readline, 0 },     { "cap_request", js_cap_request, 1 },
        { "exit", js_exit, 0 },
        { "net_info", js_net_info, 0 },     { "connections", js_connections, 0 },
        { "ping", js_ping, 1 },             { "killswitch", js_killswitch, 0 },
        { "ai_ask", js_ai_ask, 1 },
        { "clipboard_get", js_clipboard_get, 0 },
        { "clipboard_set", js_clipboard_set, 1 },
        { "clipboard_clear", js_clipboard_clear, 0 },
    };
    for (size_t i = 0; i < sizeof(funcs) / sizeof(funcs[0]); ++i) {
        if (qjs_set_function(ctx, ns, funcs[i].name, funcs[i].fn, funcs[i].length) < 0) {
            return -1;
        }
    }
    if (JS_DefinePropertyValueStr(ctx, ns, "argv", JS_DupValue(ctx, argv), JS_PROP_C_W_E) < 0 ||
        JS_DefinePropertyValueStr(ctx, ns, "platform", JS_NewString(ctx, "ttos"), JS_PROP_C_W_E) < 0) {
        return -1;
    }
    return oserror_init(ctx, ns);
}
