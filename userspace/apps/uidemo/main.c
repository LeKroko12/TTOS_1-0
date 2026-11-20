/*
 * TTOS 1.0 - uidemo: TT-UI widget showcase (spec rev 4 §7.4)
 *
 * Demonstrates all 7 TT-UI widgets:
 *   - Label (title & click counter)
 *   - Button (click counter & clear canvas)
 *   - Input (echoes submitted text into the Textbox)
 *   - Checkbox (shows/hides the Canvas)
 *   - Textbox (multi-line echo log with scrollbar)
 *   - Progress (animated via 100 ms timer)
 *   - Canvas (interactive drawing surface)
 */
#include "tt_ui.h"

typedef struct demo_state {
    ttui_id_t lbl_count;
    ttui_id_t btn_count;
    ttui_id_t inp_echo;
    ttui_id_t chk_canvas;
    ttui_id_t txt_log;
    ttui_id_t prog_bar;
    ttui_id_t canvas;

    int32_t   clicks;
    int32_t   progress;
    int32_t   last_x;
    int32_t   last_y;
    bool      drawing;
    size_t    color_idx;
} demo_state_t;

static const uint32_t BRUSH_COLORS[] = {
    0x007AFFu, /* blue   */
    0x28CD41u, /* green  */
    0xFF9F0Au, /* orange */
    0xFF5F56u, /* red    */
    0x5856D6u, /* indigo */
};
#define BRUSH_COLOR_COUNT (sizeof(BRUSH_COLORS) / sizeof(BRUSH_COLORS[0]))

static void init_canvas_art(ttui_window_t* win, demo_state_t* st) {
    ttui_canvas_clear(win, st->canvas, ttui_color(win, TTUI_COLOR_PANEL));
    ttui_canvas_rect(win, st->canvas, 8, 8, 22, 14, 0x007AFFu);
    ttui_canvas_rect(win, st->canvas, 36, 8, 22, 14, 0x28CD41u);
    ttui_canvas_rect(win, st->canvas, 64, 8, 22, 14, 0xFF9F0Au);
    ttui_canvas_line(win, st->canvas, 8, 28, 232, 28, ttui_color(win, TTUI_COLOR_MUTED));
    ttui_canvas_text(win, st->canvas, 8, 36, "Klick & Ziehen zum Malen",
                     ttui_color(win, TTUI_COLOR_MUTED));
}

static void on_count_click(ttui_window_t* win, ttui_id_t id, void* user) {
    (void)id;
    demo_state_t* st = (demo_state_t*)user;
    st->clicks++;
    char buf[64];
    snprintf(buf, sizeof(buf), "Zaehler: %d", (int)st->clicks);
    ttui_set_text(win, st->lbl_count, buf);
}

static void on_clear_click(ttui_window_t* win, ttui_id_t id, void* user) {
    (void)id;
    demo_state_t* st = (demo_state_t*)user;
    init_canvas_art(win, st);
}

static void on_input_submit(ttui_window_t* win, ttui_id_t id, void* user) {
    demo_state_t* st = (demo_state_t*)user;
    char text[TTUI_TEXT_MAX + 1];
    int64_t len = ttui_get_text(win, id, text, sizeof(text));
    if (len > 0) {
        char line[TTUI_TEXT_MAX + 16];
        snprintf(line, sizeof(line), "> %s\n", text);
        ttui_append_text(win, st->txt_log, line);
        ttui_set_text(win, id, "");
    }
}

static void on_canvas_toggle(ttui_window_t* win, ttui_id_t id, void* user) {
    demo_state_t* st = (demo_state_t*)user;
    int64_t checked = ttui_get_value(win, id);
    ttui_set_visible(win, st->canvas, checked != 0);
}

static void on_progress_timer(ttui_window_t* win, int64_t timer_id, void* user) {
    (void)timer_id;
    demo_state_t* st = (demo_state_t*)user;
    st->progress = (st->progress + 2) % 102;
    ttui_set_value(win, st->prog_bar, st->progress);
}

static void on_canvas_mouse(ttui_window_t* win, ttui_id_t id, const ttos_event_t* ev, void* user) {
    demo_state_t* st = (demo_state_t*)user;
    if (ev->type == TTOS_EV_MOUSE_DOWN && (ev->buttons & TTOS_BTN_LEFT)) {
        st->color_idx = (st->color_idx + 1) % BRUSH_COLOR_COUNT;
        st->drawing = true;
        st->last_x = ev->x;
        st->last_y = ev->y;
        uint32_t col = BRUSH_COLORS[st->color_idx];
        ttui_canvas_rect(win, id, ev->x - 2, ev->y - 2, 5, 5, col);
    } else if (ev->type == TTOS_EV_MOUSE_MOVE && st->drawing && (ev->buttons & TTOS_BTN_LEFT)) {
        uint32_t col = BRUSH_COLORS[st->color_idx];
        ttui_canvas_line(win, id, st->last_x, st->last_y, ev->x, ev->y, col);
        ttui_canvas_rect(win, id, ev->x - 1, ev->y - 1, 3, 3, col);
        st->last_x = ev->x;
        st->last_y = ev->y;
    } else if (ev->type == TTOS_EV_MOUSE_UP) {
        st->drawing = false;
    }
}

int main(int argc, char** argv) {
    (void)argc;
    (void)argv;

    ttui_window_t* win = ttui_window_create("TT-UI Demo", 520, 360);
    if (!win) {
        return 1;
    }

    demo_state_t st;
    memset(&st, 0, sizeof(st));

    /* Header & counter */
    ttui_add_label(win, "TT-UI Widget-Demo (F2: Theme, Tab: Fokus)", 16, 14);
    st.btn_count = ttui_add_button(win, "Zaehler +1", 16, 40, 0, on_count_click, &st);
    st.lbl_count = ttui_add_label(win, "Zaehler: 0", 140, 46);
    ttui_add_button(win, "Canvas leeren", 360, 40, 144, on_clear_click, &st);

    /* Input + Textbox echo */
    st.inp_echo = ttui_add_input(win, "Text eingeben + Enter...", 16, 80, 232, on_input_submit, &st);
    st.txt_log  = ttui_add_textbox(win, 16, 118, 232, 180);
    ttui_append_text(win, st.txt_log, "Willkommen bei TT-UI!\nEingabe oben wird hier geloggt.\n");

    /* Checkbox + Canvas */
    st.chk_canvas = ttui_add_checkbox(win, "Canvas anzeigen", 264, 80, on_canvas_toggle, &st);
    ttui_set_value(win, st.chk_canvas, 1);

    st.canvas = ttui_add_canvas(win, 264, 118, 240, 180, on_canvas_mouse, &st);
    init_canvas_art(win, &st);

    /* Progress bar driven by 100 ms timer */
    ttui_add_label(win, "Timer-Fortschritt (100 ms):", 16, 312);
    st.prog_bar = ttui_add_progress(win, 244, 314, 260);
    ttui_add_timer(win, 100, on_progress_timer, &st);

    ttui_focus(win, st.inp_echo);

    ttui_run(win);
    ttui_window_destroy(win);
    return 0;
}
