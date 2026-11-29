/* TTOS 1.0 - QuickJS port: loading scripts and ES modules (spec rev 5 §7.9.3, §7.9.9,
 * rev 6 §7.13).
 *
 *  - native modules "ttos", "tt_ui" and "socket" (JS_NewCModule; exports = every
 *    own property of the filled namespace object plus `default`). "socket" is
 *    only reachable through import, there is no global `socket`.
 *  - module name resolution: native names, relative/absolute paths (textual
 *    normalization against the directory of the importing module), bare names
 *    in /home/lib and /share/js/lib; candidates <p>, <p>.js, <p>.ts, <p>.mjs
 *  - .ts modules are stripped (ts_strip) before compiling
 *  - import.meta.url = "file://<path>", import.meta.main (true for the main file)
 */

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ttos.h"
#include "qjs_internal.h"

#define NATIVE_MAX 4

typedef struct native_module {
    const char*  name;
    JSModuleDef* def;
    JSValue      obj;
} native_module_t;

static native_module_t g_native[NATIVE_MAX];
static int g_native_count;

/* ---- paths ------------------------------------------------------------------------ */

bool qjs_has_ext(const char* path, const char* ext) {
    size_t pl = strlen(path);
    size_t el = strlen(ext);
    if (pl < el) {
        return false;
    }
    const char* tail = path + (pl - el);
    for (size_t i = 0; i < el; ++i) {
        if (tolower((unsigned char)tail[i]) != tolower((unsigned char)ext[i])) {
            return false;
        }
    }
    return true;
}

bool qjs_path_normalize(const char* base_dir, const char* path, char* out, size_t cap) {
    char tmp[2 * TTOS_PATH_MAX + 2];
    size_t tl = 0;
    if (path[0] != '/') {
        size_t bl = strlen(base_dir);
        if (bl + 1u >= sizeof(tmp)) {
            return false;
        }
        memcpy(tmp, base_dir, bl);
        tl = bl;
        tmp[tl++] = '/';
    }
    size_t pl = strlen(path);
    if (tl + pl + 1u > sizeof(tmp)) {
        return false;
    }
    memcpy(tmp + tl, path, pl);
    tl += pl;
    tmp[tl] = '\0';

    /* Component walk; `out` is used as a stack of components. */
    size_t ol = 0;
    size_t i = 0;
    while (i < tl) {
        while (i < tl && tmp[i] == '/') {
            ++i;
        }
        size_t start = i;
        while (i < tl && tmp[i] != '/') {
            ++i;
        }
        size_t clen = i - start;
        if (clen == 0 || (clen == 1 && tmp[start] == '.')) {
            continue;
        }
        if (clen == 2 && tmp[start] == '.' && tmp[start + 1] == '.') {
            while (ol > 0 && out[ol - 1] != '/') {
                --ol;
            }
            if (ol > 0) {
                --ol;   /* remove the '/' too */
            }
            continue;
        }
        if (ol + 1u + clen + 1u > cap) {
            return false;
        }
        out[ol++] = '/';
        memcpy(out + ol, tmp + start, clen);
        ol += clen;
    }
    if (ol == 0) {
        if (cap < 2u) {
            return false;
        }
        out[ol++] = '/';
    }
    out[ol] = '\0';
    return true;
}

/* Directory part of an absolute module name ("/" for top-level files,
 * "/home" for names that are not absolute paths, e.g. "<repl>"). */
static void dir_of(const char* name, char* out, size_t cap) {
    if (!name || name[0] != '/') {
        strlcpy(out, "/home", cap);
        return;
    }
    const char* slash = strrchr(name, '/');
    size_t len = (size_t)(slash - name);
    if (len == 0) {
        strlcpy(out, "/", cap);
        return;
    }
    if (len >= cap) {
        len = cap - 1u;
    }
    memcpy(out, name, len);
    out[len] = '\0';
}

static bool is_file(const char* path) {
    ttos_stat_t st;
    memset(&st, 0, sizeof(st));
    return ttos_stat(path, &st) == TTOS_OK && st.type == TTOS_FT_FILE;
}

