/* TTOS 1.0 - QuickJS port: native ES module "socket" (spec rev 6 §7.13).
 *
 *   import * as socket from "socket"
 *   socket.connect(host, port, timeout_ms=5000)  -> TcpSocket
 *   socket.listen(port)                           -> TcpServer
 *   socket.udp(port=0)                            -> UdpSocket
 *   socket.resolve(name, timeout_ms=5000)         -> "a.b.c.d"
 *   socket.ping(host, timeout_ms=2000)            -> number (ms)
 *
 * Synchronous: every call blocks the whole process like ttos.sleep_ms (the
 * kernel restarts the syscall, spec §4.3 E7). There is no global `socket`.
 * Data: a string is sent as UTF-8, ArrayBuffer / Uint8Array raw.
 * null = timeout, empty Uint8Array / "" = EOF. Errors throw ttos.OSError with
 * the negative TTOS_ERR_* code (qjs_throw_oserror), wrong argument types throw
 * TypeError. A closed object throws ttos.OSError with code -14 (BADF). A
 * finalizer closes sockets that are still open when they are collected.
 */

#include <stdlib.h>
#include <string.h>

#include "ttos.h"
#include "qjs_internal.h"

#define SOCK_RESOLVE_MS       5000    /* name resolution of connect / ping       */
#define SOCK_CONNECT_DEF_MS   5000
#define SOCK_RESOLVE_DEF_MS   5000
#define SOCK_PING_DEF_MS      2000
#define SOCK_RECV_DEF_MAX     4096
#define SOCK_UDP_DEF_MAX      ((int64_t)TTOS_NET_UDP_MAX)

typedef enum sock_kind {
    SOCK_KIND_TCP = 0,      /* TcpSocket */
    SOCK_KIND_SERVER = 1,   /* TcpServer */
    SOCK_KIND_UDP = 2,      /* UdpSocket */
    SOCK_KIND_COUNT = 3
} sock_kind_t;

typedef struct qjs_sock {
    int64_t         h;            /* socket handle, -1 after close()            */
    uint8_t         kind;         /* sock_kind_t                                */
    uint8_t         has_remote;
    uint16_t        local_port;   /* 0 = unknown (ephemeral, looked up lazily)  */
    ttos_sockaddr_t remote;
} qjs_sock_t;

static const char* const g_class_names[SOCK_KIND_COUNT] = { "TcpSocket", "TcpServer", "UdpSocket" };
static JSClassID g_class_id[SOCK_KIND_COUNT];
static JSValue   g_ctor_array_buffer = JS_UNDEFINED;
static JSValue   g_ctor_uint8_array = JS_UNDEFINED;

/* ---- shared helpers (declared in qjs_internal.h) ---------------------------------- */

int64_t qjs_net_resolve_host(const char* host, uint8_t out[4]) {
    if (ttos_net_parse_ipv4(host, out) == 0) {
        return 0;
    }
    ttos_sockaddr_t sa;
    memset(&sa, 0, sizeof(sa));
    int64_t rc = ttos_net_resolve(host, &sa, SOCK_RESOLVE_MS);
    if (rc < 0) {
        return rc;
    }
    memcpy(out, sa.addr, 4);
    return 0;
}

JSValue qjs_new_ipv4_string(JSContext* ctx, const uint8_t addr[4]) {
    char buf[16];
    size_t n = ttos_net_format_ipv4(addr, buf, sizeof(buf));
    if (n >= sizeof(buf)) {
        n = sizeof(buf) - 1u;
    }
    return JS_NewStringLen(ctx, buf, n);
}

/* Length of a valid UTF-8 sequence at p (1..4), 0 if invalid. */
static size_t utf8_seq_len(const uint8_t* p, size_t avail) {
    uint8_t c = p[0];
    if (c < 0x80u) {
        return 1;
    }
    size_t n;
    uint32_t cp;
    if (c >= 0xC2u && c <= 0xDFu) {
        n = 2; cp = c & 0x1Fu;
    } else if (c >= 0xE0u && c <= 0xEFu) {
        n = 3; cp = c & 0x0Fu;
    } else if (c >= 0xF0u && c <= 0xF4u) {
        n = 4; cp = c & 0x07u;
    } else {
        return 0;
    }
    if (avail < n) {
        return 0;
    }
    for (size_t i = 1; i < n; ++i) {
        if ((p[i] & 0xC0u) != 0x80u) {
            return 0;
        }
        cp = (cp << 6) | (p[i] & 0x3Fu);
    }
    if ((n == 3 && (cp < 0x800u || (cp >= 0xD800u && cp <= 0xDFFFu))) ||
        (n == 4 && (cp < 0x10000u || cp > 0x10FFFFu))) {
        return 0;
    }
    return n;
}

