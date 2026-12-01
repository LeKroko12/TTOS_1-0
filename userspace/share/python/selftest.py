# TTOS 1.0 MicroPython automated self-test (/share/python/selftest.py)
import io
import json
import math
import re
import sys
import time
import ttos
import tt_ui


def check_1_int():
    assert 7 // 2 == 3
    assert -7 // 2 == -4
    assert 2 ** 100 == 1267650600228229401496703205376


def check_2_float():
    assert abs(0.1 + 0.2 - 0.3) < 1e-15
    assert "%.2f" % 3.14159 == "3.14"
    assert f"{2.5:.1f}" == "2.5"
    assert str(1.5) == "1.5"


def check_3_math():
    assert math.sqrt(16) == 4.0
    assert abs(math.sin(math.pi / 2) - 1) < 1e-12
    assert math.floor(-1.5) == -2


def check_4_str():
    assert "a,b,c".split(",") == ["a", "b", "c"]
    assert "-".join(["x", "y"]) == "x-y"
    assert "AbC".lower() == "abc"
    assert "  hi  ".strip() == "hi"
    x = 6
    assert f"{x * 7}" == "42"
    assert "{0}+{1}".format(1, 2) == "1+2"


def check_5_collections():
    assert [x * x for x in range(4)] == [0, 1, 4, 9]
    assert {k: k + 1 for k in range(3)} == {0: 1, 1: 2, 2: 3}
    assert {x % 2 for x in range(4)} == {0, 1}
    assert sorted(["bbb", "a", "cc"], key=len) == ["a", "cc", "bbb"]
    assert [10, 20, 30, 40][1:3] == [20, 30]


def check_6_exceptions():
    class CustomErr(Exception):
        pass

    order = []
    try:
        order.append("try")
        raise CustomErr("boom")
    except CustomErr:
        order.append("except")
    finally:
        order.append("finally")
    assert order == ["try", "except", "finally"]

    caught_zero = False
    try:
        _ = 1 // 0
    except ZeroDivisionError:
        caught_zero = True
    assert caught_zero


def check_7_classes():
    class Base:
        def __init__(self, v):
            self.v = v

        def __str__(self):
            return "Base:" + str(self.v)

    class Sub(Base):
        def __init__(self, v):
            super().__init__(v + 1)

        def __str__(self):
            return "Sub(" + super().__str__() + ")"

    assert str(Sub(4)) == "Sub(Base:5)"


def check_8_gen_closure():
    def gen(n):
        for i in range(n):
            yield i * 2

    def make_adder(k):
        def adder(x):
            return x + k
        return adder

    assert list(gen(4)) == [0, 2, 4, 6]
    assert make_adder(10)(5) == 15


def check_9_import():
    import mathutil
    assert mathutil.add(2, 3) == 5
    assert abs(mathutil.mean([1, 2, 3]) - 2.0) < 1e-12
    assert mathutil.clamp(15, 0, 10) == 10


def check_10_ttos():
    assert ttos.getpid() > 0
    si = ttos.sysinfo()
    assert si["version"] == "TTOS 1.0"
    assert "bin" in ttos.listdir("/")


def check_11_file_io():
    si = ttos.sysinfo()
    if not si["ttfs_unlocked"]:
        return "skip"
    path = "/tmp/py_st.txt"
    with open(path, "w") as f:
        f.write("ttos_py_test")
    with open(path, "r") as f:
        content = f.read()
    assert content == "ttos_py_test"
    ttos.remove(path)
    return "ok"


def check_12_time():
    t0 = time.ticks_ms()
    time.sleep_ms(20)
    t1 = time.ticks_ms()
    assert time.ticks_diff(t1, t0) >= 20


def check_13_tt_ui():
    w = tt_ui.Window("py", 200, 120)
    l = w.add_label("x", 10, 10)
    l.set_text("ok")
    assert l.get_text() == "ok"
    tt_ui.pump(0)
    w.close()


