/* TTOS 1.0 - libttos network & AI bridge API (spec rev 6 §4.6, §10.8)
 *
 * Thin wrappers around the raw syscalls 29-44 plus pure user-space helpers
 * for IPv4 text conversion. All wrappers return the kernel result unchanged
 * (>= 0 success, TTOS_ERR_* < 0); errno is not touched here.
 */

#include "ttos.h"

/* ---- syscall wrappers ------------------------------------------------------- */

int64_t ttos_net_socket(uint32_t type) {
    return ttos_syscall1(TTOS_SYS_NET_SOCKET, (uint64_t)type);
}

int64_t ttos_net_bind(int64_t h, uint16_t port) {
    return ttos_syscall2(TTOS_SYS_NET_BIND, (uint64_t)h, (uint64_t)port);
}

int64_t ttos_net_listen(int64_t h) {
    return ttos_syscall1(TTOS_SYS_NET_LISTEN, (uint64_t)h);
}

int64_t ttos_net_accept(int64_t h, ttos_sockaddr_t* peer_or_null, int64_t timeout_ms) {
    return ttos_syscall3(TTOS_SYS_NET_ACCEPT, (uint64_t)h, (uint64_t)(uintptr_t)peer_or_null,
                         (uint64_t)timeout_ms);
}

int64_t ttos_net_connect(int64_t h, const ttos_sockaddr_t* to, int64_t timeout_ms) {
    return ttos_syscall3(TTOS_SYS_NET_CONNECT, (uint64_t)h, (uint64_t)(uintptr_t)to,
                         (uint64_t)timeout_ms);
}

int64_t ttos_net_send(int64_t h, const void* buf, size_t len, int64_t timeout_ms) {
    return ttos_syscall4(TTOS_SYS_NET_SEND, (uint64_t)h, (uint64_t)(uintptr_t)buf, (uint64_t)len,
                         (uint64_t)timeout_ms);
}

int64_t ttos_net_recv(int64_t h, void* buf, size_t len, int64_t timeout_ms) {
    return ttos_syscall4(TTOS_SYS_NET_RECV, (uint64_t)h, (uint64_t)(uintptr_t)buf, (uint64_t)len,
                         (uint64_t)timeout_ms);
}

int64_t ttos_net_sendto(int64_t h, const void* buf, size_t len, const ttos_sockaddr_t* to) {
    return ttos_syscall4(TTOS_SYS_NET_SENDTO, (uint64_t)h, (uint64_t)(uintptr_t)buf, (uint64_t)len,
                         (uint64_t)(uintptr_t)to);
}

int64_t ttos_net_recvfrom(int64_t h, void* buf, size_t len, ttos_sockaddr_t* from_or_null,
                          int64_t timeout_ms) {
    return ttos_syscall5(TTOS_SYS_NET_RECVFROM, (uint64_t)h, (uint64_t)(uintptr_t)buf,
                         (uint64_t)len, (uint64_t)(uintptr_t)from_or_null, (uint64_t)timeout_ms);
}

int64_t ttos_net_close(int64_t h) {
    return ttos_syscall1(TTOS_SYS_NET_CLOSE, (uint64_t)h);
}

int64_t ttos_net_info(ttos_net_info_t* out) {
    return ttos_syscall1(TTOS_SYS_NET_INFO, (uint64_t)(uintptr_t)out);
}

int64_t ttos_net_conns(ttos_net_conn_t* out, size_t max) {
    return ttos_syscall2(TTOS_SYS_NET_CONNS, (uint64_t)(uintptr_t)out, (uint64_t)max);
}

int64_t ttos_net_resolve(const char* name, ttos_sockaddr_t* out, int64_t timeout_ms) {
    size_t len = name ? strlen(name) : 0;
    return ttos_syscall4(TTOS_SYS_NET_RESOLVE, (uint64_t)(uintptr_t)name, (uint64_t)len,
                         (uint64_t)(uintptr_t)out, (uint64_t)timeout_ms);
}

int64_t ttos_net_ping(const ttos_sockaddr_t* to, int64_t timeout_ms) {
    return ttos_syscall2(TTOS_SYS_NET_PING, (uint64_t)(uintptr_t)to, (uint64_t)timeout_ms);
}

int64_t ttos_net_killswitch(uint32_t on) {
    return ttos_syscall1(TTOS_SYS_NET_KILLSWITCH, (uint64_t)on);
}

int64_t ttos_ai_ask(const char* prompt, size_t len, char* out, size_t cap, int64_t timeout_ms) {
    /* The answer is not NUL-terminated (spec rev 6 §10.8). */
    return ttos_syscall5(TTOS_SYS_AI_ASK, (uint64_t)(uintptr_t)prompt, (uint64_t)len,
                         (uint64_t)(uintptr_t)out, (uint64_t)cap, (uint64_t)timeout_ms);
}

/* ---- pure user-space helpers ------------------------------------------------ */

int64_t ttos_net_parse_ipv4(const char* s, uint8_t out[4]) {
    if (!s || !out) {
        return TTOS_ERR_INVAL;
    }
    uint8_t tmp[4];
    size_t pos = 0;
    for (int part = 0; part < 4; ++part) {
        if (part > 0) {
            if (s[pos] != '.') {
                return TTOS_ERR_INVAL;
            }
            ++pos;
        }
        unsigned value = 0;
        int digits = 0;
        while (s[pos] >= '0' && s[pos] <= '9') {
            value = value * 10u + (unsigned)(s[pos] - '0');
            ++digits;
            ++pos;
            if (digits > 3 || value > 255u) {
                return TTOS_ERR_INVAL;
            }
        }
        if (digits == 0) {
            return TTOS_ERR_INVAL;
        }
        tmp[part] = (uint8_t)value;
    }
    if (s[pos] != '\0') {
        return TTOS_ERR_INVAL;
    }
    for (int i = 0; i < 4; ++i) {
        out[i] = tmp[i];
    }
    return 0;
}

size_t ttos_net_format_ipv4(const uint8_t addr[4], char* out, size_t cap) {
    char text[16];   /* "255.255.255.255" + NUL */
    size_t len = 0;
    if (!addr) {
        if (out && cap > 0) {
            out[0] = '\0';
        }
        return 0;
    }
    for (int i = 0; i < 4; ++i) {
        if (i > 0) {
            text[len++] = '.';
        }
        unsigned v = addr[i];
        if (v >= 100u) {
            text[len++] = (char)('0' + v / 100u);
            v %= 100u;
            text[len++] = (char)('0' + v / 10u);
            text[len++] = (char)('0' + v % 10u);
        } else if (v >= 10u) {
            text[len++] = (char)('0' + v / 10u);
            text[len++] = (char)('0' + v % 10u);
        } else {
            text[len++] = (char)('0' + v);
        }
    }
    text[len] = '\0';
    if (out && cap > 0) {
        /* Writes the full text + NUL only if it fits; otherwise a truncated,
         * still NUL-terminated prefix (snprintf-like). */
        size_t n = len < cap - 1u ? len : cap - 1u;
        for (size_t i = 0; i < n; ++i) {
            out[i] = text[i];
        }
        out[n] = '\0';
    }
    return len;
}