JSValue qjs_new_string_lossy(JSContext* ctx, const uint8_t* data, size_t len) {
    /* Worst case: every byte becomes U+FFFD (3 bytes). */
    char* tmp = (char*)malloc(len * 3u + 1u);
    if (!tmp) {
        return JS_ThrowOutOfMemory(ctx);
    }
    size_t o = 0;
    size_t i = 0;
    while (i < len) {
        size_t n = utf8_seq_len(data + i, len - i);
        if (n == 0) {
            tmp[o++] = (char)0xEF;
            tmp[o++] = (char)0xBF;
            tmp[o++] = (char)0xBD;
            ++i;
        } else {
            memcpy(tmp + o, data + i, n);
            o += n;
            i += n;
        }
    }
    JSValue s = JS_NewStringLen(ctx, tmp, o);
    free(tmp);
    return s;
}

/* ---- argument helpers ---------------------------------------------------------------- */

/* Optional integer argument (undefined -> def). Non-numbers -> TypeError. */
static int arg_int_opt(JSContext* ctx, int argc, JSValueConst* argv, int idx, const char* what,
                       int64_t def, int64_t* out) {
    if (idx >= argc || JS_IsUndefined(argv[idx])) {
        *out = def;
        return 0;
    }
    if (!JS_IsNumber(argv[idx])) {
        JS_ThrowTypeError(ctx, "%s: Zahl erwartet", what);
        return -1;
    }
    return JS_ToInt64(ctx, out, argv[idx]);
}

static int arg_port(JSContext* ctx, int argc, JSValueConst* argv, int idx, const char* what,
                    int64_t def, uint16_t* out) {
    int64_t v = 0;
    if (arg_int_opt(ctx, argc, argv, idx, what, def, &v) < 0) {
        return -1;
    }
    if (v < 0 || v > 65535) {
        JS_ThrowRangeError(ctx, "%s: Port 0-65535 erwartet", what);
        return -1;
    }
    *out = (uint16_t)v;
    return 0;
}

/* Required string argument (free with JS_FreeCString). */
static const char* arg_str(JSContext* ctx, int argc, JSValueConst* argv, int idx, const char* what) {
    if (idx >= argc || !JS_IsString(argv[idx])) {
        JS_ThrowTypeError(ctx, "%s: Zeichenkette erwartet", what);
        return NULL;
    }
    return JS_ToCString(ctx, argv[idx]);
}

/* Maximum receive size: 1..TTOS_NET_IO_MAX, larger values are limited. */
static int arg_max(JSContext* ctx, int argc, JSValueConst* argv, int idx, const char* what,
                   int64_t def, size_t* out) {
    int64_t v = 0;
    if (arg_int_opt(ctx, argc, argv, idx, what, def, &v) < 0) {
        return -1;
    }
    if (v < 1) {
        qjs_throw_oserror(ctx, TTOS_ERR_INVAL);
        return -1;
    }
    if (v > (int64_t)TTOS_NET_IO_MAX) {
        v = (int64_t)TTOS_NET_IO_MAX;
    }
    *out = (size_t)v;
    return 0;
}

/* Bytes of `data`: string (UTF-8), ArrayBuffer or Uint8Array. */
typedef struct sock_data {
    const uint8_t* ptr;
    size_t         len;
    const char*    cstr;    /* != NULL: free with JS_FreeCString */
    JSValue        buffer;  /* ArrayBuffer of a typed array (freed by data_free) */
} sock_data_t;