/* Tries <p>, <p>.js, <p>.ts, <p>.mjs. */
static bool find_candidate(const char* p, char* out, size_t cap) {
    static const char* const exts[] = { "", ".js", ".ts", ".mjs" };
    size_t pl = strlen(p);
    for (size_t k = 0; k < sizeof(exts) / sizeof(exts[0]); ++k) {
        size_t el = strlen(exts[k]);
        if (pl + el + 1u > cap) {
            continue;
        }
        memcpy(out, p, pl);
        memcpy(out + pl, exts[k], el + 1u);
        if (is_file(out)) {
            return true;
        }
    }
    return false;
}

/* ---- files ----------------------------------------------------------------------- */

int64_t qjs_read_file(const char* path, char** out, size_t* out_len) {
    *out = NULL;
    *out_len = 0;
    int64_t fd = ttos_open(path, TTOS_O_READ);
    if (fd < 0) {
        return fd;
    }
    size_t cap = TTOS_FILE_MAX + 1u;
    char* buf = (char*)malloc(cap + 1u);
    if (!buf) {
        (void)ttos_close((int)fd);
        return TTOS_ERR_NOMEM;
    }
    size_t len = 0;
    for (;;) {
        if (len == cap) {
            (void)ttos_close((int)fd);
            free(buf);
            return TTOS_ERR_TOOBIG;
        }
        int64_t r = ttos_read((int)fd, buf + len, cap - len);
        if (r < 0) {
            (void)ttos_close((int)fd);
            free(buf);
            return r;
        }
        if (r == 0) {
            break;
        }
        len += (size_t)r;
    }
    (void)ttos_close((int)fd);
    if (len > TTOS_FILE_MAX) {
        free(buf);
        return TTOS_ERR_TOOBIG;
    }
    buf[len] = '\0';
    *out = buf;
    *out_len = len;
    return 0;
}

int qjs_ts_strip_alloc(const char* src, size_t len, char** out, ts_strip_error_t* err) {
    *out = NULL;
    char* buf = (char*)malloc(len + 1u);
    if (!buf) {
        return -2;
    }
    memset(err, 0, sizeof(*err));
    int rc = ts_strip(src, len, buf, len + 1u, err);
    if (rc != 0) {
        free(buf);
        return rc == -1 ? -1 : -2;
    }
    buf[len] = '\0';
    *out = buf;
    return 0;
}

static JSValue throw_ts_error(JSContext* ctx, const char* path, const ts_strip_error_t* err) {
    return JS_ThrowSyntaxError(ctx, "TypeScript: %s (%s:%u:%u)",
                               err->reason ? err->reason : "Fehler", path,
                               (unsigned)err->line, (unsigned)err->column);
}

static int set_import_meta(JSContext* ctx, JSModuleDef* m, const char* path, bool is_main) {
    JSValue meta = JS_GetImportMeta(ctx, m);
    if (JS_IsException(meta)) {
        return -1;
    }
    char url[TTOS_PATH_MAX + 8];
    strlcpy(url, "file://", sizeof(url));
    strlcpy(url + 7, path, sizeof(url) - 7u);
    int rc = 0;
    if (JS_DefinePropertyValueStr(ctx, meta, "url", JS_NewString(ctx, url), JS_PROP_C_W_E) < 0 ||
        JS_DefinePropertyValueStr(ctx, meta, "main", JS_NewBool(ctx, is_main), JS_PROP_C_W_E) < 0) {
        rc = -1;
    }
    JS_FreeValue(ctx, meta);
    return rc;
}

/* Compiles `src` (NUL-terminated) as module `path`. Returns the module function
 * value (JS_TAG_MODULE) or JS_EXCEPTION. */
static JSValue compile_module(JSContext* ctx, const char* src, size_t len, const char* path, bool is_main) {
    JSValue func = JS_Eval(ctx, src, len, path, JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY);
    if (JS_IsException(func)) {
        return func;
    }
    if (set_import_meta(ctx, (JSModuleDef*)JS_VALUE_GET_PTR(func), path, is_main) < 0) {
        JS_FreeValue(ctx, func);
        return JS_EXCEPTION;
    }
    return func;
}

/* ---- module normalizer & loader ----------------------------------------------------- */

static native_module_t* find_native(const char* name) {
    for (int i = 0; i < g_native_count; ++i) {
        if (strcmp(g_native[i].name, name) == 0) {
            return &g_native[i];
        }
    }
    return NULL;
}

static char* dup_js(JSContext* ctx, const char* s) {
    size_t len = strlen(s);
    char* r = (char*)js_malloc(ctx, len + 1u);
    if (r) {
        memcpy(r, s, len + 1u);
    }
    return r;
}

