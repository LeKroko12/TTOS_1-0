// TTOS 1.0 QuickJS automated self-test (/share/js/selftest.js)
import { add, mean } from "mathutil";
import { shout } from "./lib/strutil.ts";
import * as tt_ui from "tt_ui";

function assert(cond, msg) {
    if (!cond) {
        throw new Error(msg || "assertion failed");
    }
}

function assertArrEq(a, b) {
    assert(Array.isArray(a) && Array.isArray(b) && a.length === b.length, "array length");
    for (let i = 0; i < a.length; ++i) {
        assert(a[i] === b[i], "array element " + i);
    }
}

function check_1_numbers() {
    assert(7 / 2 === 3.5);
    assert(Math.floor(-7 / 2) === -4);
    assert(String(0.1 + 0.2) === "0.30000000000000004");
    assert((3.14159).toFixed(2) === "3.14");
    assert(String(1e21) === "1e+21");
    assert(parseFloat("2.5e3") === 2500);
}

function check_2_bigint() {
    assert((2n ** 100n).toString() === "1267650600228229401496703205376");
}

function check_3_math() {
    assert(Math.sqrt(16) === 4);
    assert(Math.abs(Math.sin(Math.PI / 2) - 1) < 1e-12);
    assert(Math.hypot(3, 4) === 5);
    assert(Math.cbrt(27) === 3);
    assert(Math.round(-1.5) === -1);
    assert(Math.trunc(-4.7) === -4);
}

function check_4_strings() {
    const val = 6;
    assert(`res=${val * 7}` === "res=42");
    assert("a,b,c".split(",").join("-") === "a-b-c");
    assert("7".padStart(3, "0") === "007");
    assert("Abc".toUpperCase() === "ABC");
    assert("hello world".includes("world") === true);
    assert("x".repeat(3) === "xxx");
    assert("\u00e4\u00f6\u00fc".length === 3);
}

function check_5_collections() {
    const mapped = [1, 2, 3, 4]
        .filter((x) => x % 2 === 0)
        .map((x) => x * 10)
        .reduce((acc, x) => acc + x, 0);
    assert(mapped === 60);

    const [da, db = 9] = [4];
    assert(da === 4 && db === 9);
    const { x: ox, y: oy = 5 } = { x: 2 };
    assert(ox === 2 && oy === 5);

    const spread = [...[1, 2], 3];
    assertArrEq(spread, [1, 2, 3]);

    const entries = Object.entries({ a: 1, b: 2 });
    assert(entries.length === 2 && entries[0][0] === "a" && entries[1][1] === 2);

    assertArrEq([10, 9, 1].sort((a, b) => a - b), [1, 9, 10]);
    assertArrEq(Array.from({ length: 3 }, (_, i) => i * i), [0, 1, 4]);

    const m = new Map([["b", 1], ["a", 2]]);
    assertArrEq(Array.from(m.keys()), ["b", "a"]);

    const s = new Set([3, 1, 3, 2]);
    assertArrEq(Array.from(s.values()), [3, 1, 2]);
}

function check_6_classes() {
    class Base {
        #n;
        constructor(n) {
            this.#n = n;
        }
        get val() {
            return this.#n;
        }
        static kind() {
            return "Base";
        }
    }
    class Sub extends Base {
        constructor(n) {
            super(n + 1);
        }
        get val() {
            return super.val * 2;
        }
    }
    const inst = new Sub(4);
    assert(inst.val === 10);
    assert(Sub.kind() === "Base");
}

function check_7_gen_closure() {
    function* gen(n) {
        for (let i = 0; i < n; ++i) {
            yield i * 2;
        }
    }
    assertArrEq(Array.from(gen(4)), [0, 2, 4, 6]);

    function makeCounter(start) {
        let cur = start;
        return () => ++cur;
    }
    const next = makeCounter(10);
    assert(next() === 11 && next() === 12);

    const iterable = {
        [Symbol.iterator]() {
            let i = 1;
            return {
                next() {
                    return i <= 3 ? { value: i++, done: false } : { done: true };
                },
            };
        },
    };
    const collected = [];
    for (const v of iterable) {
        collected.push(v);
    }
    assertArrEq(collected, [1, 2, 3]);
}