static int data_get(JSContext* ctx, JSValueConst v, const char* what, sock_data_t* d) {
    d->ptr = NULL;
    d->len = 0;
    d->cstr = NULL;
    d->buffer = JS_UNDEFINED;
    if (JS_IsString(v)) {
        size_t n = 0;
        d->cstr = JS_ToCStringLen(ctx, &n, v);
        if (!d->cstr) {
            return -1;
        }
        d->ptr = (const uint8_t*)d->cstr;
        d->len = n;
        return 0;
    }
    if (JS_IsObject(v)) {
        int is_ab = JS_IsInstanceOf(ctx, v, g_ctor_array_buffer);
        if (is_ab < 0) {
            return -1;
        }
        if (is_ab) {
            size_t n = 0;
            uint8_t* p = JS_GetArrayBuffer(ctx, &n, v);
            if (!p && n != 0) {
                return -1;
            }
            d->ptr = p;
            d->len = p ? n : 0;
            return 0;
        }
        int is_u8 = JS_IsInstanceOf(ctx, v, g_ctor_uint8_array);
        if (is_u8 < 0) {
            return -1;
        }
        if (is_u8) {
            size_t off = 0;
            size_t blen = 0;
            size_t bpe = 0;
            JSValue ab = JS_GetTypedArrayBuffer(ctx, v, &off, &blen, &bpe);
            if (JS_IsException(ab)) {
                return -1;
            }
            size_t total = 0;
            uint8_t* p = JS_GetArrayBuffer(ctx, &total, ab);
            if (!p) {
                JS_FreeValue(ctx, ab);
                if (blen == 0) {
                    return 0;   /* empty or detached view: zero bytes */
                }
                return -1;
            }
            if (off > total || blen > total - off) {
                JS_FreeValue(ctx, ab);
                qjs_throw_oserror(ctx, TTOS_ERR_INVAL);
                return -1;
            }
            d->ptr = p + off;
            d->len = blen;
            d->buffer = ab;
            return 0;
        }
    }
    JS_ThrowTypeError(ctx, "%s: string, ArrayBuffer oder Uint8Array erwartet", what);
    return -1;
}

static void data_free(JSContext* ctx, sock_data_t* d) {
    if (d->cstr) {
        JS_FreeCString(ctx, d->cstr);
        d->cstr = NULL;
    }
    JS_FreeValue(ctx, d->buffer);
    d->buffer = JS_UNDEFINED;
}

static JSValue new_uint8_array(JSContext* ctx, const uint8_t* data, size_t len) {
    JSValue ab = JS_NewArrayBufferCopy(ctx, data, len);
    if (JS_IsException(ab)) {
        return ab;
    }
    /* js_typed_array_constructor reads argv[1] (offset) and argv[2] (length)
     * unconditionally when argv[0] is an ArrayBuffer, so pass all three. */
    JSValueConst args[3] = { ab, JS_UNDEFINED, JS_UNDEFINED };
    JSValue arr = JS_NewTypedArray(ctx, 3, args, JS_TYPED_ARRAY_UINT8);
    JS_FreeValue(ctx, ab);
    return arr;
}

/* ---- socket objects ------------------------------------------------------------------- */

static void sock_finalizer(JSRuntime* rt, JSValue val) {
    for (int k = 0; k < SOCK_KIND_COUNT; ++k) {
        qjs_sock_t* s = (qjs_sock_t*)JS_GetOpaque(val, g_class_id[k]);
        if (s) {
            if (s->h > 0) {
                (void)ttos_net_close(s->h);
                s->h = -1;
            }
            js_free_rt(rt, s);
            return;
        }
    }
}

/* Wraps handle h into a new object of `kind`. On failure the handle is closed. */
static JSValue sock_wrap(JSContext* ctx, int64_t h, sock_kind_t kind, uint16_t local_port,
                         const ttos_sockaddr_t* remote) {
    JSValue obj = JS_NewObjectClass(ctx, (int)g_class_id[kind]);
    if (JS_IsException(obj)) {
        (void)ttos_net_close(h);
        return obj;
    }
    qjs_sock_t* s = (qjs_sock_t*)js_mallocz(ctx, sizeof(*s));
    if (!s) {
        (void)ttos_net_close(h);
        JS_FreeValue(ctx, obj);
        return JS_EXCEPTION;
    }
    s->h = h;
    s->kind = (uint8_t)kind;
    s->local_port = local_port;
    if (remote) {
        s->remote = *remote;
        s->remote._pad = 0;
        s->has_remote = 1;
    }
    JS_SetOpaque(obj, s);
    return obj;
}

/* Socket of the expected kind; a closed socket throws OSError BADF. */
static qjs_sock_t* sock_this(JSContext* ctx, JSValueConst this_val, sock_kind_t kind) {
    qjs_sock_t* s = (qjs_sock_t*)JS_GetOpaque2(ctx, this_val, g_class_id[kind]);
    if (!s) {
        return NULL;
    }
    if (s->h <= 0) {
        qjs_throw_oserror(ctx, TTOS_ERR_BADF);
        return NULL;
    }
    return s;
}

/* Local port of an ephemeral socket: unique match in this process' connection
 * list (same protocol, same remote or no remote). 0 if not determinable. */
