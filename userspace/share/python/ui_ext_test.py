# TTOS 1.0 MicroPython TT-UI extended widget test (/share/python/ui_ext_test.py)
import sys
import tt_ui


def fail(step, detail=""):
    if detail:
        print(f"[pyui] FAIL {step}: {detail}")
    else:
        print(f"[pyui] FAIL {step}")
    sys.exit(1)


def main():
    step = "window"
    try:
        w = tt_ui.Window("pyui_ext", 480, 320, resizable=True)

        step = "list"
        lst = w.add_list(10, 10, 200, 120, columns=[("A", 80), ("B", 80)])
        for i in range(20):
            lst.add_row([str(i), str(20 - i)], data=i)
        lst.sort(1, True)
        if lst.get_data(0) != 19:
            fail(step, "get_data(0)=" + repr(lst.get_data(0)))
        if lst.count() != 20:
            fail(step, "count=" + repr(lst.count()))
        lst.select(3)
        if lst.selected() != 3:
            fail(step, "selected=" + repr(lst.selected()))

        step = "tabs"
        tabs = w.add_tabs(10, 140, 200, 80, ["A", "B"])
        lbl = w.add_label("p1", 10, 10)
        lbl.set_parent(tabs, 1)
        tabs.set_value(1)
        if tabs.get_value() != 1:
            fail(step, "get_value=" + repr(tabs.get_value()))

        step = "scroll"
        scr = w.add_scroll(220, 10, 120, 120)
        scr.set_content(1000)
        scr.scroll_to(300)
        if scr.get_value() != 300:
            fail(step, "scroll=" + repr(scr.get_value()))

        step = "editor"
        ed = w.add_editor(220, 140, 240, 120)
        ed.set_text("def f():\n    pass\n")
        if ed.line_count() != 3:
            fail(step, "line_count=" + repr(ed.line_count()))
        ed.set_language(tt_ui.LANG_PY)
        ed.set_cursor(1, 4)
        ed.insert("x")
        if ed.get_text() != "def f():\n    xpass\n":
            fail(step, "get_text=" + repr(ed.get_text()))
        if not ed.modified():
            fail(step, "modified=False")

        step = "selection"
        inp = w.add_input("", 10, 230, 150)
        inp.set_text("h\u00e4l")
        inp.set_selection(1, 2)
        if inp.get_selection() != (1, 2):
            fail(step, "get_selection=" + repr(inp.get_selection()))

        step = "menu_button"
        mb = w.add_menu_button("Menu", 10, 270, 80, ["One", "Two"], lambda idx: None)
        if mb is None:
            fail(step, "None")

        step = "confirm"
        cb_res = []
        w.confirm("T", "Q", ["A", "B"], lambda btn: cb_res.append(btn))
        got_limit = False
        try:
            w.confirm("T2", "Q2", ["OK"], lambda btn: None)
        except OSError as exc:
            err = exc.args[0] if exc.args else None
            if err != -18:
                fail(step, "expected -18, got " + repr(exc))
            got_limit = True
        if not got_limit:
            fail(step, "second dialog did not raise OSError(-18)")

        w.close()
        if cb_res != [-1]:
            fail(step, "close cb_res=" + repr(cb_res))

        print("[pyui] ok")
        sys.exit(0)
    except SystemExit:
        raise
    except Exception as exc:
        fail(step, repr(exc))


main()
