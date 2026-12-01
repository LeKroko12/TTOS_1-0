// TTOS 1.0 QuickJS async socket self-test (/share/js/net_async.js)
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

function bytes_to_ascii(u8) {
    let s = "";
    for (let i = 0; i < u8.length; ++i) {
        s += String.fromCharCode(u8[i]);
    }
    return s;
}

async function read_banner(s) {
    let banner = "";
    while (!banner.endsWith("\n")) {
        const chunk = await s.recv_text_async(64, 3000);
        assert(chunk !== null && chunk.length > 0, "missing banner");
        banner += chunk;
    }
    assert(banner === "TTOS-ECHO 1\n", "bad banner: " + banner);
    return banner;
}

async function check_1_connect(port) {
    const s = await socket.connect_async("10.0.2.2", port, 5000);
    await read_banner(s);
    s.close();
}

async function check_2_echo(port) {
    const s = await socket.connect_async("10.0.2.2", port, 5000);
    await read_banner(s);
    const wn = await s.send_async("js-async\n");
    assert(wn === 9, "send_async length mismatch: " + wn);

    let echo = "";
    while (echo.length < 9) {
        const chunk = await s.recv_async(64, 3000);
        assert(chunk !== null && chunk.length > 0, "missing echo");
        echo += bytes_to_ascii(chunk);
    }
    assert(echo === "js-async\n", "echo mismatch: " + echo);
    s.close();
}

async function check_3_parallel(port) {
    async function one() {
        const s = await socket.connect_async("10.0.2.2", port, 5000);
        const b = await read_banner(s);
        s.close();
        return b;
    }
    const res = await Promise.all([one(), one()]);
    assert(res.length === 2, "parallel count");
    assert(res[0] === "TTOS-ECHO 1\n" && res[1] === "TTOS-ECHO 1\n", "parallel banner mismatch");
}

async function check_4_udp(port) {
    const u = socket.udp();
    const payload = "js-async-udp";
    const n = u.send_to("10.0.2.2", port, payload);
    assert(n === payload.length, "short send_to");
    const pkt = await u.recv_from_async(64, 3000);
    assert(pkt !== null, "udp recv_from_async null");
    assert(pkt.host === "10.0.2.2", "bad udp host: " + pkt.host);
    const txt = bytes_to_ascii(pkt.data);
    assert(txt === payload, "bad udp data: " + txt);
    u.close();
}

async function check_5_timeout(port) {
    const s = await socket.connect_async("10.0.2.2", port, 5000);
    await read_banner(s);
    let caught = false;
    try {
        await s.recv_async(64, 300);
    } catch (e) {
        assert(e instanceof ttos.OSError && e.code === -20, "expected -20, got " + (e && e.code));
        caught = true;
    }
    s.close();
    assert(caught, "recv_async timeout did not reject");
}

async function check_6_limit(port) {
    const s = await socket.connect_async("10.0.2.2", port, 5000);
    await read_banner(s);

    const p1 = s.recv_async(64, 5000);
    const p2 = s.recv_async(64, 5000);

    let caughtLimit = false;
    try {
        await p2;
    } catch (e) {
        assert(e instanceof ttos.OSError && e.code === -18, "expected -18, got " + (e && e.code));
        caughtLimit = true;
    }
    assert(caughtLimit, "second recv_async did not reject with LIMIT");

    s.close();
    let caughtCancel = false;
    try {
        await p1;
    } catch (e) {
        assert(e instanceof ttos.OSError && e.code === -14, "expected -14, got " + (e && e.code));
        caughtCancel = true;
    }
    assert(caughtCancel, "closed recv_async did not reject with BADF");
}

async function check_7_accept() {
    const srv = socket.listen(7790);
    let caughtTo = false;
    try {
        await srv.accept_async(200);
    } catch (e) {
        assert(e instanceof ttos.OSError && e.code === -20, "expected -20, got " + (e && e.code));
        caughtTo = true;
    }
    assert(caughtTo, "accept_async timeout did not reject");

    const pa = srv.accept_async();
    srv.close();
    let caughtBadf = false;
    try {
        await pa;
    } catch (e) {
        assert(e instanceof ttos.OSError && e.code === -14, "expected -14, got " + (e && e.code));
        caughtBadf = true;
    }
    assert(caughtBadf, "closed accept_async did not reject with BADF");
}

async function check_8_loop(port) {
    const s = await socket.connect_async("10.0.2.2", port, 5000);
    await read_banner(s);

    let timerFired = false;
    let recvDone = false;

    const pTimer = new Promise((resolve) => {
        setTimeout(() => {
            timerFired = true;
            resolve("timer");
        }, 50);
    });
    const pRecv = s.recv_async(64, 5000).then(
        () => { recvDone = true; },
        () => { recvDone = true; }
    );

    const first = await pTimer;
    assert(first === "timer" && timerFired === true, "timer did not fire");
    assert(recvDone === false, "recv finished before timer");

    s.close();
    await pRecv;
}

async function main() {
    const port = get_port();
    const tests = [
        [1, "connect", () => check_1_connect(port)],
        [2, "echo", () => check_2_echo(port)],
        [3, "parallel", () => check_3_parallel(port)],
        [4, "udp", () => check_4_udp(port)],
        [5, "timeout", () => check_5_timeout(port)],
        [6, "limit", () => check_6_limit(port)],
        [7, "accept", () => check_7_accept()],
        [8, "loop", () => check_8_loop(port)],
    ];

    for (let i = 0; i < tests.length; ++i) {
        const num = tests[i][0];
        const name = tests[i][1];
        const fn = tests[i][2];
        try {
            await fn();
            console.log("[jsasync] " + num + " " + name + " ok");
        } catch (err) {
            console.error("[jsasync] " + num + " " + name + " FAIL:", err);
            console.log("JS_ASYNC_FAIL " + num);
            ttos.exit(num);
        }
    }
    console.log("JS_ASYNC_OK");
    ttos.exit(0);
}

main();