static uint16_t lookup_local_port(qjs_sock_t* s) {
    if (s->local_port != 0) {
        return s->local_port;
    }
    ttos_net_conn_t* conns = (ttos_net_conn_t*)calloc(TTOS_NET_CONN_MAX, sizeof(ttos_net_conn_t));
    if (!conns) {
        return 0;
    }
    int64_t cnt = ttos_net_conns(conns, TTOS_NET_CONN_MAX);
    uint32_t pid = (uint32_t)ttos_getpid();
    uint8_t proto = (s->kind == SOCK_KIND_UDP) ? TTOS_NET_UDP : TTOS_NET_TCP;
    uint16_t found = 0;
    int matches = 0;
    for (int64_t i = 0; i < cnt && i < (int64_t)TTOS_NET_CONN_MAX; ++i) {
        const ttos_net_conn_t* c = &conns[i];
        if (c->pid != pid || c->proto != proto || c->local_port == 0) {
            continue;
        }
        if (s->has_remote) {
            if (memcmp(c->remote_addr, s->remote.addr, 4) != 0 || c->remote_port != s->remote.port) {
                continue;
            }
        } else if (proto == TTOS_NET_TCP && c->state != TTOS_TCP_LISTEN) {
            continue;
        }
        found = c->local_port;
        ++matches;
    }
    free(conns);
    if (matches == 1) {
        s->local_port = found;
        return found;
    }
    return 0;
}

static JSValue sock_close_common(JSContext* ctx, JSValueConst this_val, sock_kind_t kind) {
    qjs_sock_t* s = (qjs_sock_t*)JS_GetOpaque2(ctx, this_val, g_class_id[kind]);
    if (!s) {
        return JS_EXCEPTION;
    }
    if (s->h > 0) {
        int64_t h = s->h;
        s->h = -1;
        int64_t rc = ttos_net_close(h);
        if (rc < 0) {
            return qjs_throw_oserror(ctx, rc);
        }
    }
    return JS_UNDEFINED;
}

/* Sends all bytes of d (TCP). Returns 0 or a negative TTOS_ERR_* code. */
static int64_t tcp_send_all(int64_t h, const sock_data_t* d) {
    const uint8_t* p = d->ptr;
    size_t left = d->len;
    while (left > 0) {
        int64_t rc = ttos_net_send(h, p, left, TTOS_NET_FOREVER);
        if (rc < 0) {
            return rc;
        }
        if (rc == 0) {
            return TTOS_ERR_CONNRESET;   /* TCP never accepts 0 bytes for len > 0 */
        }
        p += rc;
        left -= (size_t)rc;
    }
    return 0;
}

/* ---- TcpSocket ------------------------------------------------------------------------ */

static JSValue js_tcp_send(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    qjs_sock_t* s = sock_this(ctx, this_val, SOCK_KIND_TCP);
    if (!s) {
        return JS_EXCEPTION;
    }
    if (argc < 1) {
        return JS_ThrowTypeError(ctx, "send: Daten erwartet");
    }
    sock_data_t d;
    if (data_get(ctx, argv[0], "send", &d) < 0) {
        return JS_EXCEPTION;
    }
    int64_t rc = ttos_net_send(s->h, d.ptr, d.len, TTOS_NET_FOREVER);
    data_free(ctx, &d);
    if (rc < 0) {
        return qjs_throw_oserror(ctx, rc);
    }
    return JS_NewInt64(ctx, rc);
}

static JSValue js_tcp_send_all(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    qjs_sock_t* s = sock_this(ctx, this_val, SOCK_KIND_TCP);
    if (!s) {
        return JS_EXCEPTION;
    }
    if (argc < 1) {
        return JS_ThrowTypeError(ctx, "send_all: Daten erwartet");
    }
    sock_data_t d;
    if (data_get(ctx, argv[0], "send_all", &d) < 0) {
        return JS_EXCEPTION;
    }
    int64_t rc = tcp_send_all(s->h, &d);
    data_free(ctx, &d);
    if (rc < 0) {
        return qjs_throw_oserror(ctx, rc);
    }
    return JS_UNDEFINED;
}

