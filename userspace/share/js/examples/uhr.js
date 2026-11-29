// Analog clock app using TT-UI Canvas and 1-second timer (/share/js/examples/uhr.js)
import * as tt_ui from "tt_ui";

const SIZE = 240;
const CX = SIZE / 2;
const CY = SIZE / 2;
const RADIUS = 104;
const DEG_TO_RAD = Math.PI / 180.0;

const win = new tt_ui.Window({ title: "TT-Uhr", width: 260, height: 290 });
const canvas = win.add_canvas({ x: 10, y: 10, width: SIZE, height: SIZE });
const time_lbl = win.add_label("00:00:00", { x: 98, y: 260 });

function pad2(n) {
    return String(n).padStart(2, "0");
}

function draw_hand(angle_deg, length, color) {
    const rad = (angle_deg - 90.0) * DEG_TO_RAD;
    const x1 = Math.round(CX + Math.cos(rad) * length);
    const y1 = Math.round(CY + Math.sin(rad) * length);
    canvas.line(CX, CY, x1, y1, color);
}

function update_clock() {
    const bg = tt_ui.color(tt_ui.PANEL);
    const fg = tt_ui.color(tt_ui.FG);
    const muted = tt_ui.color(tt_ui.MUTED);
    const accent = tt_ui.color(tt_ui.ACCENT);
    const danger = tt_ui.color(tt_ui.DANGER);

    canvas.clear(bg);

    let prev_x = CX;
    let prev_y = CY - RADIUS;
    for (let i = 1; i <= 60; ++i) {
        const ang = (i * 6.0 - 90.0) * DEG_TO_RAD;
        const nx = Math.round(CX + Math.cos(ang) * RADIUS);
        const ny = Math.round(CY + Math.sin(ang) * RADIUS);
        canvas.line(prev_x, prev_y, nx, ny, muted);
        prev_x = nx;
        prev_y = ny;
    }

    for (let h = 0; h < 12; ++h) {
        const ang = (h * 30.0 - 90.0) * DEG_TO_RAD;
        const r0 = RADIUS - 10;
        const r1 = RADIUS - 2;
        const x0 = Math.round(CX + Math.cos(ang) * r0);
        const y0 = Math.round(CY + Math.sin(ang) * r0);
        const x1 = Math.round(CX + Math.cos(ang) * r1);
        const y1 = Math.round(CY + Math.sin(ang) * r1);
        canvas.line(x0, y0, x1, y1, fg);
    }

    const now = new Date();
    const hour = now.getHours();
    const minute = now.getMinutes();
    const second = now.getSeconds();

    const hour_ang = ((hour % 12) + minute / 60.0) * 30.0;
    const min_ang = (minute + second / 60.0) * 6.0;
    const sec_ang = second * 6.0;

    draw_hand(hour_ang, 54, fg);
    draw_hand(min_ang, 80, accent);
    draw_hand(sec_ang, 92, danger);
    canvas.rect(CX - 2, CY - 2, 5, 5, fg);

    time_lbl.set_text(`${pad2(hour)}:${pad2(minute)}:${pad2(second)}`);
}

update_clock();
win.every(1000, update_clock);
win.run();
