#include "drivers/keyboard.hpp"
#include "arch/x86_64/io.hpp"
#include "gui/cursor.hpp"

/*
 * TTOS 1.0 - PS/2 keyboard, scancode set 1 (spec §5.6)
 *
 * - E0-prefixed navigation keys, numpad Enter/'/', right Ctrl, AltGr
 * - F1..F12, typematic repeat (repeated make codes -> pressed=true events),
 *   break codes -> pressed=false events
 * - AltGr (DE) produces @ { [ ] } \ ~ | (ch) plus euro, micro, superscript 2/3 (cp only) and does NOT set `alt`
 * - while Ctrl is held `ch` is the unshifted character of the key
 * - special keys always carry ch = 0; `ch` is strictly ASCII 0x20..0x7E or 0
 * - `cp` (spec rev 9 §5.14) is the Unicode code point of the produced
 *   character: ch == cp for cp < 0x80, ch == 0 for the DE Latin-1 layer
 *   (ae oe ue sz, degree, acute, section, superscripts, euro, micro). cp is 0
 *   for special keys, while Ctrl is held and for keys without a character.
 *   No dead keys: every key yields its character immediately.
 *
 * The IRQ handler only touches the SPSC event ring and modifier state
 * (spec §4.2, §4.3 E10).
 */