/* recv / recv_text: as_text selects the result type. */
static JSValue tcp_recv_common(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv,
                               bool as_text, const char* what) {
    qjs_sock_t* s = sock_this(ctx, this_val, SOCK_KIND_TCP);
    if (!s) {
        return JS_EXCEPTION;
    }
    size_t max = 0;
    int64_t tmo = 0;
    if (arg_max(ctx, argc, argv, 0, what, SOCK_RECV_DEF_MAX, &max) < 0 ||
        arg_int_opt(ctx, argc, argv, 1, what, TTOS_NET_FOREVER, &tmo) < 0) {
        return JS_EXCEPTION;
    }
    uint8_t* buf = (uint8_t*)malloc(max);
    if (!buf) {
        return JS_ThrowOutOfMemory(ctx);
    }
    int64_t rc = ttos_net_recv(s->h, buf, max, tmo);
    if (rc == TTOS_ERR_TIMEOUT || rc == TTOS_ERR_AGAIN) {
        free(buf);
        return JS_NULL;
    }
    if (rc < 0) {
        free(buf);
        return qjs_throw_oserror(ctx, rc);
    }
    size_t n = ((uint64_t)rc > max) ? max : (size_t)rc;
    JSValue r = as_text ? qjs_new_string_lossy(ctx, buf, n) : new_uint8_array(ctx, buf, n);
    free(buf);
    return r;
}

static JSValue js_tcp_recv(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    return tcp_recv_common(ctx, this_val, argc, argv, false, "recv");
}

static JSValue js_tcp_recv_text(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    return tcp_recv_common(ctx, this_val, argc, argv, true, "recv_text");
}

static JSValue js_tcp_close(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    (void)argc; (void)argv;
    return sock_close_common(ctx, this_val, SOCK_KIND_TCP);
}

static JSValue js_tcp_get_remote(JSContext* ctx, JSValueConst this_val) {
    qjs_sock_t* s = sock_this(ctx, this_val, SOCK_KIND_TCP);
    if (!s) {
        return JS_EXCEPTION;
    }
    JSValue o = JS_NewObject(ctx);
    if (JS_IsException(o)) {
        return o;
    }
    if (JS_DefinePropertyValueStr(ctx, o, "host", qjs_new_ipv4_string(ctx, s->remote.addr), JS_PROP_C_W_E) < 0 ||
        JS_DefinePropertyValueStr(ctx, o, "port", JS_NewInt32(ctx, s->remote.port), JS_PROP_C_W_E) < 0) {
        JS_FreeValue(ctx, o);
        return JS_EXCEPTION;
    }
    return o;
}

static JSValue js_tcp_get_local_port(JSContext* ctx, JSValueConst this_val) {
    qjs_sock_t* s = sock_this(ctx, this_val, SOCK_KIND_TCP);
    if (!s) {
        return JS_EXCEPTION;
    }
    return JS_NewInt32(ctx, lookup_local_port(s));
}

static const JSCFunctionListEntry g_tcp_proto[] = {
    JS_CFUNC_DEF("send", 1, js_tcp_send),
    JS_CFUNC_DEF("send_all", 1, js_tcp_send_all),
    JS_CFUNC_DEF("recv", 0, js_tcp_recv),
    JS_CFUNC_DEF("recv_text", 0, js_tcp_recv_text),
    JS_CFUNC_DEF("close", 0, js_tcp_close),
    JS_CGETSET_DEF("remote", js_tcp_get_remote, NULL),
    JS_CGETSET_DEF("local_port", js_tcp_get_local_port, NULL),
};

/* ---- TcpServer ------------------------------------------------------------------------ */

static JSValue js_server_accept(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    qjs_sock_t* s = sock_this(ctx, this_val, SOCK_KIND_SERVER);
    if (!s) {
        return JS_EXCEPTION;
    }
    int64_t tmo = 0;
    if (arg_int_opt(ctx, argc, argv, 0, "accept", TTOS_NET_FOREVER, &tmo) < 0) {
        return JS_EXCEPTION;
    }
    ttos_sockaddr_t peer;
    memset(&peer, 0, sizeof(peer));
    int64_t h = ttos_net_accept(s->h, &peer, tmo);
    if (h == TTOS_ERR_TIMEOUT || h == TTOS_ERR_AGAIN) {
        return JS_NULL;
    }
    if (h < 0) {
        return qjs_throw_oserror(ctx, h);
    }
    return sock_wrap(ctx, h, SOCK_KIND_TCP, s->local_port, &peer);
}

static JSValue js_server_close(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    (void)argc; (void)argv;
    return sock_close_common(ctx, this_val, SOCK_KIND_SERVER);
}

static JSValue js_server_get_port(JSContext* ctx, JSValueConst this_val) {
    qjs_sock_t* s = sock_this(ctx, this_val, SOCK_KIND_SERVER);
    if (!s) {
        return JS_EXCEPTION;
    }
    return JS_NewInt32(ctx, s->local_port);
}

static const JSCFunctionListEntry g_server_proto[] = {
    JS_CFUNC_DEF("accept", 0, js_server_accept),
    JS_CFUNC_DEF("close", 0, js_server_close),
    JS_CGETSET_DEF("port", js_server_get_port, NULL),
};

