#pragma once

#include <stddef.h>
#include <stdint.h>
#include "arch/x86_64/idt.hpp"

namespace ttos::drivers {

enum class KeyLayout : uint8_t {
    DE_QWERTZ = 0,
    US_QWERTY = 1,
};

enum class KeySpecial : uint8_t {
    NONE = 0,
    BACKSPACE,
    ENTER,
    TAB,
    ESCAPE,
    F1,
    F2,
};

struct KeyEvent {
    char       ch;
    uint8_t    scancode;
    bool       pressed;
    bool       shift;
    bool       ctrl;
    bool       alt;
    KeySpecial special;
};

/**
 * @brief PS/2 Keyboard Driver (Scancode Set 1) with DE QWERTZ and US QWERTY layouts.
 */
class Keyboard {
public:
    static constexpr size_t EVENT_QUEUE_SIZE = 64;
    static constexpr size_t TEXT_BUF_MAX     = 128;

    static void init(KeyLayout layout = KeyLayout::DE_QWERTZ);
    static void handle_scancode(uint8_t scancode);

    static bool poll_event(KeyEvent& out_event);

    static void set_layout(KeyLayout layout);
    static KeyLayout layout();
    static void toggle_layout();
    static const char* layout_name();

    static const char* typed_text();
    static size_t typed_length();
    static void clear_typed_text();
    static bool consume_text_dirty();

private:
    static void on_irq1(ttos::arch::InterruptFrame* frame);
    static void push_event(const KeyEvent& ev);
    static char translate_scancode(uint8_t code, bool shift_active);

    static KeyLayout layout_;
    static bool left_shift_;
    static bool right_shift_;
    static bool ctrl_;
    static bool alt_;
    static bool caps_lock_;
    static bool extended_prefix_;

    static KeyEvent event_queue_[EVENT_QUEUE_SIZE];
    static volatile size_t queue_head_;
    static volatile size_t queue_tail_;

    static char typed_buf_[TEXT_BUF_MAX + 1];
    static size_t typed_len_;
    static volatile bool text_dirty_;
};

} // namespace ttos::drivers
