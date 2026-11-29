#include "ttos.h"
#include <stdlib.h>
#include <string.h>

static int fail(const char* name, const char* detail) {
    printf("[nettest] FAIL %s: %s\n", name, detail);
    return 1;
}

static int ok(const char* name) {
    printf("[nettest] %s ok\n", name);
    return 0;
}

static int parse_port(const char* s, uint16_t* out) {
    if (!s || !*s || !out) {
        return 0;
    }
    char* end = NULL;
    long v = strtol(s, &end, 10);
    if (end == s || *end != '\0' || v < 1 || v > 65535) {
        return 0;
    }
    *out = (uint16_t)v;
    return 1;
}

static int ip_eq(const uint8_t a[4], uint8_t b0, uint8_t b1, uint8_t b2, uint8_t b3) {
    return a[0] == b0 && a[1] == b1 && a[2] == b2 && a[3] == b3;
}

static int run_up(void) {
    static const uint8_t expected_mac[6] = {0x52, 0x54, 0x00, 0x12, 0x34, 0x56};
    ttos_net_info_t info;
    memset(&info, 0, sizeof(info));
    if (ttos_net_info(&info) != TTOS_OK) {
        return fail("up", "ttos_net_info fehlgeschlagen");
    }
    if (info.present != 1) {
        return fail("up", "keine NIC");
    }
    if (strcmp(info.nic, "e1000") != 0) {
        return fail("up", "unerwarteter NIC-Name");
    }
    if (memcmp(info.mac, expected_mac, 6) != 0) {
        return fail("up", "unerwartete MAC-Adresse");
    }
    if (info.killswitch != 0) {
        return fail("up", "Kill-Switch aktiv");
    }

    uint64_t start = ttos_uptime_ms();
    while (info.configured == 0) {
        if ((ttos_uptime_ms() - start) >= 15000ULL) {
            return fail("up", "DHCP-Timeout");
        }
        ttos_sleep_ms(100);
        memset(&info, 0, sizeof(info));
        if (ttos_net_info(&info) != TTOS_OK) {
            return fail("up", "ttos_net_info fehlgeschlagen");
        }
        if (info.killswitch != 0) {
            return fail("up", "Kill-Switch aktiviert");
        }
    }

    if (!ip_eq(info.ip, 10, 0, 2, 15)) {
        return fail("up", "IP != 10.0.2.15");
    }
    if (info.prefix_len != 24) {
        return fail("up", "prefix_len != 24");
    }
    if (!ip_eq(info.gateway, 10, 0, 2, 2)) {
        return fail("up", "Gateway != 10.0.2.2");
    }
    return ok("up");
}

static int run_ping(void) {
    ttos_sockaddr_t gw;
    memset(&gw, 0, sizeof(gw));
    gw.addr[0] = 10;
    gw.addr[1] = 0;
    gw.addr[2] = 2;
    gw.addr[3] = 2;

    for (int attempt = 0; attempt < 3; ++attempt) {
        int64_t rtt = ttos_net_ping(&gw, 2000);
        if (rtt >= 0) {
            return ok("ping");
        }
    }
    return fail("ping", "keine Antwort nach 3 Versuchen");
}

static int recv_until_nl(int64_t h, char* buf, size_t cap, uint64_t timeout_ms, size_t* out_len) {
    uint64_t start = ttos_uptime_ms();
    size_t got = 0;
    while (got + 1 < cap) {
        uint64_t elapsed = ttos_uptime_ms() - start;
        if (elapsed >= timeout_ms) {
            return 0;
        }
        int64_t rem = (int64_t)(timeout_ms - elapsed);
        int64_t n = ttos_net_recv(h, buf + got, cap - 1 - got, rem);
        if (n <= 0) {
            return 0;
        }
        got += (size_t)n;
        for (size_t i = 0; i < got; ++i) {
            if (buf[i] == '\n') {
                buf[got] = '\0';
                *out_len = got;
                return 1;
            }
        }
    }
    return 0;
}

static int recv_exact(int64_t h, char* buf, size_t need, uint64_t timeout_ms) {
    uint64_t start = ttos_uptime_ms();
    size_t got = 0;
    while (got < need) {
        uint64_t elapsed = ttos_uptime_ms() - start;
        if (elapsed >= timeout_ms) {
            return 0;
        }
        int64_t rem = (int64_t)(timeout_ms - elapsed);
        int64_t n = ttos_net_recv(h, buf + got, need - got, rem);
        if (n <= 0) {
            return 0;
        }
        got += (size_t)n;
    }
    return 1;
}

