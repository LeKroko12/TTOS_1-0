// Simple typed calculator app using TT-UI (/share/js/examples/rechner.ts)
import * as tt_ui from "tt_ui";

type OpSymbol = "+" | "-" | "*" | "/";

interface CalcState {
    cur: string;
    acc: number | null;
    op: OpSymbol | null;
    reset_next: boolean;
}

const win: tt_ui.Window = new tt_ui.Window({ title: "TT-Rechner", width: 256, height: 230 });
const display: tt_ui.Widget = win.add_label("0", { x: 16, y: 18 });

const state: CalcState = {
    cur: "0",
    acc: null,
    op: null,
    reset_next: false,
};

function update_display(txt: string): void {
    display.set_text(txt);
}

function format_num(val: number): string {
    if (!Number.isFinite(val)) {
        return "Fehler";
    }
    if (Number.isInteger(val) && Math.abs(val) < 1e12) {
        return String(val);
    }
    let s: string = String(val);
    if (s.length > 24) {
        s = val.toPrecision(8);
    }
    return s;
}

function compute(a: number, b: number, op: OpSymbol): number | null {
    if (op === "+") return a + b;
    if (op === "-") return a - b;
    if (op === "*") return a * b;
    if (op === "/") {
        if (b === 0) return null;
        return a / b;
    }
    return b;
}

function press_digit(d: string): void {
    if (state.reset_next || state.cur === "Fehler") {
        state.cur = d;
        state.reset_next = false;
    } else if (state.cur === "0") {
        state.cur = d;
    } else if (state.cur.length < 18) {
        state.cur += d;
    }
    update_display(state.cur);
}

function press_op(op: OpSymbol): void {
    if (state.cur === "Fehler") {
        return;
    }
    const val: number = Number(state.cur);
    if (state.acc !== null && state.op !== null && !state.reset_next) {
        const res: number | null = compute(state.acc, val, state.op);
        if (res === null) {
            state.cur = "Fehler";
            state.acc = null;
            state.op = null;
            state.reset_next = true;
            update_display("Fehler");
            return;
        }
        state.acc = res;
        state.cur = format_num(res);
        update_display(state.cur);
    } else {
        state.acc = val;
    }
    state.op = op;
    state.reset_next = true;
}

function press_eq(): void {
    if (state.cur === "Fehler") {
        return;
    }
    if (state.acc === null || state.op === null) {
        return;
    }
    const val: number = Number(state.cur);
    const res: number | null = compute(state.acc, val, state.op);
    if (res === null) {
        state.cur = "Fehler";
        state.acc = null;
        state.op = null;
        state.reset_next = true;
        update_display("Fehler");
        return;
    }
    state.cur = format_num(res);
    state.acc = null;
    state.op = null;
    state.reset_next = true;
    update_display(state.cur);
}

function press_clear(): void {
    state.cur = "0";
    state.acc = null;
    state.op = null;
    state.reset_next = false;
    update_display("0");
}

const LAYOUT: string[][] = [
    ["7", "8", "9", "/"],
    ["4", "5", "6", "*"],
    ["1", "2", "3", "-"],
    ["C", "0", "=", "+"],
];

function make_handler(lbl: string): () => void {
    if (lbl >= "0" && lbl <= "9") {
        return (): void => press_digit(lbl);
    }
    if (lbl === "+" || lbl === "-" || lbl === "*" || lbl === "/") {
        const op: OpSymbol = lbl as OpSymbol;
        return (): void => press_op(op);
    }
    if (lbl === "=") {
        return press_eq;
    }
    return press_clear;
}

for (let row_idx = 0; row_idx < LAYOUT.length; ++row_idx) {
    const row: string[] = LAYOUT[row_idx];
    for (let col_idx = 0; col_idx < row.length; ++col_idx) {
        const lbl: string = row[col_idx];
        const bx: number = 16 + col_idx * 58;
        const by: number = 54 + row_idx * 38;
        win.add_button(lbl, { x: bx, y: by, width: 52, on_click: make_handler(lbl) });
    }
}

win.run();
