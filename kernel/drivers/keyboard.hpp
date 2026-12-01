#pragma once

#include <stddef.h>
#include <stdint.h>
#include "arch/x86_64/idt.hpp"

namespace ttos::drivers {

enum class KeyLayout : uint8_t {
    DE_QWERTZ = 0,
    US_QWERTY = 1,
};

// FROZEN VALUES (architecture spec §5.6): numerically identical to TTOS_KEY_*
// in kernel/include/ttos/abi/win.h. Existing values 0..6 are unchanged; the
// driver (owner kernel_core) must emit 7..26 from E0-extended and F-key scancodes.
enum class KeySpecial : uint8_t {
    NONE      = 0,
    BACKSPACE = 1,
    ENTER     = 2,
    TAB       = 3,
    ESCAPE    = 4,
    F1        = 5,
    F2        = 6,
    UP        = 7,
    DOWN      = 8,
    LEFT      = 9,
    RIGHT     = 10,
    HOME      = 11,
    END       = 12,
    PAGE_UP   = 13,
    PAGE_DOWN = 14,
    DELETE    = 15,
    INSERT    = 16,
    F3        = 17,
    F4        = 18,
    F5        = 19,
    F6        = 20,
    F7        = 21,
    F8        = 22,
    F9        = 23,
    F10       = 24,
    F11       = 25,
    F12       = 26,
};

// Semantics (spec §5.6): `pressed` events repeat with typematic auto-repeat.
// For special keys `ch == 0`. While Ctrl is held `ch` is the unshifted
// lowercase character of the key (e.g. Ctrl+S -> ch='s', ctrl=true).
// DE layout: umlauts, sz, euro and Latin-1 symbols are reported in cp (spec rev 9 §5.14).
struct KeyEvent {
    char       ch;
    uint8_t    scancode;
    bool       pressed;
    bool       shift;
    bool       ctrl;
    bool       alt;
    KeySpecial special;
    uint32_t   cp;      // Unicode code point of the produced character, 0 if none
                        // (spec rev 9 §5.14). ch == cp for cp < 0x80, else ch == 0.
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
    static void handle_extended(uint8_t code, bool released);
    static void emit(uint8_t code, bool released, char ch, KeySpecial special);
    static void update_typed_text(char ch, KeySpecial special);

    static KeyLayout layout_;
    static bool left_shift_;
    static bool right_shift_;
    static bool left_ctrl_;
    static bool right_ctrl_;
    static bool left_alt_;
    static bool right_alt_;     // AltGr in the DE layout, plain Alt in the US layout
    static bool caps_lock_;
    static bool num_lock_;
    static bool extended_prefix_;
    static uint8_t pause_skip_; // remaining bytes of an E1 (Pause) sequence

    static KeyEvent event_queue_[EVENT_QUEUE_SIZE];
    static volatile size_t queue_head_;
    static volatile size_t queue_tail_;

    static char typed_buf_[TEXT_BUF_MAX + 1];
    static size_t typed_len_;
    static volatile bool text_dirty_;
};

} // namespace ttos::drivers
