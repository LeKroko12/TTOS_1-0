# TTOS 1.0 MicroPython network self-test (/share/python/net_selftest.py)
import socket
import sys
import time
import ttos


def get_port():
    if len(sys.argv) < 2:
        raise ValueError("port argument missing")
    p = int(sys.argv[1])
    if p < 1 or p > 65535:
        raise ValueError("invalid port")
    return p


def check_1_info(port):
    # TTOS time module (spec rev 5 §7.7): ticks_ms() and ticks_diff() only.
    start = time.ticks_ms()
    info = ttos.net_info()
    while not info["configured"]:
        if time.ticks_diff(time.ticks_ms(), start) >= 15000:
            raise AssertionError("DHCP timeout")
        time.sleep_ms(100)
        info = ttos.net_info()
    assert info["ip"] == "10.0.2.15", "unexpected ip: " + str(info["ip"])


def check_2_tcp(port):
    with socket.socket() as s:
        s.settimeout(5)
        s.connect(("10.0.2.2", port))
        banner = b""
        while not banner.endswith(b"\n"):
            chunk = s.recv(64)
            assert chunk, "unexpected EOF waiting for banner"
            banner += chunk
        assert banner == b"TTOS-ECHO 1\n", "bad banner: " + repr(banner)

        s.sendall(b"py-hello\n")
        echo = b""
        while len(echo) < 9:
            chunk = s.recv(64)
            assert chunk, "unexpected EOF waiting for echo"
            echo += chunk
        assert echo == b"py-hello\n", "bad echo: " + repr(echo)


def check_3_udp(port):
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as u:
        u.settimeout(3)
        n = u.sendto(b"py-udp", ("10.0.2.2", port))
        assert n == 6
        data, addr = u.recvfrom(64)
        assert data == b"py-udp", "bad udp data: " + repr(data)
        assert addr == ("10.0.2.2", port), "bad udp addr: " + repr(addr)


def check_4_getaddrinfo(port):
    res = socket.getaddrinfo("10.0.2.2", 80)
    assert len(res) >= 1 and res[0][4] == ("10.0.2.2", 80), "bad getaddrinfo: " + repr(res)


def check_5_errors(port):
    with socket.socket() as s:
        s.settimeout(6)
        caught = False
        try:
            s.connect(("10.0.2.2", 1))
        except OSError as exc:
            err = getattr(exc, "errno", None)
            if err is None and exc.args:
                err = exc.args[0]
            assert err in (111, 110), "unexpected errno: " + repr(err)
            caught = True
        assert caught, "connect to closed port did not raise OSError"


def check_6_ping(port):
    rtt = ttos.ping("10.0.2.2")
    assert rtt >= 0, "unexpected ping rtt: " + repr(rtt)


def check_7_conns(port):
    my_pid = ttos.getpid()
    with socket.socket() as s:
        s.settimeout(5)
        s.connect(("10.0.2.2", port))
        conns = ttos.connections()
        found = False
        for c in conns:
            if c["pid"] == my_pid and c["app"] == "python":
                found = True
                break
        assert found, "python connection missing in ttos.connections()"


TESTS = [
    (1, "info", check_1_info),
    (2, "tcp", check_2_tcp),
    (3, "udp", check_3_udp),
    (4, "getaddrinfo", check_4_getaddrinfo),
    (5, "errors", check_5_errors),
    (6, "ping", check_6_ping),
    (7, "conns", check_7_conns),
]


def main():
    port = get_port()
    for num, name, fn in TESTS:
        try:
            fn(port)
            print(f"[pynet] {num} {name} ok")
        except Exception as exc:
            print(f"[pynet] {num} {name} FAIL: {exc!r}")
            print(f"PY_NET_FAIL {num}")
            sys.exit(num)
    print("PY_NET_OK")
    sys.exit(0)


main()
