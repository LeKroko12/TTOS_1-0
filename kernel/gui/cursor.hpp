#pragma once

#include <stdint.h>
#include "arch/x86_64/idt.hpp"

namespace ttos::gui {

/**
 * @brief macOS-style anti-aliased graphical mouse cursor with save-under buffer,
 *        PS/2 IntelliMouse wheel support, and double-click detection.
 */
class Cursor {
public:
    static constexpr int      WIDTH           = 24;
    static constexpr int      HEIGHT          = 24;
    static constexpr uint64_t DOUBLE_CLICK_MS = 400ULL;
    static constexpr int      DOUBLE_CLICK_PX = 4;

    static void init(int start_x, int start_y);
    static void move_to(int new_x, int new_y);
    static void hide();
    static void show();
    static void poll_and_update();
    static void handle_mouse_byte(uint8_t data);

    static int     x();
    static int     y();
    static uint8_t buttons();
    static bool    consume_state_changed();
    static int     consume_wheel();
    static bool    has_wheel();

    // Tracks click timing and distance; returns 2 for double-click (<=400 ms, <=4 px), else 1.
    static uint8_t record_button_down(uint8_t button, int px, int py, uint64_t now_ms);

private:
    static void on_irq12(ttos::arch::InterruptFrame* frame);
    static void init_ps2_mouse();
    static void save_background(int px, int py);
    static void restore_background();
    static void draw_sprite();

    static int              x_;
    static int              y_;
    static volatile int     pending_dx_;
    static volatile int     pending_dy_;
    static volatile int     pending_wheel_;
    static volatile uint8_t buttons_;
    static volatile bool    state_changed_;
    static bool             visible_;
    static bool             ps2_ready_;
    static bool             has_wheel_;

    static uint64_t last_click_ms_;
    static int      last_click_x_;
    static int      last_click_y_;
    static uint8_t  last_click_btn_;

    static uint8_t  packet_[4];
    static int      packet_cycle_;
    static uint32_t save_under_[WIDTH * HEIGHT];
};

} // namespace ttos::gui
