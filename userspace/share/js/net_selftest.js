// TTOS 1.0 QuickJS network self-test (/share/js/net_selftest.js)
import * as socket from "socket";

function assert(cond, msg) {
    if (!cond) {
        throw new Error(msg || "assertion failed");
    }
}

function get_port() {
    if (scriptArgs.length < 2) {
        throw new Error("port argument missing");
    }
    const p = parseInt(scriptArgs[1], 10);
    if (!Number.isInteger(p) || p < 1 || p > 65535) {
        throw new Error("invalid port");
    }
    return p;
}

function check_1_info() {
    const start = ttos.uptime_ms();
    let info = ttos.net_info();
    while (!info.configured) {
        if (ttos.uptime_ms() - start >= 15000) {
            throw new Error("DHCP timeout");
        }
        ttos.sleep_ms(100);
        info = ttos.net_info();
    }
    assert(info.ip === "10.0.2.15", "unexpected ip: " + info.ip);
}

function check_2_tcp(port) {
    const s = socket.connect("10.0.2.2", port, 5000);
    let banner = "";
    while (!banner.endsWith("\n")) {
        const chunk = s.recv_text(64, 2000);
        assert(chunk !== null && chunk.length > 0, "missing banner");
        banner += chunk;
    }
    assert(banner === "TTOS-ECHO 1\n", "bad banner: " + banner);

    s.send_all("js-hello\n");
    let echo = "";
    while (echo.length < 9) {
        const chunk = s.recv_text(64, 2000);
        assert(chunk !== null && chunk.length > 0, "missing echo");
        echo += chunk;
    }
    assert(echo === "js-hello\n", "bad echo: " + echo);
    s.close();
    return s;
}

function check_3_udp(port) {
    const u = socket.udp();
    const n = u.send_to("10.0.2.2", port, "js-udp");
    assert(n === 6, "short send_to");
    const pkt = u.recv_from(64, 3000);
    assert(pkt !== null, "udp recv_from timeout");
    assert(pkt.host === "10.0.2.2", "bad udp host: " + pkt.host);
    let txt = "";
    for (let i = 0; i < pkt.data.length; ++i) {
        txt += String.fromCharCode(pkt.data[i]);
    }
    assert(txt === "js-udp", "bad udp data: " + txt);
    u.close();
}

function check_4_resolve() {
    assert(socket.resolve("10.0.2.2") === "10.0.2.2", "resolve mismatch");
}

function check_5_errors() {
    let caught = false;
    try {
        socket.connect("10.0.2.2", 1, 6000);
    } catch (e) {
        assert(e instanceof ttos.OSError, "expected ttos.OSError");
        assert(e.code === -24 || e.code === -20, "unexpected code: " + e.code);
        caught = true;
    }
    assert(caught, "connect to closed port did not throw");
}

function check_6_closed(closedSock) {
    let caught = false;
    try {
        closedSock.send("x");
    } catch (e) {
        assert(e instanceof ttos.OSError && e.code === -14, "expected OSError -14");
        caught = true;
    }
    assert(caught, "send on closed socket did not throw");
}

function main() {
    const port = get_port();
    let closedSock = null;
    const tests = [
        [1, "info", () => check_1_info()],
        [2, "tcp", () => { closedSock = check_2_tcp(port); }],
        [3, "udp", () => check_3_udp(port)],
        [4, "resolve", () => check_4_resolve()],
        [5, "errors", () => check_5_errors()],
        [6, "closed", () => check_6_closed(closedSock)],
    ];

    for (const [num, name, fn] of tests) {
        try {
            fn();
            console.log(`[jsnet] ${num} ${name} ok`);
        } catch (err) {
            console.error(`[jsnet] ${num} ${name} FAIL:`, err);
            console.log(`JS_NET_FAIL ${num}`);
            ttos.exit(num);
        }
    }
    console.log("JS_NET_OK");
    ttos.exit(0);
}

main();