static char* module_normalize(JSContext* ctx, const char* base_name, const char* name, void* opaque) {
    (void)opaque;
    if (strcmp(name, "ttos") == 0 || strcmp(name, "tt_ui") == 0 || strcmp(name, "socket") == 0) {
        return dup_js(ctx, name);
    }
    char resolved[TTOS_PATH_MAX];
    char found[TTOS_PATH_MAX];
    bool ok = false;
    if (name[0] == '/' || strncmp(name, "./", 2) == 0 || strncmp(name, "../", 3) == 0) {
        char dir[TTOS_PATH_MAX];
        dir_of(base_name, dir, sizeof(dir));
        if (qjs_path_normalize(dir, name, resolved, sizeof(resolved))) {
            ok = find_candidate(resolved, found, sizeof(found));
        }
    } else {
        static const char* const roots[] = { "/home/lib", "/share/js/lib" };
        for (size_t k = 0; k < sizeof(roots) / sizeof(roots[0]) && !ok; ++k) {
            if (qjs_path_normalize(roots[k], name, resolved, sizeof(resolved))) {
                ok = find_candidate(resolved, found, sizeof(found));
            }
        }
    }
    if (!ok) {
        JS_ThrowReferenceError(ctx, "Modul nicht gefunden: %s", name);
        return NULL;
    }
    return dup_js(ctx, found);
}

static JSModuleDef* module_loader(JSContext* ctx, const char* name, void* opaque) {
    (void)opaque;
    native_module_t* nm = find_native(name);
    if (nm) {
        return nm->def;
    }
    char* src = NULL;
    size_t len = 0;
    int64_t rc = qjs_read_file(name, &src, &len);
    if (rc < 0) {
        qjs_throw_oserror(ctx, rc);
        return NULL;
    }
    if (qjs_has_ext(name, ".ts")) {
        char* stripped = NULL;
        ts_strip_error_t err;
        int s = qjs_ts_strip_alloc(src, len, &stripped, &err);
        free(src);
        if (s == -1) {
            throw_ts_error(ctx, name, &err);
            return NULL;
        }
        if (s != 0) {
            JS_ThrowOutOfMemory(ctx);
            return NULL;
        }
        src = stripped;
    }
    JSValue func = compile_module(ctx, src, len, name, false);
    free(src);
    if (JS_IsException(func)) {
        return NULL;
    }
    JSModuleDef* m = (JSModuleDef*)JS_VALUE_GET_PTR(func);
    JS_FreeValue(ctx, func);
    return m;
}

void qjs_loader_install(JSRuntime* rt) {
    JS_SetModuleLoaderFunc(rt, module_normalize, module_loader, NULL);
}

/* ---- native modules ----------------------------------------------------------------- */

static int native_init(JSContext* ctx, JSModuleDef* m) {
    native_module_t* nm = NULL;
    for (int i = 0; i < g_native_count; ++i) {
        if (g_native[i].def == m) {
            nm = &g_native[i];
            break;
        }
    }
    if (!nm) {
        JS_ThrowInternalError(ctx, "unbekanntes natives Modul");
        return -1;
    }
    JSPropertyEnum* tab = NULL;
    uint32_t count = 0;
    if (JS_GetOwnPropertyNames(ctx, &tab, &count, nm->obj, JS_GPN_STRING_MASK) < 0) {
        return -1;
    }
    int rc = 0;
    for (uint32_t i = 0; i < count && rc == 0; ++i) {
        const char* key = JS_AtomToCString(ctx, tab[i].atom);
        if (!key) {
            rc = -1;
            break;
        }
        if (strcmp(key, "default") != 0) {
            JSValue v = JS_GetProperty(ctx, nm->obj, tab[i].atom);
            if (JS_IsException(v) || JS_SetModuleExport(ctx, m, key, v) < 0) {
                rc = -1;
            }
        }
        JS_FreeCString(ctx, key);
    }
    for (uint32_t i = 0; i < count; ++i) {
        JS_FreeAtom(ctx, tab[i].atom);
    }
    js_free(ctx, tab);
    if (rc == 0 && JS_SetModuleExport(ctx, m, "default", JS_DupValue(ctx, nm->obj)) < 0) {
        rc = -1;
    }
    return rc;
}

