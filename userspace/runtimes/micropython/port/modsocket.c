/* TTOS 1.0 - MicroPython module `socket` (spec rev 6 §7.12)
 *
 * CPython-compatible subset on top of the libttos network API (spec §10.8).
 * Errors are raised as OSError(errno) with a POSITIVE POSIX errno obtained via
 * ttos_err_to_errno (deliberately unlike module `ttos`, which keeps negative
 * TTOS_ERR_* codes). There is no finalizer: sockets left open are closed by the
 * kernel when the process ends (spec §4.3 E8).
 */

#include <string.h>
#include "ttos.h"

#include "py/mphal.h"
#include "py/obj.h"
#include "py/objstr.h"
#include "py/objtuple.h"
#include "py/parsenum.h"
#include "py/runtime.h"

/* ---- constants (spec §7.12) ------------------------------------------------- */

#define SOCK_AF_INET        2
#define SOCK_STREAM         1
#define SOCK_DGRAM          2
#define SOCK_SOL_SOCKET     1
#define SOCK_SO_REUSEADDR   2
#define SOCK_IPPROTO_TCP    6
#define SOCK_IPPROTO_UDP    17

/* POSIX errno values used directly by this module (Linux numbering, §10.5). */
#define SOCK_EBADF          9
#define SOCK_EINVAL         22
#define SOCK_EAFNOSUPPORT   97
#define SOCK_EADDRNOTAVAIL  99
#define SOCK_ENOTCONN       107
#define SOCK_ETIMEDOUT      110

#define SOCK_RESOLVE_MS     5000    /* name resolution of connect/sendto/getaddrinfo */
#define SOCK_CONNECT_MS     30000   /* connect() on a blocking socket               */
#define SOCK_BLOCKING       (-1)    /* timeout_ms of a blocking socket              */

typedef struct _sock_obj_t {
    mp_obj_base_t   base;
    int64_t         h;              /* socket handle, -1 after close()           */
    int64_t         timeout_ms;     /* -1 blocking, 0 non-blocking, > 0 timeout  */
    uint8_t         type;           /* SOCK_STREAM / SOCK_DGRAM                  */
    uint8_t         has_peer;
    uint16_t        local_port;     /* 0 = unknown (ephemeral, looked up lazily) */
    ttos_sockaddr_t peer;
} sock_obj_t;

static const mp_obj_type_t sock_type;

/* ---- shared port helpers (declared in mphalport.h) ---------------------------- */

NORETURN static void sock_raise(int64_t err) {
    int e = ttos_err_to_errno(err);
    mp_raise_OSError(e > 0 ? e : SOCK_EINVAL);
}