static int run_tcp(uint16_t port) {
    int64_t h = ttos_net_socket(TTOS_NET_TCP);
    if (h < 1) {
        return fail("tcp", ttos_strerror(h));
    }
    ttos_sockaddr_t dst;
    memset(&dst, 0, sizeof(dst));
    dst.addr[0] = 10;
    dst.addr[1] = 0;
    dst.addr[2] = 2;
    dst.addr[3] = 2;
    dst.port = port;

    int64_t rc = ttos_net_connect(h, &dst, 5000);
    if (rc != TTOS_OK) {
        ttos_net_close(h);
        return fail("tcp", ttos_strerror(rc));
    }

    char banner[64];
    size_t blen = 0;
    if (!recv_until_nl(h, banner, sizeof(banner), 2000ULL, &blen) ||
        strcmp(banner, "TTOS-ECHO 1\n") != 0) {
        ttos_net_close(h);
        return fail("tcp", "Banner TTOS-ECHO 1 fehlt");
    }

    const char* payload = "nettest-tcp 42\n";
    size_t sent = 0;
    while (sent < 15) {
        int64_t w = ttos_net_send(h, payload + sent, 15 - sent, 2000);
        if (w <= 0) {
            ttos_net_close(h);
            return fail("tcp", "send fehlgeschlagen");
        }
        sent += (size_t)w;
    }

    char echo[16];
    memset(echo, 0, sizeof(echo));
    if (!recv_exact(h, echo, 15, 2000ULL) || memcmp(echo, payload, 15) != 0) {
        ttos_net_close(h);
        return fail("tcp", "Echo stimmt nicht");
    }

    uint32_t my_pid = ttos_getpid();
    ttos_net_conn_t conns[TTOS_NET_CONN_MAX];
    memset(conns, 0, sizeof(conns));
    int64_t ccnt = ttos_net_conns(conns, TTOS_NET_CONN_MAX);
    int found = 0;
    for (int64_t i = 0; i < ccnt; ++i) {
        if (conns[i].pid == my_pid &&
            strcmp(conns[i].app, "nettest") == 0 &&
            conns[i].proto == TTOS_NET_TCP &&
            conns[i].state == TTOS_TCP_ESTABLISHED &&
            ip_eq(conns[i].remote_addr, 10, 0, 2, 2) &&
            conns[i].remote_port == port &&
            conns[i].tx_bytes >= 15) {
            found = 1;
            break;
        }
    }
    if (!found) {
        ttos_net_close(h);
        return fail("tcp", "Verbindung fehlt in ttos_net_conns");
    }

    if (ttos_net_close(h) != TTOS_OK) {
        return fail("tcp", "close fehlgeschlagen");
    }
    return ok("tcp");
}

static int run_udp(uint16_t port) {
    int64_t h = ttos_net_socket(TTOS_NET_UDP);
    if (h < 1) {
        return fail("udp", ttos_strerror(h));
    }
    ttos_sockaddr_t dst;
    memset(&dst, 0, sizeof(dst));
    dst.addr[0] = 10;
    dst.addr[1] = 0;
    dst.addr[2] = 2;
    dst.addr[3] = 2;
    dst.port = port;

    const char* msg = "nettest-udp";
    int64_t sw = ttos_net_sendto(h, msg, 11, &dst);
    if (sw != 11) {
        ttos_net_close(h);
        return fail("udp", sw < 0 ? ttos_strerror(sw) : "kurzes sendto");
    }

    char buf[32];
    ttos_sockaddr_t from;
    memset(&from, 0, sizeof(from));
    int64_t rv = ttos_net_recvfrom(h, buf, sizeof(buf), &from, 3000);
    if (rv != 11 || memcmp(buf, msg, 11) != 0 ||
        !ip_eq(from.addr, 10, 0, 2, 2) || from.port != port) {
        ttos_net_close(h);
        return fail("udp", "Antwort oder Absender ungueltig");
    }

    if (ttos_net_close(h) != TTOS_OK) {
        return fail("udp", "close fehlgeschlagen");
    }
    return ok("udp");
}

static int run_inbound(void) {
    int64_t h = ttos_net_socket(TTOS_NET_TCP);
    if (h < 1) {
        return fail("inbound", ttos_strerror(h));
    }
    int64_t rc = ttos_net_bind(h, 7777);
    if (rc != TTOS_OK) {
        ttos_net_close(h);
        return fail("inbound", ttos_strerror(rc));
    }
    rc = ttos_net_listen(h);
    if (rc != TTOS_OK) {
        ttos_net_close(h);
        return fail("inbound", ttos_strerror(rc));
    }

    ttos_net_info_t info;
    memset(&info, 0, sizeof(info));
    if (ttos_net_info(&info) != TTOS_OK) {
        ttos_net_close(h);
        return fail("inbound", "ttos_net_info fehlgeschlagen");
    }
    uint64_t before = info.in_blocked;

    ttos_log("TTOS_NET_PROBE_IN port=7777");

    uint64_t start = ttos_uptime_ms();
    int blocked_seen = 0;
    while ((ttos_uptime_ms() - start) < 10000ULL) {
        int64_t ac = ttos_net_accept(h, NULL, TTOS_NET_NOWAIT);
        if (ac != TTOS_ERR_AGAIN) {
            if (ac >= 1) {
                ttos_net_close(ac);
            }
            ttos_net_close(h);
            return fail("inbound", "Firewall liess Verbindung durch");
        }
        memset(&info, 0, sizeof(info));
        if (ttos_net_info(&info) == TTOS_OK && info.in_blocked > before) {
            blocked_seen = 1;
            break;
        }
        ttos_sleep_ms(100);
    }

    ttos_net_close(h);
    if (!blocked_seen) {
        return fail("inbound", "kein blockierter Inbound-Versuch beobachtet");
    }
    return ok("inbound");
}