int qjs_loader_register_native(JSContext* ctx, const char* name, JSValueConst obj) {
    if (g_native_count >= NATIVE_MAX) {
        JS_ThrowInternalError(ctx, "zu viele native Module");
        return -1;
    }
    JSModuleDef* m = JS_NewCModule(ctx, name, native_init);
    if (!m) {
        return -1;
    }
    JSPropertyEnum* tab = NULL;
    uint32_t count = 0;
    if (JS_GetOwnPropertyNames(ctx, &tab, &count, obj, JS_GPN_STRING_MASK) < 0) {
        return -1;
    }
    int rc = 0;
    for (uint32_t i = 0; i < count && rc == 0; ++i) {
        const char* key = JS_AtomToCString(ctx, tab[i].atom);
        if (!key) {
            rc = -1;
            break;
        }
        if (strcmp(key, "default") != 0 && JS_AddModuleExport(ctx, m, key) < 0) {
            rc = -1;
        }
        JS_FreeCString(ctx, key);
    }
    for (uint32_t i = 0; i < count; ++i) {
        JS_FreeAtom(ctx, tab[i].atom);
    }
    js_free(ctx, tab);
    if (rc == 0 && JS_AddModuleExport(ctx, m, "default") < 0) {
        rc = -1;
    }
    if (rc != 0) {
        return -1;
    }
    native_module_t* nm = &g_native[g_native_count++];
    nm->name = name;
    nm->def = m;
    nm->obj = JS_DupValue(ctx, obj);
    return 0;
}

/* Native ES module "socket" (spec rev 6 §7.13): filled by mod_socket.c and
 * registered like "ttos" / "tt_ui". Not installed as a global. */
int qjs_loader_register_socket(JSContext* ctx) {
    JSValue ns = JS_NewObject(ctx);
    if (JS_IsException(ns)) {
        return -1;
    }
    int rc = -1;
    if (qjs_socket_init(ctx, ns) == 0 && qjs_loader_register_native(ctx, "socket", ns) == 0) {
        rc = 0;
    }
    JS_FreeValue(ctx, ns);
    return rc;
}

/* ---- main file ------------------------------------------------------------------------ */

int qjs_run_main_file(JSContext* ctx, const char* path) {
    char* src = NULL;
    size_t len = 0;
    int64_t rc = qjs_read_file(path, &src, &len);
    if (rc < 0) {
        qjs_write_str(2, "qjs: ");
        qjs_write_str(2, path);
        qjs_write_str(2, ": ");
        qjs_write_str(2, ttos_strerror(rc));
        qjs_write_str(2, "\n");
        return QJS_EXIT_USAGE;
    }
    if (qjs_has_ext(path, ".ts")) {
        char* stripped = NULL;
        ts_strip_error_t err;
        int s = qjs_ts_strip_alloc(src, len, &stripped, &err);
        free(src);
        if (s == -1) {
            char line[TTOS_PATH_MAX + 160];
            snprintf(line, sizeof(line), "TypeScript: %s (%s:%u:%u)\n",
                     err.reason ? err.reason : "Fehler", path,
                     (unsigned)err.line, (unsigned)err.column);
            qjs_write_str(2, line);
            return QJS_EXIT_TYPESCRIPT;
        }
        if (s != 0) {
            qjs_write_str(2, "qjs: kein Speicher\n");
            return QJS_EXIT_NOMEM;
        }
        src = stripped;
    }

    bool as_module = qjs_has_ext(path, ".mjs") || JS_DetectModule(src, len);
    if (as_module) {
        JSValue func = compile_module(ctx, src, len, path, true);
        free(src);
        if (JS_IsException(func)) {
            qjs_report_exception(ctx);
            return QJS_EXIT_EXCEPTION;
        }
        JSValue promise = JS_EvalFunction(ctx, func);
        if (JS_IsException(promise)) {
            qjs_report_exception(ctx);
            return QJS_EXIT_EXCEPTION;
        }
        qjs_loop_set_main_promise(ctx, promise);
        JS_FreeValue(ctx, promise);
    } else {
        JSValue res = JS_Eval(ctx, src, len, path, JS_EVAL_TYPE_GLOBAL);
        free(src);
        if (JS_IsException(res)) {
            qjs_report_exception(ctx);
            return QJS_EXIT_EXCEPTION;
        }
        JS_FreeValue(ctx, res);
    }
    return qjs_loop_run(ctx);
}