function check_8_exceptions() {
    class CustomError extends Error {
        constructor(msg) {
            super(msg);
            this.name = "CustomError";
        }
    }
    const order = [];
    try {
        order.push("try");
        throw new CustomError("boom");
    } catch (e) {
        assert(e instanceof Error && e instanceof CustomError);
        assert(e.message === "boom");
        order.push("catch");
    } finally {
        order.push("finally");
    }
    assertArrEq(order, ["try", "catch", "finally"]);
}

function check_9_json() {
    const s = JSON.stringify({ a: [1, "x", null, true] });
    assert(s === '{"a":[1,"x",null,true]}');
    const obj = JSON.parse(s);
    assert(obj.a.length === 4 && obj.a[1] === "x" && obj.a[2] === null && obj.a[3] === true);
    assert(JSON.parse('"\\u00e4"') === "\u00e4");
}

function check_10_regexp() {
    const m = /(?<y>\d{4})-(?<m>\d{2})/.exec("2026-11");
    assert(m !== null && m.groups.y === "2026" && m.groups.m === "11");
    assert("a1b22".replace(/\d+/g, "#") === "a#b#");
    assert(/^\p{L}+$/u.test("abc") === true);
}

async function check_11_async() {
    const order = [];
    await new Promise((resolve) => {
        setTimeout(() => {
            order.push("timeout");
            resolve();
        }, 0);
        Promise.resolve().then(() => {
            order.push("micro");
        });
        order.push("sync");
    });
    assertArrEq(order, ["sync", "micro", "timeout"]);

    const all = await Promise.all([
        Promise.resolve(10),
        new Promise((resolve) => setTimeout(() => resolve(20), 5)),
        Promise.resolve(30),
    ]);
    assertArrEq(all, [10, 20, 30]);
}

async function check_12_timers() {
    const t0 = ttos.uptime_ms();
    await new Promise((resolve) => {
        setTimeout(() => {
            const dt = ttos.uptime_ms() - t0;
            assert(dt >= 20, "setTimeout fired early: " + dt);
            resolve();
        }, 20);
    });

    await new Promise((resolve) => {
        let count = 0;
        const id = setInterval(() => {
            count += 1;
            if (count === 3) {
                clearInterval(id);
                setTimeout(() => {
                    assert(count === 3, "clearInterval failed");
                    resolve();
                }, 25);
            }
        }, 10);
    });
}

function check_13_modules() {
    assert(add(2, 3) === 5);
    assert(Math.abs(mean([1, 2, 3]) - 2) < 1e-12);
    assert(shout("hi") === "HI!");
}

function check_14_ttos() {
    assert(ttos.getpid() > 0);
    assert(ttos.sysinfo().version === "TTOS 1.0");
    assert(ttos.listdir("/").includes("bin"));
    assert(ttos.stat("/share/js/selftest.js").type === "file");

    let got_enoent = false;
    try {
        ttos.stat("/share/gibtsnicht");
    } catch (e) {
        if (e instanceof ttos.OSError && e.code === -2) {
            got_enoent = true;
        }
    }
    assert(got_enoent, "expected OSError -2");
    assert(ttos.exists("/share") === true);
}

function check_15_file_io() {
    if (!ttos.sysinfo().ttfs_unlocked) {
        return "skip";
    }
    const path = "/tmp/js_st.txt";
    try {
        ttos.remove(path);
    } catch (_) {
        // ignore if absent
    }
    const n1 = ttos.write_file(path, "ttos_\u00e4");
    assert(n1 > 0);
    const n2 = ttos.append_file(path, "_ok");
    assert(n2 === 3);
    const content = ttos.read_file(path);
    assert(content === "ttos_\u00e4_ok");
    ttos.remove(path);
    assert(ttos.exists(path) === false);
    return "ok";
}