namespace ttos::drivers {

using namespace ttos::arch;

KeyLayout Keyboard::layout_ = KeyLayout::DE_QWERTZ;
bool Keyboard::left_shift_ = false;
bool Keyboard::right_shift_ = false;
bool Keyboard::left_ctrl_ = false;
bool Keyboard::right_ctrl_ = false;
bool Keyboard::left_alt_ = false;
bool Keyboard::right_alt_ = false;
bool Keyboard::caps_lock_ = false;
bool Keyboard::num_lock_ = true;
bool Keyboard::extended_prefix_ = false;
uint8_t Keyboard::pause_skip_ = 0;

KeyEvent Keyboard::event_queue_[Keyboard::EVENT_QUEUE_SIZE]{};
volatile size_t Keyboard::queue_head_ = 0;
volatile size_t Keyboard::queue_tail_ = 0;

char Keyboard::typed_buf_[Keyboard::TEXT_BUF_MAX + 1]{};
size_t Keyboard::typed_len_ = 0;
volatile bool Keyboard::text_dirty_ = false;

namespace {

constexpr uint16_t PS2_DATA_PORT   = 0x60;
constexpr uint16_t PS2_STATUS_PORT = 0x64;

constexpr size_t TABLE_SIZE = 0x59;   // covers 0x00..0x58 (incl. 0x56 '<>|' key)

// Make codes (scancode set 1)
constexpr uint8_t SC_ESCAPE     = 0x01;
constexpr uint8_t SC_BACKSPACE  = 0x0E;
constexpr uint8_t SC_TAB        = 0x0F;
constexpr uint8_t SC_ENTER      = 0x1C;
constexpr uint8_t SC_CTRL       = 0x1D;
constexpr uint8_t SC_LSHIFT     = 0x2A;
constexpr uint8_t SC_RSHIFT     = 0x36;
constexpr uint8_t SC_KP_STAR    = 0x37;
constexpr uint8_t SC_ALT        = 0x38;
constexpr uint8_t SC_CAPSLOCK   = 0x3A;
constexpr uint8_t SC_F1         = 0x3B;
constexpr uint8_t SC_F10        = 0x44;
constexpr uint8_t SC_NUMLOCK    = 0x45;
constexpr uint8_t SC_SCROLLLOCK = 0x46;
constexpr uint8_t SC_KP_FIRST   = 0x47;   // keypad 7
constexpr uint8_t SC_KP_LAST    = 0x53;   // keypad .
constexpr uint8_t SC_F11        = 0x57;
constexpr uint8_t SC_F12        = 0x58;

// US QWERTY, unshifted / shifted
constexpr char US_LOWER[TABLE_SIZE] = {
    0,    0,   '1', '2', '3', '4', '5', '6', '7', '8', '9', '0', '-', '=',  0,   0,
    'q', 'w',  'e', 'r', 't', 'y', 'u', 'i', 'o', 'p', '[', ']', 0,    0,  'a', 's',
    'd', 'f',  'g', 'h', 'j', 'k', 'l', ';', '\'','`', 0,  '\\','z', 'x', 'c', 'v',
    'b', 'n',  'm', ',', '.', '/', 0,   '*', 0,   ' ', 0,   0,   0,   0,   0,   0,
    0,    0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,
    0,    0,   0,   0,   0,   0,  '\\', 0,   0
};

constexpr char US_UPPER[TABLE_SIZE] = {
    0,    0,   '!', '@', '#', '$', '%', '^', '&', '*', '(', ')', '_', '+',  0,   0,
    'Q', 'W',  'E', 'R', 'T', 'Y', 'U', 'I', 'O', 'P', '{', '}', 0,    0,  'A', 'S',
    'D', 'F',  'G', 'H', 'J', 'K', 'L', ':', '"', '~', 0,   '|', 'Z', 'X', 'C', 'V',
    'B', 'N',  'M', '<', '>', '?', 0,   '*', 0,   ' ', 0,   0,   0,   0,   0,   0,
    0,    0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,
    0,    0,   0,   0,   0,   0,  '|',  0,   0
};

// DE QWERTZ, unshifted / shifted. Keys whose glyph is not ASCII
// (ss, ue, oe, ae, acute, section sign, degree) yield 0.
constexpr char DE_LOWER[TABLE_SIZE] = {
    0,    0,   '1', '2', '3', '4', '5', '6', '7', '8', '9', '0', 0,    0,   0,   0,
    'q', 'w',  'e', 'r', 't', 'z', 'u', 'i', 'o', 'p', 0,   '+', 0,    0,  'a', 's',
    'd', 'f',  'g', 'h', 'j', 'k', 'l', 0,   0,   '^', 0,   '#', 'y', 'x', 'c', 'v',
    'b', 'n',  'm', ',', '.', '-', 0,   '*', 0,   ' ', 0,   0,   0,   0,   0,   0,
    0,    0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,
    0,    0,   0,   0,   0,   0,  '<',  0,   0
};

constexpr char DE_UPPER[TABLE_SIZE] = {
    0,    0,   '!', '"', 0,   '$', '%', '&', '/', '(', ')', '=', '?', '`',  0,   0,
    'Q', 'W',  'E', 'R', 'T', 'Z', 'U', 'I', 'O', 'P', 0,   '*', 0,    0,  'A', 'S',
    'D', 'F',  'G', 'H', 'J', 'K', 'L', 0,   0,   0,   0,   '\'','Y', 'X', 'C', 'V',
    'B', 'N',  'M', ';', ':', '_', 0,   '*', 0,   ' ', 0,   0,   0,   0,   0,   0,
    0,    0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,
    0,    0,   0,   0,   0,   0,  '>',  0,   0
};

// DE AltGr layer (spec §5.6). Everything else yields 0.
char de_altgr(uint8_t code) {
    switch (code) {
        case 0x10: return '@';   // AltGr+Q
        case 0x08: return '{';   // AltGr+7
        case 0x09: return '[';   // AltGr+8
        case 0x0A: return ']';   // AltGr+9
        case 0x0B: return '}';   // AltGr+0
        case 0x0C: return '\\';  // AltGr+sz
        case 0x1B: return '~';   // AltGr++
        case 0x56: return '|';   // AltGr+<
        default:   return 0;
    }
}

// DE code points that are not ASCII (spec rev 9 §5.14). Only consulted for
// main-block keys whose ASCII translation is 0 (no Ctrl). Caps Lock applies to
// the umlaut letters, not to sz. Returns 0 if the key has no such character.
uint32_t de_latin1_cp(uint8_t code, bool shift, bool caps, bool altgr) {
    if (altgr) {
        switch (code) {
            case 0x12: return 0x20ACu;  // AltGr+E: euro sign
            case 0x32: return 0x00B5u;  // AltGr+M: micro sign
            case 0x04: return 0x00B3u;  // AltGr+3: superscript three
            case 0x03: return 0x00B2u;  // AltGr+2: superscript two
            default:   return 0;
        }
    }
    const bool upper = shift != caps;   // letters only
    switch (code) {
        case 0x28: return upper ? 0x00C4u : 0x00E4u;    // A/a umlaut
        case 0x27: return upper ? 0x00D6u : 0x00F6u;    // O/o umlaut
        case 0x1A: return upper ? 0x00DCu : 0x00FCu;    // U/u umlaut
        case 0x0C: return shift ? 0u : 0x00DFu;         // sz (Shift: '?' is ASCII)
        case 0x29: return shift ? 0x00B0u : 0u;         // Shift+^: degree sign
        case 0x0D: return shift ? 0u : 0x00B4u;         // acute accent (Shift: '`')
        case 0x04: return shift ? 0x00A7u : 0u;         // Shift+3: section sign
        default:   return 0;
    }
}

// Keypad 7 8 9 - 4 5 6 + 1 2 3 0 . (0x47..0x53)
constexpr char KEYPAD_CHARS[SC_KP_LAST - SC_KP_FIRST + 1] = {
    '7', '8', '9', '-', '4', '5', '6', '+', '1', '2', '3', '0', '.'
};

// Keypad navigation meaning when NumLock is off.
KeySpecial keypad_special(uint8_t code) {
    switch (code) {
        case 0x47: return KeySpecial::HOME;
        case 0x48: return KeySpecial::UP;
        case 0x49: return KeySpecial::PAGE_UP;
        case 0x4B: return KeySpecial::LEFT;
        case 0x4D: return KeySpecial::RIGHT;
        case 0x4F: return KeySpecial::END;
        case 0x50: return KeySpecial::DOWN;
        case 0x51: return KeySpecial::PAGE_DOWN;
        case 0x52: return KeySpecial::INSERT;
        case 0x53: return KeySpecial::DELETE;
        default:   return KeySpecial::NONE;
    }
}

// E0-prefixed keys (spec §5.6 table).
KeySpecial extended_special(uint8_t code) {
    switch (code) {
        case 0x48: return KeySpecial::UP;
        case 0x50: return KeySpecial::DOWN;
        case 0x4B: return KeySpecial::LEFT;
        case 0x4D: return KeySpecial::RIGHT;
        case 0x47: return KeySpecial::HOME;
        case 0x4F: return KeySpecial::END;
        case 0x49: return KeySpecial::PAGE_UP;
        case 0x51: return KeySpecial::PAGE_DOWN;
        case 0x52: return KeySpecial::INSERT;
        case 0x53: return KeySpecial::DELETE;
        case 0x1C: return KeySpecial::ENTER;   // keypad Enter
        default:   return KeySpecial::NONE;
    }
}

KeySpecial function_key(uint8_t code) {
    if (code == SC_F1) return KeySpecial::F1;
    if (code == SC_F1 + 1) return KeySpecial::F2;
    if (code >= SC_F1 + 2 && code <= SC_F10) {
        // F3..F10 are contiguous in both the scancode and the KeySpecial space.
        return static_cast<KeySpecial>(static_cast<uint8_t>(KeySpecial::F3) + (code - (SC_F1 + 2)));
    }
    if (code == SC_F11) return KeySpecial::F11;
    if (code == SC_F12) return KeySpecial::F12;
    return KeySpecial::NONE;
}

inline bool is_lower_alpha(char ch) {
    return ch >= 'a' && ch <= 'z';
}

inline char ascii_or_zero(char ch) {
    return (ch >= 0x20 && ch <= 0x7E) ? ch : 0;
}

} // namespace

void Keyboard::on_irq1(InterruptFrame*) {
    for (int i = 0; i < 8; ++i) {
        uint8_t status = inb(PS2_STATUS_PORT);
        if ((status & 0x01U) == 0) {
            break;
        }
        uint8_t data = inb(PS2_DATA_PORT);
        if ((status & 0x20U) != 0) {
            ttos::gui::Cursor::handle_mouse_byte(data);
        } else {
            handle_scancode(data);
        }
    }
}

void Keyboard::init(KeyLayout layout) {
    layout_ = layout;
    left_shift_ = false;
    right_shift_ = false;
    left_ctrl_ = false;
    right_ctrl_ = false;
    left_alt_ = false;
    right_alt_ = false;
    caps_lock_ = false;
    num_lock_ = true;
    extended_prefix_ = false;
    pause_skip_ = 0;
    queue_head_ = 0;
    queue_tail_ = 0;
    typed_len_ = 0;
    typed_buf_[0] = '\0';
    text_dirty_ = false;

    Idt::register_irq_handler(1, &Keyboard::on_irq1);
}

char Keyboard::translate_scancode(uint8_t code, bool shift_active) {
    if (code >= TABLE_SIZE) {
        return 0;
    }
    const bool de = (layout_ == KeyLayout::DE_QWERTZ);
    const char* lower = de ? DE_LOWER : US_LOWER;
    const char* upper = de ? DE_UPPER : US_UPPER;

    // Ctrl: unshifted character of the key, independent of Shift/CapsLock.
    if (left_ctrl_ || right_ctrl_) {
        return ascii_or_zero(lower[code]);
    }
    // AltGr (DE only): dedicated third layer.
    if (de && right_alt_) {
        return de_altgr(code);
    }

    const char base = lower[code];
    if (is_lower_alpha(base)) {
        const bool upper_case = shift_active != caps_lock_;
        return ascii_or_zero(upper_case ? upper[code] : base);
    }
    return ascii_or_zero(shift_active ? upper[code] : base);
}

void Keyboard::push_event(const KeyEvent& ev) {
    size_t next_head = (queue_head_ + 1) % EVENT_QUEUE_SIZE;
    if (next_head != queue_tail_) {
        event_queue_[queue_head_] = ev;
        queue_head_ = next_head;
    }
}

void Keyboard::update_typed_text(char ch, KeySpecial special) {
    if (special == KeySpecial::ESCAPE) {
        clear_typed_text();
    } else if (special == KeySpecial::BACKSPACE) {
        if (typed_len_ > 0) {
            --typed_len_;
            typed_buf_[typed_len_] = '\0';
            text_dirty_ = true;
        }
    } else if (special == KeySpecial::NONE && ch != 0 && !(left_ctrl_ || right_ctrl_) &&
               !left_alt_ && typed_len_ < TEXT_BUF_MAX) {
        typed_buf_[typed_len_++] = ch;
        typed_buf_[typed_len_] = '\0';
        text_dirty_ = true;
    }
}

void Keyboard::emit(uint8_t code, bool released, char ch, KeySpecial special) {
    if (special != KeySpecial::NONE) {
        ch = 0;   // special keys never carry a character
    }
    ch = ascii_or_zero(ch);

    const bool ctrl = left_ctrl_ || right_ctrl_;
    const bool shift = left_shift_ || right_shift_;
    uint32_t cp = 0;
    if (special == KeySpecial::NONE && !ctrl) {
        if (ch != 0) {
            cp = static_cast<uint8_t>(ch);
        } else if (layout_ == KeyLayout::DE_QWERTZ && code < TABLE_SIZE) {
            // ch == 0 without a special key only happens for main-block keys
            // (extended and keypad keys always carry an ASCII character here).
            cp = de_latin1_cp(code, shift, caps_lock_, right_alt_);
        }
    }

    if (!released) {
        update_typed_text(ch, special);
    }

    // AltGr in the DE layout is not reported as `alt`.
    const bool alt = left_alt_ || (right_alt_ && layout_ != KeyLayout::DE_QWERTZ);
    push_event(KeyEvent{
        .ch       = ch,
        .scancode = code,
        .pressed  = !released,
        .shift    = shift,
        .ctrl     = ctrl,
        .alt      = alt,
        .special  = special,
        .cp       = cp,
    });
}

void Keyboard::handle_extended(uint8_t code, bool released) {
    switch (code) {
        case SC_CTRL:            // right Ctrl
            right_ctrl_ = !released;
            return;
        case SC_ALT:             // AltGr (DE) / right Alt (US)
            right_alt_ = !released;
            return;
        case SC_LSHIFT:          // fake shifts around PrtSc / navigation keys
        case SC_RSHIFT:
        case SC_KP_STAR:         // PrtSc
        case 0x5B:               // left GUI
        case 0x5C:               // right GUI
        case 0x5D:               // menu
            return;
        case 0x35:               // keypad '/'
            emit(code, released, '/', KeySpecial::NONE);
            return;
        default:
            break;
    }

    const KeySpecial special = extended_special(code);
    if (special != KeySpecial::NONE) {
        emit(code, released, 0, special);
    }
}

void Keyboard::handle_scancode(uint8_t scancode) {
    // Pause/Break: E1 1D 45 E1 9D C5 - swallow the whole sequence.
    if (pause_skip_ > 0) {
        --pause_skip_;
        return;
    }
    if (scancode == 0xE1) {
        pause_skip_ = 2;
        return;
    }
    if (scancode == 0xE0) {
        extended_prefix_ = true;
        return;
    }
    // Controller replies (ACK, resend, echo, errors) are not key events.
    if (scancode == 0x00 || scancode == 0xFA || scancode == 0xFE ||
        scancode == 0xEE || scancode == 0xFF) {
        extended_prefix_ = false;
        return;
    }

    const bool released = (scancode & 0x80U) != 0;
    const uint8_t code = scancode & 0x7FU;

    if (extended_prefix_) {
        extended_prefix_ = false;
        handle_extended(code, released);
        return;
    }

    // Modifiers and lock keys (no events).
    switch (code) {
        case SC_LSHIFT: left_shift_ = !released; return;
        case SC_RSHIFT: right_shift_ = !released; return;
        case SC_CTRL:   left_ctrl_ = !released; return;
        case SC_ALT:    left_alt_ = !released; return;
        case SC_CAPSLOCK:
            if (!released) caps_lock_ = !caps_lock_;
            return;
        case SC_NUMLOCK:
            if (!released) num_lock_ = !num_lock_;
            return;
        case SC_SCROLLLOCK:
            return;
        default:
            break;
    }

    if (code == SC_ESCAPE) {
        emit(code, released, 0, KeySpecial::ESCAPE);
        return;
    }
    if (code == SC_BACKSPACE) {
        emit(code, released, 0, KeySpecial::BACKSPACE);
        return;
    }
    if (code == SC_TAB) {
        emit(code, released, 0, KeySpecial::TAB);
        return;
    }
    if (code == SC_ENTER) {
        emit(code, released, 0, KeySpecial::ENTER);
        return;
    }

    const KeySpecial fkey = function_key(code);
    if (fkey != KeySpecial::NONE) {
        emit(code, released, 0, fkey);
        return;
    }

    if (code >= SC_KP_FIRST && code <= SC_KP_LAST) {
        const char kp = KEYPAD_CHARS[code - SC_KP_FIRST];
        if (kp == '-' || kp == '+') {
            emit(code, released, kp, KeySpecial::NONE);
        } else if (num_lock_) {
            const char dec = (layout_ == KeyLayout::DE_QWERTZ && kp == '.') ? ',' : kp;
            emit(code, released, dec, KeySpecial::NONE);
        } else {
            const KeySpecial nav = keypad_special(code);
            if (nav != KeySpecial::NONE) {
                emit(code, released, 0, nav);
            }
        }
        return;
    }

    emit(code, released, translate_scancode(code, left_shift_ || right_shift_), KeySpecial::NONE);
}

bool Keyboard::poll_event(KeyEvent& out_event) {
    if (queue_head_ == queue_tail_) {
        return false;
    }
    out_event = event_queue_[queue_tail_];
    queue_tail_ = (queue_tail_ + 1) % EVENT_QUEUE_SIZE;
    return true;
}

void Keyboard::set_layout(KeyLayout layout) {
    layout_ = layout;
    text_dirty_ = true;
}

KeyLayout Keyboard::layout() {
    return layout_;
}

void Keyboard::toggle_layout() {
    layout_ = (layout_ == KeyLayout::DE_QWERTZ) ? KeyLayout::US_QWERTY : KeyLayout::DE_QWERTZ;
    text_dirty_ = true;
}

const char* Keyboard::layout_name() {
    return (layout_ == KeyLayout::DE_QWERTZ) ? "DE-QWERTZ" : "US-QWERTY";
}

const char* Keyboard::typed_text() {
    return typed_buf_;
}

size_t Keyboard::typed_length() {
    return typed_len_;
}

void Keyboard::clear_typed_text() {
    typed_len_ = 0;
    typed_buf_[0] = '\0';
    text_dirty_ = true;
}

bool Keyboard::consume_text_dirty() {
    if (!text_dirty_) {
        return false;
    }
    text_dirty_ = false;
    return true;
}

} // namespace ttos::drivers