/* ---- UdpSocket ------------------------------------------------------------------------ */

static JSValue js_udp_send_to(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    qjs_sock_t* s = sock_this(ctx, this_val, SOCK_KIND_UDP);
    if (!s) {
        return JS_EXCEPTION;
    }
    const char* host = arg_str(ctx, argc, argv, 0, "send_to");
    if (!host) {
        return JS_EXCEPTION;
    }
    if (argc < 2 || !JS_IsNumber(argv[1])) {
        JS_FreeCString(ctx, host);
        return JS_ThrowTypeError(ctx, "send_to: Port erwartet");
    }
    uint16_t port = 0;
    if (arg_port(ctx, argc, argv, 1, "send_to", 0, &port) < 0) {
        JS_FreeCString(ctx, host);
        return JS_EXCEPTION;
    }
    if (argc < 3) {
        JS_FreeCString(ctx, host);
        return JS_ThrowTypeError(ctx, "send_to: Daten erwartet");
    }
    ttos_sockaddr_t to;
    memset(&to, 0, sizeof(to));
    int64_t rc = qjs_net_resolve_host(host, to.addr);
    JS_FreeCString(ctx, host);
    if (rc < 0) {
        return qjs_throw_oserror(ctx, rc);
    }
    to.port = port;
    sock_data_t d;
    if (data_get(ctx, argv[2], "send_to", &d) < 0) {
        return JS_EXCEPTION;
    }
    rc = ttos_net_sendto(s->h, d.ptr, d.len, &to);
    data_free(ctx, &d);
    if (rc < 0) {
        return qjs_throw_oserror(ctx, rc);
    }
    return JS_NewInt64(ctx, rc);
}

static JSValue js_udp_recv_from(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    qjs_sock_t* s = sock_this(ctx, this_val, SOCK_KIND_UDP);
    if (!s) {
        return JS_EXCEPTION;
    }
    size_t max = 0;
    int64_t tmo = 0;
    if (arg_max(ctx, argc, argv, 0, "recv_from", SOCK_UDP_DEF_MAX, &max) < 0 ||
        arg_int_opt(ctx, argc, argv, 1, "recv_from", TTOS_NET_FOREVER, &tmo) < 0) {
        return JS_EXCEPTION;
    }
    uint8_t* buf = (uint8_t*)malloc(max);
    if (!buf) {
        return JS_ThrowOutOfMemory(ctx);
    }
    ttos_sockaddr_t from;
    memset(&from, 0, sizeof(from));
    int64_t rc = ttos_net_recvfrom(s->h, buf, max, &from, tmo);
    if (rc == TTOS_ERR_TIMEOUT || rc == TTOS_ERR_AGAIN) {
        free(buf);
        return JS_NULL;
    }
    if (rc < 0) {
        free(buf);
        return qjs_throw_oserror(ctx, rc);
    }
    size_t n = ((uint64_t)rc > max) ? max : (size_t)rc;
    JSValue data = new_uint8_array(ctx, buf, n);
    free(buf);
    if (JS_IsException(data)) {
        return data;
    }
    JSValue o = JS_NewObject(ctx);
    if (JS_IsException(o)) {
        JS_FreeValue(ctx, data);
        return o;
    }
    if (JS_DefinePropertyValueStr(ctx, o, "data", data, JS_PROP_C_W_E) < 0 ||
        JS_DefinePropertyValueStr(ctx, o, "host", qjs_new_ipv4_string(ctx, from.addr), JS_PROP_C_W_E) < 0 ||
        JS_DefinePropertyValueStr(ctx, o, "port", JS_NewInt32(ctx, from.port), JS_PROP_C_W_E) < 0) {
        JS_FreeValue(ctx, o);
        return JS_EXCEPTION;
    }
    return o;
}

static JSValue js_udp_close(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    (void)argc; (void)argv;
    return sock_close_common(ctx, this_val, SOCK_KIND_UDP);
}

static JSValue js_udp_get_local_port(JSContext* ctx, JSValueConst this_val) {
    qjs_sock_t* s = sock_this(ctx, this_val, SOCK_KIND_UDP);
    if (!s) {
        return JS_EXCEPTION;
    }
    return JS_NewInt32(ctx, lookup_local_port(s));
}

static const JSCFunctionListEntry g_udp_proto[] = {
    JS_CFUNC_DEF("send_to", 3, js_udp_send_to),
    JS_CFUNC_DEF("recv_from", 0, js_udp_recv_from),
    JS_CFUNC_DEF("close", 0, js_udp_close),
    JS_CGETSET_DEF("local_port", js_udp_get_local_port, NULL),
};