function check_16_date() {
    assert(new Date(0).toISOString() === "1970-01-01T00:00:00.000Z");
    assert(Date.UTC(2024, 0, 1) === 1704067200000);
    assert(new Date(0).getTimezoneOffset() === 0);
    try {
        const rtc_sec = ttos.time();
        assert(Math.abs(Date.now() / 1000 - rtc_sec) <= 2);
    } catch (e) {
        if (!(e instanceof ttos.OSError)) {
            throw e;
        }
    }
}

function check_17_tt_ui() {
    const w = new tt_ui.Window("js", 200, 120);
    const l = w.add_label("x", 10, 10);
    l.set_text("ok");
    assert(l.get_text() === "ok");

    const i = w.add_input({ placeholder: "p", x: 10, y: 40, width: 100 });
    i.set_text("\u00e4b");
    assert(i.get_text() === "\u00e4b");

    const p = w.add_progress(10, 80, 100);
    p.set_value(150);
    assert(p.get_value() === 100);

    const b = w.add_button("b", 10, 100, () => {});
    assert(b !== null && typeof b === "object");
    assert(w.width > 0);
    assert(tt_ui.pump(0) >= 0);

    let got_dup = false;
    try {
        w.add_label("x", 1, { x: 2 });
    } catch (e) {
        if (e instanceof TypeError) {
            got_dup = true;
        }
    }
    assert(got_dup, "expected TypeError for duplicate arg");

    w.close();
    let got_badf = false;
    try {
        l.set_text("y");
    } catch (e) {
        if (e instanceof ttos.OSError && e.code === -14) {
            got_badf = true;
        }
    }
    assert(got_badf, "expected OSError -14 after close");
}

function check_18_args() {
    assert(scriptArgs[0].endsWith("/share/js/selftest.js"));
    assert(ttos.argv === scriptArgs);
}

function check_19_clipboard() {
    ttos.clipboard_set("js-clip \u00e4");
    assert(ttos.clipboard_get() === "js-clip \u00e4");
    tt_ui.clipboard_set("x");
    assert(tt_ui.clipboard_get() === "x");
    const w = new tt_ui.Window("c", 200, 100);
    const i = w.add_input();
    i.set_text("abc");
    i.copy();
    assert(ttos.clipboard_get() === "abc");
    const j = w.add_input({ y: 40 });
    assert(j.paste() === 3);
    assert(j.get_text() === "abc");
    w.close();
    ttos.clipboard_clear();
    assert(ttos.clipboard_get() === "");
}

const TESTS = [
    [1, "numbers", check_1_numbers],
    [2, "bigint", check_2_bigint],
    [3, "math", check_3_math],
    [4, "strings", check_4_strings],
    [5, "collections", check_5_collections],
    [6, "classes", check_6_classes],
    [7, "gen_closure", check_7_gen_closure],
    [8, "exceptions", check_8_exceptions],
    [9, "json", check_9_json],
    [10, "regexp", check_10_regexp],
    [11, "async", check_11_async],
    [12, "timers", check_12_timers],
    [13, "modules", check_13_modules],
    [14, "ttos", check_14_ttos],
    [15, "file_io", check_15_file_io],
    [16, "date", check_16_date],
    [17, "tt_ui", check_17_tt_ui],
    [18, "args", check_18_args],
    [19, "clipboard", check_19_clipboard],
];

async function run_all() {
    for (const [num, name, fn] of TESTS) {
        try {
            const res = await fn();
            const status = res === "skip" ? "skip" : "ok";
            console.log(`[js] ${num} ${name} ${status}`);
        } catch (err) {
            console.error(`[js] ${num} ${name} FAIL:`, err);
            console.log(`JS_SELFTEST FAIL ${num}`);
            ttos.exit(num);
        }
    }
    console.log("JS_SELFTEST OK");
    ttos.exit(0);
}

await run_all();
