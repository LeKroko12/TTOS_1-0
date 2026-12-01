// TTOS 1.0 QuickJS TT-UI extended widget & Window.run() test (/share/js/ui_ext_test.js)
import * as tt_ui from "tt_ui";
import * as socket from "socket";

function fail(step, detail) {
    if (detail !== undefined) {
        console.log("[jsui] FAIL " + step + ": " + detail);
    } else {
        console.log("[jsui] FAIL " + step);
    }
    ttos.exit(1);
}

function get_port() {
    if (scriptArgs.length < 2) {
        fail("args", "missing echo_port");
    }
    const p = parseInt(scriptArgs[1], 10);
    if (!Number.isInteger(p) || p < 1 || p > 65535) {
        fail("args", "invalid port: " + scriptArgs[1]);
    }
    return p;
}

function test_widgets() {
    let step = "window";
    try {
        const w = new tt_ui.Window("jsui_ext", 480, 320, true);

        step = "list";
        const lst = w.add_list(10, 10, 200, 120, [["A", 80], ["B", 80]]);
        for (let i = 0; i < 20; ++i) {
            lst.add_row([String(i), String(20 - i)], i);
        }
        lst.sort(1, true);
        if (lst.get_data(0) !== 19) {
            fail(step, "get_data(0)=" + lst.get_data(0));
        }
        if (lst.count() !== 20) {
            fail(step, "count=" + lst.count());
        }
        lst.select(3);
        if (lst.selected() !== 3) {
            fail(step, "selected=" + lst.selected());
        }

        step = "tabs";
        const tabs = w.add_tabs(10, 140, 200, 80, ["A", "B"]);
        const lbl = w.add_label("p1", 10, 10);
        lbl.set_parent(tabs, 1);
        tabs.set_value(1);
        if (tabs.get_value() !== 1) {
            fail(step, "get_value=" + tabs.get_value());
        }

        step = "scroll";
        const scr = w.add_scroll(220, 10, 120, 120);
        scr.set_content(1000);
        scr.scroll_to(300);
        if (scr.get_value() !== 300) {
            fail(step, "scroll=" + scr.get_value());
        }

        step = "editor";
        const ed = w.add_editor(220, 140, 240, 120);
        ed.set_text("def f():\n    pass\n");
        if (ed.line_count() !== 3) {
            fail(step, "line_count=" + ed.line_count());
        }
        ed.set_language(tt_ui.LANG_PY);
        ed.set_cursor(1, 4);
        ed.insert("x");
        if (ed.get_text() !== "def f():\n    xpass\n") {
            fail(step, "get_text=" + ed.get_text());
        }
        if (!ed.modified()) {
            fail(step, "modified=false");
        }

        step = "selection";
        const inp = w.add_input("", 10, 230, 150);
        inp.set_text("h\u00e4l");
        inp.set_selection(1, 2);
        const sel = inp.get_selection();
        if (!sel || sel[0] !== 1 || sel[1] !== 2) {
            fail(step, "get_selection=" + JSON.stringify(sel));
        }

        step = "menu_button";
        const mb = w.add_menu_button("Menu", 10, 270, 80, ["One", "Two"], () => {});
        if (!mb) {
            fail(step, "null");
        }

        step = "confirm";
        let cb_val = null;
        w.confirm("T", "Q", ["A", "B"], (btn) => { cb_val = btn; });
        let got_limit = false;
        try {
            w.confirm("T2", "Q2", ["OK"], () => {});
        } catch (e) {
            if (!(e instanceof ttos.OSError) || e.code !== -18) {
                fail(step, "expected OSError(-18), got " + (e && e.code));
            }
            got_limit = true;
        }
        if (!got_limit) {
            fail(step, "second dialog did not throw");
        }

        w.close();
        if (cb_val !== -1) {
            fail(step, "close cb_val=" + cb_val);
        }

        console.log("[jsui] widgets ok");
    } catch (e) {
        fail(step, String(e));
    }
}

function test_run_async(port) {
    const w2 = new tt_ui.Window("jsui_async", 320, 160, false);
    let banner_ok = false;
    let async_err = null;

    const guard = setTimeout(() => {
        w2.close();
    }, 15000);

    (async () => {
        const s = await socket.connect_async("10.0.2.2", port, 5000);
        let banner = "";
        while (!banner.endsWith("\n")) {
            const chunk = await s.recv_text_async(64, 5000);
            if (chunk === null || chunk.length === 0) {
                throw new Error("missing banner");
            }
            banner += chunk;
        }
        s.close();
        banner_ok = (banner === "TTOS-ECHO 1\n");
        clearTimeout(guard);
        w2.close();
    })().catch((err) => {
        async_err = String(err);
        clearTimeout(guard);
        w2.close();
    });

    w2.run();

    if (async_err !== null) {
        fail("run_async", async_err);
    }
    if (!banner_ok) {
        fail("run_async", "banner mismatch or timeout");
    }
    console.log("[jsui] run_async ok");
}

const port = get_port();
test_widgets();
test_run_async(port);
console.log("[jsui] ok");
ttos.exit(0);