static int run_ai(void) {
    char buf[256];
    memset(buf, 0, sizeof(buf));
    int64_t n = ttos_ai_ask("ping", 4, buf, sizeof(buf), 10000);
    if (n != 10 || memcmp(buf, "ECHO: ping", 10) != 0) {
        return fail("ai", n < 0 ? ttos_strerror(n) : "unerwartete Antwort");
    }
    return ok("ai");
}

static int run_kill(int with_ai) {
    if (ttos_net_killswitch(TTOS_NET_KILL_ON) != TTOS_OK) {
        return fail("kill", "killswitch(1) fehlgeschlagen");
    }
    ttos_net_info_t info;
    memset(&info, 0, sizeof(info));
    if (ttos_net_info(&info) != TTOS_OK || info.killswitch != 1) {
        return fail("kill", "killswitch != 1");
    }

    int64_t h = ttos_net_socket(TTOS_NET_TCP);
    if (h >= 1) {
        ttos_sockaddr_t dst;
        memset(&dst, 0, sizeof(dst));
        dst.addr[0] = 10;
        dst.addr[1] = 0;
        dst.addr[2] = 2;
        dst.addr[3] = 2;
        dst.port = 9;
        int64_t crc = ttos_net_connect(h, &dst, 2000);
        ttos_net_close(h);
        if (crc != TTOS_ERR_NETDOWN) {
            return fail("kill", "connect lieferte nicht NETDOWN");
        }
    } else if (h != TTOS_ERR_NETDOWN) {
        return fail("kill", "socket fehlgeschlagen");
    }

    ttos_sockaddr_t gw;
    memset(&gw, 0, sizeof(gw));
    gw.addr[0] = 10;
    gw.addr[1] = 0;
    gw.addr[2] = 2;
    gw.addr[3] = 2;
    if (ttos_net_ping(&gw, 1000) != TTOS_ERR_NETDOWN) {
        return fail("kill", "ping lieferte nicht NETDOWN");
    }

    if (with_ai) {
        char buf[16];
        if (ttos_ai_ask("x", 1, buf, sizeof(buf), 2000) != TTOS_ERR_NETDOWN) {
            return fail("kill", "ai_ask lieferte nicht NETDOWN");
        }
    }

    if (ttos_net_killswitch(0) != TTOS_ERR_PERM) {
        return fail("kill", "killswitch(0) nicht mit PERM abgelehnt");
    }
    memset(&info, 0, sizeof(info));
    if (ttos_net_info(&info) != TTOS_OK || info.killswitch != 1) {
        return fail("kill", "killswitch nach (0) nicht mehr 1");
    }
    return ok("kill");
}

int main(int argc, char** argv) {
    if (argc < 2 || !argv[1]) {
        printf("Verwendung: nettest <up|ping|tcp <p>|udp <p>|inbound|ai|kill [ai]>\n");
        return 2;
    }

    const char* sub = argv[1];
    if (strcmp(sub, "up") == 0) {
        return run_up();
    }
    if (strcmp(sub, "ping") == 0) {
        return run_ping();
    }
    if (strcmp(sub, "tcp") == 0) {
        uint16_t port = 0;
        if (argc < 3 || !parse_port(argv[2], &port)) {
            printf("Verwendung: nettest tcp <port>\n");
            return 2;
        }
        return run_tcp(port);
    }
    if (strcmp(sub, "udp") == 0) {
        uint16_t port = 0;
        if (argc < 3 || !parse_port(argv[2], &port)) {
            printf("Verwendung: nettest udp <port>\n");
            return 2;
        }
        return run_udp(port);
    }
    if (strcmp(sub, "inbound") == 0) {
        return run_inbound();
    }
    if (strcmp(sub, "ai") == 0) {
        return run_ai();
    }
    if (strcmp(sub, "kill") == 0) {
        int with_ai = (argc >= 3 && argv[2] && strcmp(argv[2], "ai") == 0);
        return run_kill(with_ai);
    }

    printf("Unbekannte Unterpruefung: %s\n", sub);
    return 2;
}