/* ---- module functions ------------------------------------------------------------------ */

static JSValue js_socket_connect(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    (void)this_val;
    const char* host = arg_str(ctx, argc, argv, 0, "connect");
    if (!host) {
        return JS_EXCEPTION;
    }
    uint16_t port = 0;
    int64_t tmo = 0;
    if (argc < 2 || !JS_IsNumber(argv[1])) {
        JS_FreeCString(ctx, host);
        return JS_ThrowTypeError(ctx, "connect: Port erwartet");
    }
    if (arg_port(ctx, argc, argv, 1, "connect", 0, &port) < 0 ||
        arg_int_opt(ctx, argc, argv, 2, "connect", SOCK_CONNECT_DEF_MS, &tmo) < 0) {
        JS_FreeCString(ctx, host);
        return JS_EXCEPTION;
    }
    ttos_sockaddr_t to;
    memset(&to, 0, sizeof(to));
    int64_t rc = qjs_net_resolve_host(host, to.addr);
    JS_FreeCString(ctx, host);
    if (rc < 0) {
        return qjs_throw_oserror(ctx, rc);
    }
    to.port = port;
    int64_t h = ttos_net_socket(TTOS_NET_TCP);
    if (h < 0) {
        return qjs_throw_oserror(ctx, h);
    }
    rc = ttos_net_connect(h, &to, tmo);
    if (rc < 0) {
        (void)ttos_net_close(h);
        return qjs_throw_oserror(ctx, rc);
    }
    return sock_wrap(ctx, h, SOCK_KIND_TCP, 0, &to);
}

static JSValue js_socket_listen(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    (void)this_val;
    if (argc < 1 || !JS_IsNumber(argv[0])) {
        return JS_ThrowTypeError(ctx, "listen: Port erwartet");
    }
    uint16_t port = 0;
    if (arg_port(ctx, argc, argv, 0, "listen", 0, &port) < 0) {
        return JS_EXCEPTION;
    }
    int64_t h = ttos_net_socket(TTOS_NET_TCP);
    if (h < 0) {
        return qjs_throw_oserror(ctx, h);
    }
    int64_t rc = ttos_net_bind(h, port);
    if (rc >= 0) {
        rc = ttos_net_listen(h);
    }
    if (rc < 0) {
        (void)ttos_net_close(h);
        return qjs_throw_oserror(ctx, rc);
    }
    return sock_wrap(ctx, h, SOCK_KIND_SERVER, port, NULL);
}

static JSValue js_socket_udp(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    (void)this_val;
    uint16_t port = 0;
    if (arg_port(ctx, argc, argv, 0, "udp", 0, &port) < 0) {
        return JS_EXCEPTION;
    }
    int64_t h = ttos_net_socket(TTOS_NET_UDP);
    if (h < 0) {
        return qjs_throw_oserror(ctx, h);
    }
    if (port != 0) {
        int64_t rc = ttos_net_bind(h, port);
        if (rc < 0) {
            (void)ttos_net_close(h);
            return qjs_throw_oserror(ctx, rc);
        }
    }
    return sock_wrap(ctx, h, SOCK_KIND_UDP, port, NULL);
}

static JSValue js_socket_resolve(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    (void)this_val;
    const char* name = arg_str(ctx, argc, argv, 0, "resolve");
    if (!name) {
        return JS_EXCEPTION;
    }
    int64_t tmo = 0;
    if (arg_int_opt(ctx, argc, argv, 1, "resolve", SOCK_RESOLVE_DEF_MS, &tmo) < 0) {
        JS_FreeCString(ctx, name);
        return JS_EXCEPTION;
    }
    ttos_sockaddr_t sa;
    memset(&sa, 0, sizeof(sa));
    int64_t rc = ttos_net_resolve(name, &sa, tmo);
    JS_FreeCString(ctx, name);
    if (rc < 0) {
        return qjs_throw_oserror(ctx, rc);
    }
    return qjs_new_ipv4_string(ctx, sa.addr);
}

static JSValue js_socket_ping(JSContext* ctx, JSValueConst this_val, int argc, JSValueConst* argv) {
    (void)this_val;
    return qjs_net_ping_value(ctx, argc, argv, "ping");
}

