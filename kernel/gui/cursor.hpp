#pragma once

#include <stdint.h>
#include "arch/x86_64/idt.hpp"

namespace ttos::gui {

/**
 * @brief macOS-style anti-aliased graphical mouse cursor with save-under buffer and PS/2 IRQ12/polling.
 */
class Cursor {
public:
    static constexpr int WIDTH  = 24;
    static constexpr int HEIGHT = 24;

    static void init(int start_x, int start_y);
    static void move_to(int new_x, int new_y);
    static void hide();
    static void show();
    static void poll_and_update();
    static void handle_mouse_byte(uint8_t data);

    static int x();
    static int y();
    static uint8_t buttons();
    static bool consume_state_changed();

private:
    static void on_irq12(ttos::arch::InterruptFrame* frame);
    static void init_ps2_mouse();
    static void save_background(int px, int py);
    static void restore_background();
    static void draw_sprite();

    static int x_;
    static int y_;
    static volatile int pending_dx_;
    static volatile int pending_dy_;
    static volatile uint8_t buttons_;
    static volatile bool state_changed_;
    static bool visible_;
    static bool ps2_ready_;

    static uint8_t packet_[3];
    static int packet_cycle_;
    static uint32_t save_under_[WIDTH * HEIGHT];
};

} // namespace ttos::gui