int64_t mp_ttos_resolve_host(const char *host, uint8_t out[4]) {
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

mp_obj_t mp_ttos_ipv4_str(const uint8_t addr[4]) {
    char buf[16];
    size_t n = ttos_net_format_ipv4(addr, buf, sizeof(buf));
    if (n >= sizeof(buf)) {
        n = sizeof(buf) - 1;
    }
    return mp_obj_new_str(buf, n);
}

/* Length of a valid UTF-8 sequence at p (1..4), 0 if invalid. */
static size_t utf8_seq_len(const uint8_t *p, size_t avail) {
    uint8_t c = p[0];
    if (c < 0x80) {
        return 1;
    }
    size_t n;
    uint32_t cp;
    if (c >= 0xC2 && c <= 0xDF) {
        n = 2; cp = c & 0x1Fu;
    } else if (c >= 0xE0 && c <= 0xEF) {
        n = 3; cp = c & 0x0Fu;
    } else if (c >= 0xF0 && c <= 0xF4) {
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

mp_obj_t mp_ttos_new_str_lossy(const uint8_t *data, size_t len) {
    vstr_t vstr;
    vstr_init(&vstr, len + 1);
    size_t i = 0;
    while (i < len) {
        size_t n = utf8_seq_len(data + i, len - i);
        if (n == 0) {
            vstr_add_strn(&vstr, "\xEF\xBF\xBD", 3);   /* U+FFFD */
            ++i;
        } else {
            vstr_add_strn(&vstr, (const char *)data + i, n);
            i += n;
        }
    }
    return mp_obj_new_str_from_vstr(&vstr);
}

/* ---- argument helpers --------------------------------------------------------- */

static sock_obj_t *sock_open_self(mp_obj_t self_in) {
    sock_obj_t *self = MP_OBJ_TO_PTR(self_in);
    if (self->h < 0) {
        mp_raise_OSError(SOCK_EBADF);
    }
    return self;
}

/* (host, port) -> sockaddr. Names are resolved with SOCK_RESOLVE_MS. */
static void parse_address(mp_obj_t addr_in, ttos_sockaddr_t *out) {
    mp_obj_t *items;
    mp_obj_get_array_fixed_n(addr_in, 2, &items);
    const char *host = mp_obj_str_get_str(items[0]);
    mp_int_t port = mp_obj_get_int(items[1]);
    if (port < 0 || port > 65535) {
        mp_raise_msg(&mp_type_OverflowError, MP_ERROR_TEXT("port must be 0-65535"));
    }
    memset(out, 0, sizeof(*out));
    int64_t rc = mp_ttos_resolve_host(host, out->addr);
    if (rc < 0) {
        sock_raise(rc);
    }
    out->port = (uint16_t)port;
    out->_pad = 0;
}

static mp_obj_t address_tuple(const ttos_sockaddr_t *sa) {
    mp_obj_t t[2] = { mp_ttos_ipv4_str(sa->addr), MP_OBJ_NEW_SMALL_INT(sa->port) };
    return mp_obj_new_tuple(2, t);
}

/* Read-only buffer of bytes / bytearray / memoryview; str -> TypeError. */
static void get_data(mp_obj_t data, mp_buffer_info_t *bufinfo) {
    if (mp_obj_is_str(data)) {
        mp_raise_TypeError(MP_ERROR_TEXT("a bytes-like object is required, not 'str'"));
    }
    mp_get_buffer_raise(data, bufinfo, MP_BUFFER_READ);
}

/* Timeout for ACCEPT/SEND/RECV/RECVFROM: blocking -> TTOS_NET_FOREVER. */
static int64_t io_timeout(const sock_obj_t *self) {
    return (self->timeout_ms < 0) ? TTOS_NET_FOREVER : self->timeout_ms;
}

static mp_int_t recv_size(mp_obj_t n_in) {
    mp_int_t n = mp_obj_get_int(n_in);
    if (n < 0) {
        mp_raise_ValueError(MP_ERROR_TEXT("negative buffersize in recv"));
    }
    if (n > (mp_int_t)TTOS_NET_IO_MAX) {
        n = (mp_int_t)TTOS_NET_IO_MAX;
    }
    return n;
}

static mp_obj_t sock_new(int64_t h, uint8_t type) {
    sock_obj_t *s = mp_obj_malloc(sock_obj_t, &sock_type);
    s->h = h;
    s->timeout_ms = SOCK_BLOCKING;
    s->type = type;
    s->has_peer = 0;
    s->local_port = 0;
    memset(&s->peer, 0, sizeof(s->peer));
    return MP_OBJ_FROM_PTR(s);
}

/* Local port of an ephemeral socket: unique match in the connection list of
 * this process (same protocol, same peer or no peer). 0 if not determinable. */
static uint16_t lookup_local_port(sock_obj_t *self) {
    if (self->local_port != 0) {
        return self->local_port;
    }
    ttos_net_conn_t *conns = m_new(ttos_net_conn_t, TTOS_NET_CONN_MAX);
    int64_t cnt = ttos_net_conns(conns, TTOS_NET_CONN_MAX);
    uint32_t pid = (uint32_t)ttos_getpid();
    uint8_t proto = (self->type == SOCK_STREAM) ? TTOS_NET_TCP : TTOS_NET_UDP;
    uint16_t found = 0;
    int matches = 0;
    for (int64_t i = 0; i < cnt; ++i) {
        const ttos_net_conn_t *c = &conns[i];
        if (c->pid != pid || c->proto != proto || c->local_port == 0) {
            continue;
        }
        if (self->has_peer) {
            if (memcmp(c->remote_addr, self->peer.addr, 4) != 0 || c->remote_port != self->peer.port) {
                continue;
            }
        } else if (proto == TTOS_NET_TCP && c->state != TTOS_TCP_LISTEN) {
            continue;
        }
        found = c->local_port;
        ++matches;
    }
    m_del(ttos_net_conn_t, conns, TTOS_NET_CONN_MAX);
    if (matches == 1) {
        self->local_port = found;
        return found;
    }
    return 0;
}

/* ---- socket type ------------------------------------------------------------- */

static mp_obj_t sock_make_new(const mp_obj_type_t *type, size_t n_args, size_t n_kw,
                              const mp_obj_t *all_args) {
    (void)type;
    enum { ARG_family, ARG_type, ARG_proto };
    static const mp_arg_t allowed[] = {
        { MP_QSTR_family, MP_ARG_INT, { .u_int = SOCK_AF_INET } },
        { MP_QSTR_type,   MP_ARG_INT, { .u_int = SOCK_STREAM } },
        { MP_QSTR_proto,  MP_ARG_INT, { .u_int = 0 } },
    };
    mp_arg_val_t args[MP_ARRAY_SIZE(allowed)];
    mp_arg_parse_all_kw_array(n_args, n_kw, all_args, MP_ARRAY_SIZE(allowed), allowed, args);

    if (args[ARG_family].u_int != SOCK_AF_INET) {
        mp_raise_OSError(SOCK_EAFNOSUPPORT);
    }
    mp_int_t st = args[ARG_type].u_int;
    mp_int_t proto = args[ARG_proto].u_int;
    if (st != SOCK_STREAM && st != SOCK_DGRAM) {
        mp_raise_OSError(SOCK_EINVAL);
    }
    if (proto != 0 && !((st == SOCK_STREAM && proto == SOCK_IPPROTO_TCP) ||
                        (st == SOCK_DGRAM && proto == SOCK_IPPROTO_UDP))) {
        mp_raise_OSError(SOCK_EINVAL);
    }
    int64_t h = ttos_net_socket(st == SOCK_STREAM ? TTOS_NET_TCP : TTOS_NET_UDP);
    if (h < 0) {
        sock_raise(h);
    }
    return sock_new(h, (uint8_t)st);
}

static void sock_print(const mp_print_t *print, mp_obj_t self_in, mp_print_kind_t kind) {
    (void)kind;
    sock_obj_t *self = MP_OBJ_TO_PTR(self_in);
    mp_printf(print, "<socket fileno=%d type=%d>", (int)self->h, (int)self->type);
}

static mp_obj_t sock_connect(mp_obj_t self_in, mp_obj_t addr_in) {
    sock_obj_t *self = sock_open_self(self_in);
    ttos_sockaddr_t to;
    parse_address(addr_in, &to);
    int64_t tmo = (self->timeout_ms < 0) ? SOCK_CONNECT_MS : self->timeout_ms;
    int64_t rc = ttos_net_connect(self->h, &to, tmo);
    if (rc < 0) {
        sock_raise(rc);
    }
    self->peer = to;
    self->has_peer = 1;
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_2(sock_connect_obj, sock_connect);

static mp_obj_t sock_bind(mp_obj_t self_in, mp_obj_t addr_in) {
    sock_obj_t *self = sock_open_self(self_in);
    mp_obj_t *items;
    mp_obj_get_array_fixed_n(addr_in, 2, &items);
    const char *host = mp_obj_str_get_str(items[0]);
    mp_int_t port = mp_obj_get_int(items[1]);
    if (port < 0 || port > 65535) {
        mp_raise_msg(&mp_type_OverflowError, MP_ERROR_TEXT("port must be 0-65535"));
    }
    if (host[0] != '\0' && strcmp(host, "0.0.0.0") != 0) {
        uint8_t want[4];
        ttos_net_info_t info;
        memset(&info, 0, sizeof(info));
        if (ttos_net_parse_ipv4(host, want) != 0 || ttos_net_info(&info) < 0 ||
            !info.configured || memcmp(want, info.ip, 4) != 0) {
            mp_raise_OSError(SOCK_EADDRNOTAVAIL);
        }
    }
    int64_t rc = ttos_net_bind(self->h, (uint16_t)port);
    if (rc < 0) {
        sock_raise(rc);
    }
    self->local_port = (uint16_t)port;
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_2(sock_bind_obj, sock_bind);

static mp_obj_t sock_listen(size_t n_args, const mp_obj_t *args) {
    sock_obj_t *self = sock_open_self(args[0]);
    if (n_args > 1) {
        (void)mp_obj_get_int(args[1]);   /* backlog is always 1 (spec §7.12) */
    }
    int64_t rc = ttos_net_listen(self->h);
    if (rc < 0) {
        sock_raise(rc);
    }
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(sock_listen_obj, 1, 2, sock_listen);

static mp_obj_t sock_accept(mp_obj_t self_in) {
    sock_obj_t *self = sock_open_self(self_in);
    ttos_sockaddr_t peer;
    memset(&peer, 0, sizeof(peer));
    int64_t h = ttos_net_accept(self->h, &peer, io_timeout(self));
    if (h < 0) {
        sock_raise(h);
    }
    mp_obj_t client = sock_new(h, SOCK_STREAM);
    sock_obj_t *c = MP_OBJ_TO_PTR(client);
    c->peer = peer;
    c->has_peer = 1;
    c->local_port = self->local_port;
    mp_obj_t t[2] = { client, address_tuple(&peer) };
    return mp_obj_new_tuple(2, t);
}
static MP_DEFINE_CONST_FUN_OBJ_1(sock_accept_obj, sock_accept);

static mp_obj_t sock_send(mp_obj_t self_in, mp_obj_t data) {
    sock_obj_t *self = sock_open_self(self_in);
    mp_buffer_info_t bufinfo;
    get_data(data, &bufinfo);
    int64_t rc = ttos_net_send(self->h, bufinfo.buf, bufinfo.len, io_timeout(self));
    if (rc < 0) {
        sock_raise(rc);
    }
    return mp_obj_new_int_from_ll(rc);
}
static MP_DEFINE_CONST_FUN_OBJ_2(sock_send_obj, sock_send);

static mp_obj_t sock_sendall(mp_obj_t self_in, mp_obj_t data) {
    sock_obj_t *self = sock_open_self(self_in);
    mp_buffer_info_t bufinfo;
    get_data(data, &bufinfo);
    const uint8_t *p = bufinfo.buf;
    size_t left = bufinfo.len;
    while (left > 0) {
        int64_t rc = ttos_net_send(self->h, p, left, io_timeout(self));
        if (rc == TTOS_ERR_TIMEOUT) {
            mp_raise_OSError(SOCK_ETIMEDOUT);
        }
        if (rc < 0) {
            sock_raise(rc);
        }
        if (rc == 0) {
            /* A TCP send never accepts 0 bytes for len > 0; treat as reset. */
            sock_raise(TTOS_ERR_CONNRESET);
        }
        p += rc;
        left -= (size_t)rc;
    }
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_2(sock_sendall_obj, sock_sendall);

static mp_obj_t sock_recv(mp_obj_t self_in, mp_obj_t n_in) {
    sock_obj_t *self = sock_open_self(self_in);
    mp_int_t n = recv_size(n_in);
    if (n == 0) {
        return mp_const_empty_bytes;
    }
    vstr_t vstr;
    vstr_init_len(&vstr, (size_t)n);
    int64_t rc = ttos_net_recv(self->h, vstr.buf, (size_t)n, io_timeout(self));
    if (rc < 0) {
        vstr_clear(&vstr);
        sock_raise(rc);
    }
    vstr.len = (size_t)rc;
    return mp_obj_new_bytes_from_vstr(&vstr);
}
static MP_DEFINE_CONST_FUN_OBJ_2(sock_recv_obj, sock_recv);

static mp_obj_t sock_sendto(mp_obj_t self_in, mp_obj_t data, mp_obj_t addr_in) {
    sock_obj_t *self = sock_open_self(self_in);
    mp_buffer_info_t bufinfo;
    get_data(data, &bufinfo);
    ttos_sockaddr_t to;
    parse_address(addr_in, &to);
    int64_t rc = ttos_net_sendto(self->h, bufinfo.buf, bufinfo.len, &to);
    if (rc < 0) {
        sock_raise(rc);
    }
    return mp_obj_new_int_from_ll(rc);
}
static MP_DEFINE_CONST_FUN_OBJ_3(sock_sendto_obj, sock_sendto);

static mp_obj_t sock_recvfrom(mp_obj_t self_in, mp_obj_t n_in) {
    sock_obj_t *self = sock_open_self(self_in);
    mp_int_t n = recv_size(n_in);
    vstr_t vstr;
    vstr_init_len(&vstr, n > 0 ? (size_t)n : 1);
    ttos_sockaddr_t from;
    memset(&from, 0, sizeof(from));
    int64_t rc = ttos_net_recvfrom(self->h, vstr.buf, n > 0 ? (size_t)n : 1, &from,
                                   io_timeout(self));
    if (rc < 0) {
        vstr_clear(&vstr);
        sock_raise(rc);
    }
    vstr.len = (n > 0) ? (size_t)rc : 0;
    mp_obj_t t[2] = { mp_obj_new_bytes_from_vstr(&vstr), address_tuple(&from) };
    return mp_obj_new_tuple(2, t);
}
static MP_DEFINE_CONST_FUN_OBJ_2(sock_recvfrom_obj, sock_recvfrom);

static mp_obj_t sock_settimeout(mp_obj_t self_in, mp_obj_t value) {
    sock_obj_t *self = sock_open_self(self_in);
    if (value == mp_const_none) {
        self->timeout_ms = SOCK_BLOCKING;
        return mp_const_none;
    }
    mp_float_t secs = mp_obj_get_float(value);
    if (secs < 0) {
        mp_raise_ValueError(MP_ERROR_TEXT("Timeout value out of range"));
    }
    if (secs == 0) {
        self->timeout_ms = TTOS_NET_NOWAIT;
        return mp_const_none;
    }
    mp_float_t ms = secs * (mp_float_t)1000.0 + (mp_float_t)0.5;
    int64_t v;
    if (ms >= (mp_float_t)TTOS_NET_TIMEOUT_MAX) {
        v = TTOS_NET_TIMEOUT_MAX;
    } else {
        v = (int64_t)ms;
        if (v < 1) {
            v = 1;
        }
    }
    self->timeout_ms = v;
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_2(sock_settimeout_obj, sock_settimeout);

static mp_obj_t sock_gettimeout(mp_obj_t self_in) {
    sock_obj_t *self = MP_OBJ_TO_PTR(self_in);
    if (self->timeout_ms < 0) {
        return mp_const_none;
    }
    return mp_obj_new_float((mp_float_t)self->timeout_ms / (mp_float_t)1000.0);
}
static MP_DEFINE_CONST_FUN_OBJ_1(sock_gettimeout_obj, sock_gettimeout);

static mp_obj_t sock_setblocking(mp_obj_t self_in, mp_obj_t flag) {
    sock_obj_t *self = sock_open_self(self_in);
    self->timeout_ms = mp_obj_is_true(flag) ? SOCK_BLOCKING : TTOS_NET_NOWAIT;
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_2(sock_setblocking_obj, sock_setblocking);

static mp_obj_t sock_setsockopt(size_t n_args, const mp_obj_t *args) {
    (void)n_args;
    (void)sock_open_self(args[0]);
    mp_int_t level = mp_obj_get_int(args[1]);
    mp_int_t opt = mp_obj_get_int(args[2]);
    if (level == SOCK_SOL_SOCKET && opt == SOCK_SO_REUSEADDR) {
        return mp_const_none;   /* accepted without effect (spec §7.12) */
    }
    mp_raise_OSError(SOCK_EINVAL);
}
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(sock_setsockopt_obj, 4, 4, sock_setsockopt);

static mp_obj_t sock_getsockname(mp_obj_t self_in) {
    sock_obj_t *self = sock_open_self(self_in);
    ttos_sockaddr_t sa;
    memset(&sa, 0, sizeof(sa));
    ttos_net_info_t info;
    memset(&info, 0, sizeof(info));
    if (ttos_net_info(&info) >= 0 && info.configured) {
        memcpy(sa.addr, info.ip, 4);
    }
    sa.port = lookup_local_port(self);
    return address_tuple(&sa);
}
static MP_DEFINE_CONST_FUN_OBJ_1(sock_getsockname_obj, sock_getsockname);

static mp_obj_t sock_getpeername(mp_obj_t self_in) {
    sock_obj_t *self = sock_open_self(self_in);
    if (!self->has_peer) {
        mp_raise_OSError(SOCK_ENOTCONN);
    }
    return address_tuple(&self->peer);
}
static MP_DEFINE_CONST_FUN_OBJ_1(sock_getpeername_obj, sock_getpeername);

static mp_obj_t sock_fileno(mp_obj_t self_in) {
    sock_obj_t *self = sock_open_self(self_in);
    return mp_obj_new_int_from_ll(self->h);
}
static MP_DEFINE_CONST_FUN_OBJ_1(sock_fileno_obj, sock_fileno);

static mp_obj_t sock_close(mp_obj_t self_in) {
    sock_obj_t *self = MP_OBJ_TO_PTR(self_in);
    if (self->h >= 0) {
        int64_t h = self->h;
        self->h = -1;
        (void)ttos_net_close(h);
    }
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_1(sock_close_obj, sock_close);

static mp_obj_t sock_enter(mp_obj_t self_in) {
    return self_in;
}
static MP_DEFINE_CONST_FUN_OBJ_1(sock_enter_obj, sock_enter);

static mp_obj_t sock_exit(size_t n_args, const mp_obj_t *args) {
    (void)n_args;
    return sock_close(args[0]);
}
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(sock_exit_obj, 4, 4, sock_exit);

static const mp_rom_map_elem_t sock_locals_table[] = {
    { MP_ROM_QSTR(MP_QSTR_connect),     MP_ROM_PTR(&sock_connect_obj) },
    { MP_ROM_QSTR(MP_QSTR_bind),        MP_ROM_PTR(&sock_bind_obj) },
    { MP_ROM_QSTR(MP_QSTR_listen),      MP_ROM_PTR(&sock_listen_obj) },
    { MP_ROM_QSTR(MP_QSTR_accept),      MP_ROM_PTR(&sock_accept_obj) },
    { MP_ROM_QSTR(MP_QSTR_send),        MP_ROM_PTR(&sock_send_obj) },
    { MP_ROM_QSTR(MP_QSTR_sendall),     MP_ROM_PTR(&sock_sendall_obj) },
    { MP_ROM_QSTR(MP_QSTR_recv),        MP_ROM_PTR(&sock_recv_obj) },
    { MP_ROM_QSTR(MP_QSTR_sendto),      MP_ROM_PTR(&sock_sendto_obj) },
    { MP_ROM_QSTR(MP_QSTR_recvfrom),    MP_ROM_PTR(&sock_recvfrom_obj) },
    { MP_ROM_QSTR(MP_QSTR_settimeout),  MP_ROM_PTR(&sock_settimeout_obj) },
    { MP_ROM_QSTR(MP_QSTR_gettimeout),  MP_ROM_PTR(&sock_gettimeout_obj) },
    { MP_ROM_QSTR(MP_QSTR_setblocking), MP_ROM_PTR(&sock_setblocking_obj) },
    { MP_ROM_QSTR(MP_QSTR_setsockopt),  MP_ROM_PTR(&sock_setsockopt_obj) },
    { MP_ROM_QSTR(MP_QSTR_getsockname), MP_ROM_PTR(&sock_getsockname_obj) },
    { MP_ROM_QSTR(MP_QSTR_getpeername), MP_ROM_PTR(&sock_getpeername_obj) },
    { MP_ROM_QSTR(MP_QSTR_fileno),      MP_ROM_PTR(&sock_fileno_obj) },
    { MP_ROM_QSTR(MP_QSTR_close),       MP_ROM_PTR(&sock_close_obj) },
    { MP_ROM_QSTR(MP_QSTR___enter__),   MP_ROM_PTR(&sock_enter_obj) },
    { MP_ROM_QSTR(MP_QSTR___exit__),    MP_ROM_PTR(&sock_exit_obj) },
};
static MP_DEFINE_CONST_DICT(sock_locals_dict, sock_locals_table);

static MP_DEFINE_CONST_OBJ_TYPE(
    sock_type,
    MP_QSTR_socket,
    MP_TYPE_FLAG_NONE,
    make_new, sock_make_new,
    print, sock_print,
    locals_dict, &sock_locals_dict
);

/* ---- module functions ------------------------------------------------------- */

static mp_obj_t mod_socket_getaddrinfo(size_t n_args, const mp_obj_t *pos_args, mp_map_t *kw_args) {
    enum { ARG_host, ARG_port, ARG_family, ARG_type, ARG_proto, ARG_flags };
    static const mp_arg_t allowed[] = {
        { MP_QSTR_host,   MP_ARG_REQUIRED | MP_ARG_OBJ, { .u_obj = MP_OBJ_NULL } },
        { MP_QSTR_port,   MP_ARG_REQUIRED | MP_ARG_OBJ, { .u_obj = MP_OBJ_NULL } },
        { MP_QSTR_family, MP_ARG_INT, { .u_int = 0 } },
        { MP_QSTR_type,   MP_ARG_INT, { .u_int = 0 } },
        { MP_QSTR_proto,  MP_ARG_INT, { .u_int = 0 } },
        { MP_QSTR_flags,  MP_ARG_INT, { .u_int = 0 } },
    };
    mp_arg_val_t args[MP_ARRAY_SIZE(allowed)];
    mp_arg_parse_all(n_args, pos_args, kw_args, MP_ARRAY_SIZE(allowed), allowed, args);

    if (args[ARG_family].u_int != 0 && args[ARG_family].u_int != SOCK_AF_INET) {
        mp_raise_OSError(SOCK_EAFNOSUPPORT);
    }
    mp_int_t port = 0;
    mp_obj_t port_in = args[ARG_port].u_obj;
    if (port_in == mp_const_none) {
        port = 0;
    } else if (mp_obj_is_str(port_in)) {
        port = mp_obj_get_int(mp_parse_num_integer(mp_obj_str_get_str(port_in),
                                                   strlen(mp_obj_str_get_str(port_in)), 10, NULL));
    } else {
        port = mp_obj_get_int(port_in);
    }
    if (port < 0 || port > 65535) {
        mp_raise_msg(&mp_type_OverflowError, MP_ERROR_TEXT("port must be 0-65535"));
    }
    ttos_sockaddr_t sa;
    memset(&sa, 0, sizeof(sa));
    int64_t rc = mp_ttos_resolve_host(mp_obj_str_get_str(args[ARG_host].u_obj), sa.addr);
    if (rc < 0) {
        sock_raise(rc);
    }
    sa.port = (uint16_t)port;
    mp_int_t st = args[ARG_type].u_int ? args[ARG_type].u_int : SOCK_STREAM;
    mp_obj_t entry[5] = {
        MP_OBJ_NEW_SMALL_INT(SOCK_AF_INET),
        MP_OBJ_NEW_SMALL_INT(st),
        MP_OBJ_NEW_SMALL_INT(0),
        MP_OBJ_NEW_QSTR(MP_QSTR_),
        address_tuple(&sa),
    };
    mp_obj_t item = mp_obj_new_tuple(5, entry);
    return mp_obj_new_list(1, &item);
}
static MP_DEFINE_CONST_FUN_OBJ_KW(mod_socket_getaddrinfo_obj, 2, mod_socket_getaddrinfo);

static mp_obj_t mod_socket_gethostbyname(mp_obj_t host_in) {
    uint8_t addr[4];
    int64_t rc = mp_ttos_resolve_host(mp_obj_str_get_str(host_in), addr);
    if (rc < 0) {
        sock_raise(rc);
    }
    return mp_ttos_ipv4_str(addr);
}
static MP_DEFINE_CONST_FUN_OBJ_1(mod_socket_gethostbyname_obj, mod_socket_gethostbyname);

static const mp_rom_map_elem_t mp_module_socket_globals_table[] = {
    { MP_ROM_QSTR(MP_QSTR___name__),      MP_ROM_QSTR(MP_QSTR_socket) },
    { MP_ROM_QSTR(MP_QSTR_socket),        MP_ROM_PTR(&sock_type) },
    { MP_ROM_QSTR(MP_QSTR_getaddrinfo),   MP_ROM_PTR(&mod_socket_getaddrinfo_obj) },
    { MP_ROM_QSTR(MP_QSTR_gethostbyname), MP_ROM_PTR(&mod_socket_gethostbyname_obj) },
    { MP_ROM_QSTR(MP_QSTR_timeout),       MP_ROM_PTR(&mp_type_OSError) },
    { MP_ROM_QSTR(MP_QSTR_AF_INET),       MP_ROM_INT(SOCK_AF_INET) },
    { MP_ROM_QSTR(MP_QSTR_SOCK_STREAM),   MP_ROM_INT(SOCK_STREAM) },
    { MP_ROM_QSTR(MP_QSTR_SOCK_DGRAM),    MP_ROM_INT(SOCK_DGRAM) },
    { MP_ROM_QSTR(MP_QSTR_SOL_SOCKET),    MP_ROM_INT(SOCK_SOL_SOCKET) },
    { MP_ROM_QSTR(MP_QSTR_SO_REUSEADDR),  MP_ROM_INT(SOCK_SO_REUSEADDR) },
    { MP_ROM_QSTR(MP_QSTR_IPPROTO_TCP),   MP_ROM_INT(SOCK_IPPROTO_TCP) },
    { MP_ROM_QSTR(MP_QSTR_IPPROTO_UDP),   MP_ROM_INT(SOCK_IPPROTO_UDP) },
};
static MP_DEFINE_CONST_DICT(mp_module_socket_globals, mp_module_socket_globals_table);

const mp_obj_module_t mp_module_socket = {
    .base = { &mp_type_module },
    .globals = (mp_obj_dict_t *)&mp_module_socket_globals,
};

MP_REGISTER_MODULE(MP_QSTR_socket, mp_module_socket);