/* Shared with ttos.ping (mod_ttos.c): ping(host, timeout_ms=2000) -> ms. */
JSValue qjs_net_ping_value(JSContext* ctx, int argc, JSValueConst* argv, const char* what) {
    const char* host = arg_str(ctx, argc, argv, 0, what);
    if (!host) {
        return JS_EXCEPTION;
    }
    int64_t tmo = 0;
    if (arg_int_opt(ctx, argc, argv, 1, what, SOCK_PING_DEF_MS, &tmo) < 0) {
        JS_FreeCString(ctx, host);
        return JS_EXCEPTION;
    }
    ttos_sockaddr_t to;
    memset(&to, 0, sizeof(to));
    int64_t rc = qjs_net_resolve_host(host, to.addr);
    JS_FreeCString(ctx, host);
    if (rc < 0) {
        return qjs_throw_oserror(ctx, rc);
    }
    rc = ttos_net_ping(&to, tmo);
    if (rc < 0) {
        return qjs_throw_oserror(ctx, rc);
    }
    return JS_NewInt64(ctx, rc);
}

/* The exported classes cannot be constructed directly. */
static JSValue js_sock_ctor(JSContext* ctx, JSValueConst new_target, int argc, JSValueConst* argv) {
    (void)new_target; (void)argc; (void)argv;
    return JS_ThrowTypeError(ctx, "socket: Objekte ueber connect(), listen() oder udp() erzeugen");
}

/* ---- init --------------------------------------------------------------------------------- */

static int class_init(JSContext* ctx, JSValueConst ns, sock_kind_t kind,
                      const JSCFunctionListEntry* tab, int len) {
    JSRuntime* rt = JS_GetRuntime(ctx);
    if (g_class_id[kind] == 0) {
        JS_NewClassID(&g_class_id[kind]);
    }
    if (!JS_IsRegisteredClass(rt, g_class_id[kind])) {
        JSClassDef def;
        memset(&def, 0, sizeof(def));
        def.class_name = g_class_names[kind];
        def.finalizer = sock_finalizer;
        if (JS_NewClass(rt, g_class_id[kind], &def) < 0) {
            JS_ThrowInternalError(ctx, "socket: Klasse %s nicht registrierbar", g_class_names[kind]);
            return -1;
        }
    }
    JSValue proto = JS_NewObject(ctx);
    if (JS_IsException(proto)) {
        return -1;
    }
    JS_SetPropertyFunctionList(ctx, proto, tab, len);
    JSValue ctor = JS_NewCFunction2(ctx, (JSCFunction*)js_sock_ctor, g_class_names[kind], 0,
                                    JS_CFUNC_constructor_or_func, 0);
    if (JS_IsException(ctor)) {
        JS_FreeValue(ctx, proto);
        return -1;
    }
    JS_SetConstructor(ctx, ctor, proto);
    JS_SetClassProto(ctx, g_class_id[kind], proto);   /* takes ownership of proto */
    return JS_DefinePropertyValueStr(ctx, ns, g_class_names[kind], ctor,
                                     JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE) < 0 ? -1 : 0;
}

int qjs_socket_init(JSContext* ctx, JSValueConst ns) {
    JSValue global = JS_GetGlobalObject(ctx);
    g_ctor_array_buffer = JS_GetPropertyStr(ctx, global, "ArrayBuffer");
    g_ctor_uint8_array = JS_GetPropertyStr(ctx, global, "Uint8Array");
    JS_FreeValue(ctx, global);
    if (JS_IsException(g_ctor_array_buffer) || JS_IsException(g_ctor_uint8_array)) {
        return -1;
    }
    if (class_init(ctx, ns, SOCK_KIND_TCP, g_tcp_proto, (int)(sizeof(g_tcp_proto) / sizeof(g_tcp_proto[0]))) < 0 ||
        class_init(ctx, ns, SOCK_KIND_SERVER, g_server_proto,
                   (int)(sizeof(g_server_proto) / sizeof(g_server_proto[0]))) < 0 ||
        class_init(ctx, ns, SOCK_KIND_UDP, g_udp_proto, (int)(sizeof(g_udp_proto) / sizeof(g_udp_proto[0]))) < 0) {
        return -1;
    }
    if (qjs_set_function(ctx, ns, "connect", js_socket_connect, 2) < 0 ||
        qjs_set_function(ctx, ns, "listen", js_socket_listen, 1) < 0 ||
        qjs_set_function(ctx, ns, "udp", js_socket_udp, 0) < 0 ||
        qjs_set_function(ctx, ns, "resolve", js_socket_resolve, 1) < 0 ||
        qjs_set_function(ctx, ns, "ping", js_socket_ping, 1) < 0) {
        return -1;
    }
    return 0;
}