def check_14_json():
    v = json.loads('{"a": [1, 2.5, "x", null, true, false]}')
    assert v == {"a": [1, 2.5, "x", None, True, False]}, "loads " + repr(v)
    v = json.dumps([1, "s", None])
    assert v == '[1, "s", null]', "dumps " + repr(v)
    v = json.dumps({"k": 1}, separators=(",", ":"))
    assert v == '{"k":1}', "separators " + repr(v)
    s = io.StringIO()
    json.dump({"x": [1]}, s)
    v = s.getvalue()
    assert json.loads(v) == {"x": [1]}, "dump " + repr(v)
    v = json.load(io.StringIO("[3]"))
    assert v == [3], "load " + repr(v)
    # Note: the pinned MicroPython 1.24.1 does not detect an unterminated
    # top-level container (json.loads("{") returns {}), so test a malformed
    # literal instead, which it reliably rejects with ValueError.
    bad = False
    try:
        json.loads('{"a": tru}')
    except ValueError:
        bad = True
    assert bad, "malformed JSON did not raise ValueError"


def check_15_re():
    m = re.match(r"(\d+)-(\d+)", "12-34")
    assert m is not None and m.group(2) == "34"
    assert re.sub(r"\s+", " ", "a  b\tc") == "a b c"
    # MicroPython 1.24.1 has no module-level re.split(); use the compiled form
    # (also valid CPython).
    assert re.compile(",").split("a,b,c") == ["a", "b", "c"]
    m2 = re.search("b+", "abbbc")
    assert m2 is not None and m2.span() == (1, 4)
    m3 = re.compile("a|b").search("xxb")
    assert m3 is not None and m3.group(0) == "b"


def check_16_file_json():
    si = ttos.sysinfo()
    if not si["ttfs_unlocked"]:
        return "skip"
    path = "/tmp/py_st.json"
    data = {"ok": True, "vals": [1, 2, 3]}
    with open(path, "w") as f:
        json.dump(data, f)
    with open(path, "r") as f:
        loaded = json.load(f)
    assert loaded == data
    ttos.remove(path)
    return "ok"


def check_17_clipboard():
    ttos.clipboard_set("py-clip \u00e4")
    assert ttos.clipboard_get() == "py-clip \u00e4"
    tt_ui.clipboard_set("x")
    assert tt_ui.clipboard_get() == "x"
    w = tt_ui.Window("c", 200, 100)
    i = w.add_input()
    i.set_text("abc")
    i.copy()
    assert ttos.clipboard_get() == "abc"
    j = w.add_input(y=40)
    assert j.paste() == 3
    assert j.get_text() == "abc"
    w.close()
    ttos.clipboard_clear()
    assert ttos.clipboard_get() == ""


TESTS = [
    (1, "int", check_1_int),
    (2, "float", check_2_float),
    (3, "math", check_3_math),
    (4, "str", check_4_str),
    (5, "collections", check_5_collections),
    (6, "exceptions", check_6_exceptions),
    (7, "classes", check_7_classes),
    (8, "gen_closure", check_8_gen_closure),
    (9, "import", check_9_import),
    (10, "ttos", check_10_ttos),
    (11, "file_io", check_11_file_io),
    (12, "time", check_12_time),
    (13, "tt_ui", check_13_tt_ui),
    (14, "json", check_14_json),
    (15, "re", check_15_re),
    (16, "file_json", check_16_file_json),
    (17, "clipboard", check_17_clipboard),
]


def main():
    for num, name, fn in TESTS:
        try:
            res = fn()
            status = "skip" if res == "skip" else "ok"
            print(f"[py] {num} {name} {status}")
        except Exception as exc:
            print(f"[py] {num} {name} FAIL: {exc!r}")
            print(f"PY_SELFTEST FAIL {num}")
            sys.exit(num)
    print("PY_SELFTEST OK")
    sys.exit(0)


main()
