# Simple calculator app using TT-UI
import tt_ui

win = tt_ui.Window(title="TT-Rechner", width=256, height=230)
display = win.add_label("0", x=16, y=18)

state = {
    "cur": "0",
    "acc": None,
    "op": None,
    "reset_next": False,
}


def update_display(txt):
    display.set_text(txt)


def format_num(val):
    if isinstance(val, float) and val == int(val) and abs(val) < 1e12:
        return str(int(val))
    s = str(val)
    if len(s) > 24:
        s = f"{val:.8g}"
    return s


def compute(a, b, op):
    if op == "+":
        return a + b
    if op == "-":
        return a - b
    if op == "*":
        return a * b
    if op == "/":
        if b == 0:
            return None
        if isinstance(a, int) and isinstance(b, int) and (a % b == 0):
            return a // b
        return a / b
    return b


def parse_num(s):
    if "." in s or "e" in s or "E" in s:
        return float(s)
    return int(s)


def press_digit(d):
    if state["reset_next"] or state["cur"] == "Fehler":
        state["cur"] = d
        state["reset_next"] = False
    elif state["cur"] == "0":
        state["cur"] = d
    elif len(state["cur"]) < 18:
        state["cur"] += d
    update_display(state["cur"])


def press_op(op):
    if state["cur"] == "Fehler":
        return
    val = parse_num(state["cur"])
    if state["acc"] is not None and state["op"] is not None and not state["reset_next"]:
        res = compute(state["acc"], val, state["op"])
        if res is None:
            state["cur"] = "Fehler"
            state["acc"] = None
            state["op"] = None
            state["reset_next"] = True
            update_display("Fehler")
            return
        state["acc"] = res
        state["cur"] = format_num(res)
        update_display(state["cur"])
    else:
        state["acc"] = val
    state["op"] = op
    state["reset_next"] = True


def press_eq():
    if state["cur"] == "Fehler":
        return
    if state["acc"] is None or state["op"] is None:
        return
    val = parse_num(state["cur"])
    res = compute(state["acc"], val, state["op"])
    if res is None:
        state["cur"] = "Fehler"
        state["acc"] = None
        state["op"] = None
        state["reset_next"] = True
        update_display("Fehler")
        return
    state["cur"] = format_num(res)
    state["acc"] = None
    state["op"] = None
    state["reset_next"] = True
    update_display(state["cur"])


def press_clear():
    state["cur"] = "0"
    state["acc"] = None
    state["op"] = None
    state["reset_next"] = False
    update_display("0")


LAYOUT = [
    ["7", "8", "9", "/"],
    ["4", "5", "6", "*"],
    ["1", "2", "3", "-"],
    ["C", "0", "=", "+"],
]


def make_handler(lbl):
    if lbl >= "0" and lbl <= "9":
        return lambda: press_digit(lbl)
    if lbl in ("+", "-", "*", "/"):
        return lambda: press_op(lbl)
    if lbl == "=":
        return press_eq
    return press_clear


for row_idx, row in enumerate(LAYOUT):
    for col_idx, lbl in enumerate(row):
        bx = 16 + col_idx * 58
        by = 54 + row_idx * 38
        win.add_button(lbl, x=bx, y=by, width=52, on_click=make_handler(lbl))

win.run()
