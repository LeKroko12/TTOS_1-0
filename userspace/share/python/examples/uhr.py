# Analog clock app using TT-UI Canvas and 1-second timer
import math
import time
import tt_ui

SIZE = 240
CX = SIZE // 2
CY = SIZE // 2
RADIUS = 104

win = tt_ui.Window(title="TT-Uhr", width=260, height=290)
canvas = win.add_canvas(x=10, y=10, width=SIZE, height=SIZE)
time_lbl = win.add_label("00:00:00", x=98, y=260)


DEG_TO_RAD = math.pi / 180.0


def draw_hand(angle_deg, length, color):
    rad = (angle_deg - 90.0) * DEG_TO_RAD
    x1 = int(round(CX + math.cos(rad) * length))
    y1 = int(round(CY + math.sin(rad) * length))
    canvas.line(CX, CY, x1, y1, color)


def update_clock():
    bg = tt_ui.color(tt_ui.PANEL)
    fg = tt_ui.color(tt_ui.FG)
    muted = tt_ui.color(tt_ui.MUTED)
    accent = tt_ui.color(tt_ui.ACCENT)
    danger = tt_ui.color(tt_ui.DANGER)

    canvas.clear(bg)

    # Outer dial ring (60 segments)
    prev_x = CX
    prev_y = CY - RADIUS
    for i in range(1, 61):
        ang = (i * 6.0 - 90.0) * DEG_TO_RAD
        nx = int(round(CX + math.cos(ang) * RADIUS))
        ny = int(round(CY + math.sin(ang) * RADIUS))
        canvas.line(prev_x, prev_y, nx, ny, muted)
        prev_x = nx
        prev_y = ny

    # 12 hour ticks
    for h in range(12):
        ang = (h * 30.0 - 90.0) * DEG_TO_RAD
        r0 = RADIUS - 10
        r1 = RADIUS - 2
        x0 = int(round(CX + math.cos(ang) * r0))
        y0 = int(round(CY + math.sin(ang) * r0))
        x1 = int(round(CX + math.cos(ang) * r1))
        y1 = int(round(CY + math.sin(ang) * r1))
        canvas.line(x0, y0, x1, y1, fg)

    try:
        tm = time.localtime()
        hour = tm[3]
        minute = tm[4]
        second = tm[5]
    except OSError:
        time_lbl.set_text("RTC Fehler")
        return

    hour_ang = ((hour % 12) + minute / 60.0) * 30.0
    min_ang = (minute + second / 60.0) * 6.0
    sec_ang = second * 6.0

    draw_hand(hour_ang, 54, fg)
    draw_hand(min_ang, 80, accent)
    draw_hand(sec_ang, 92, danger)
    canvas.rect(CX - 2, CY - 2, 5, 5, fg)

    time_lbl.set_text(f"{hour:02d}:{minute:02d}:{second:02d}")


update_clock()
win.every(1000, update_clock)
win.run()
