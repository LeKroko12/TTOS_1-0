#include "drivers/keyboard.hpp"
#include "arch/x86_64/io.hpp"
#include "gui/cursor.hpp"

namespace ttos::drivers {

using namespace ttos::arch;

KeyLayout Keyboard::layout_ = KeyLayout::DE_QWERTZ;
bool Keyboard::left_shift_ = false;
bool Keyboard::right_shift_ = false;
bool Keyboard::ctrl_ = false;
bool Keyboard::alt_ = false;
bool Keyboard::caps_lock_ = false;
bool Keyboard::extended_prefix_ = false;

KeyEvent Keyboard::event_queue_[Keyboard::EVENT_QUEUE_SIZE]{};
volatile size_t Keyboard::queue_head_ = 0;
volatile size_t Keyboard::queue_tail_ = 0;

char Keyboard::typed_buf_[Keyboard::TEXT_BUF_MAX + 1]{};
size_t Keyboard::typed_len_ = 0;
volatile bool Keyboard::text_dirty_ = false;

namespace {

constexpr uint16_t PS2_DATA_PORT   = 0x60;
constexpr uint16_t PS2_STATUS_PORT = 0x64;

// US QWERTY Scancode Set 1 tables (0x00..0x3A)
constexpr char US_LOWER[128] = {
    0,    0,   '1', '2', '3', '4', '5', '6', '7', '8', '9', '0', '-', '=',  0,   '\t',
    'q', 'w',  'e', 'r', 't', 'y', 'u', 'i', 'o', 'p', '[', ']', '\n', 0,  'a', 's',
    'd', 'f',  'g', 'h', 'j', 'k', 'l', ';', '\'', '`', 0,  '\\','z', 'x', 'c', 'v',
    'b', 'n',  'm', ',', '.', '/', 0,   '*', 0,   ' ', 0
};

constexpr char US_UPPER[128] = {
    0,    0,   '!', '@', '#', '$', '%', '^', '&', '*', '(', ')', '_', '+',  0,   '\t',
    'Q', 'W',  'E', 'R', 'T', 'Y', 'U', 'I', 'O', 'P', '{', '}', '\n', 0,  'A', 'S',
    'D', 'F',  'G', 'H', 'J', 'K', 'L', ':', '"', '~', 0,   '|', 'Z', 'X', 'C', 'V',
    'B', 'N',  'M', '<', '>', '?', 0,   '*', 0,   ' ', 0
};

// DE QWERTZ Scancode Set 1 tables (ASCII-safe mappings for 8x16 font)
constexpr char DE_LOWER[128] = {
    0,    0,   '1', '2', '3', '4', '5', '6', '7', '8', '9', '0', '-', '\'', 0,   '\t',
    'q', 'w',  'e', 'r', 't', 'z', 'u', 'i', 'o', 'p', '[', '+', '\n', 0,  'a', 's',
    'd', 'f',  'g', 'h', 'j', 'k', 'l', ';', '[', '^', 0,   '#', 'y', 'x', 'c', 'v',
    'b', 'n',  'm', ',', '.', '-', 0,   '*', 0,   ' ', 0
};

constexpr char DE_UPPER[128] = {
    0,    0,   '!', '"', '#', '$', '%', '&', '/', '(', ')', '=', '?', '`',  0,   '\t',
    'Q', 'W',  'E', 'R', 'T', 'Z', 'U', 'I', 'O', 'P', '{', '*', '\n', 0,  'A', 'S',
    'D', 'F',  'G', 'H', 'J', 'K', 'L', ':', '{', '~', 0,   '\'','Y', 'X', 'C', 'V',
    'B', 'N',  'M', ';', ':', '_', 0,   '*', 0,   ' ', 0
};

inline bool is_alpha(char ch) {
    return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z');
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
    ctrl_ = false;
    alt_ = false;
    caps_lock_ = false;
    extended_prefix_ = false;
    queue_head_ = 0;
    queue_tail_ = 0;
    typed_len_ = 0;
    typed_buf_[0] = '\0';
    text_dirty_ = false;

    Idt::register_irq_handler(1, &Keyboard::on_irq1);
}

char Keyboard::translate_scancode(uint8_t code, bool shift_active) {
    if (code >= 128) {
        return 0;
    }
    const char* lower = (layout_ == KeyLayout::DE_QWERTZ) ? DE_LOWER : US_LOWER;
    const char* upper = (layout_ == KeyLayout::DE_QWERTZ) ? DE_UPPER : US_UPPER;

    char base = lower[code];
    if (base == 0) {
        return 0;
    }

    if (is_alpha(base)) {
        bool upper_case = shift_active ^ caps_lock_;
        return upper_case ? upper[code] : lower[code];
    }
    return shift_active ? upper[code] : lower[code];
}

void Keyboard::push_event(const KeyEvent& ev) {
    size_t next_head = (queue_head_ + 1) % EVENT_QUEUE_SIZE;
    if (next_head != queue_tail_) {
        event_queue_[queue_head_] = ev;
        queue_head_ = next_head;
    }
}

void Keyboard::handle_scancode(uint8_t scancode) {
    if (scancode == 0xE0) {
        extended_prefix_ = true;
        return;
    }

    bool released = (scancode & 0x80U) != 0;
    uint8_t code = scancode & 0x7FU;

    if (extended_prefix_) {
        extended_prefix_ = false;
        if (code == 0x1D) ctrl_ = !released;
        if (code == 0x38) alt_  = !released;
        return;
    }

    // Modifier keys
    if (code == 0x2A) { left_shift_ = !released; return; }
    if (code == 0x36) { right_shift_ = !released; return; }
    if (code == 0x1D) { ctrl_ = !released; return; }
    if (code == 0x38) { alt_ = !released; return; }
    if (code == 0x3A) {
        if (!released) caps_lock_ = !caps_lock_;
        return;
    }

    bool shift = left_shift_ || right_shift_;
    KeySpecial special = KeySpecial::NONE;
    char ch = 0;

    if (code == 0x01) {
        special = KeySpecial::ESCAPE;
    } else if (code == 0x0E) {
        special = KeySpecial::BACKSPACE;
    } else if (code == 0x0F) {
        special = KeySpecial::TAB;
        ch = ' ';
    } else if (code == 0x1C) {
        special = KeySpecial::ENTER;
        ch = '\n';
    } else if (code == 0x3B) {
        special = KeySpecial::F1;
    } else if (code == 0x3C) {
        special = KeySpecial::F2;
    } else {
        ch = translate_scancode(code, shift);
    }

    if (!released) {
        if (special == KeySpecial::F1) {
            toggle_layout();
        } else if (special == KeySpecial::ESCAPE) {
            clear_typed_text();
        } else if (special == KeySpecial::BACKSPACE) {
            if (typed_len_ > 0) {
                --typed_len_;
                typed_buf_[typed_len_] = '\0';
                text_dirty_ = true;
            }
        } else if (special == KeySpecial::TAB) {
            for (int t = 0; t < 2 && typed_len_ < TEXT_BUF_MAX; ++t) {
                typed_buf_[typed_len_++] = ' ';
            }
            typed_buf_[typed_len_] = '\0';
            text_dirty_ = true;
        } else if (special == KeySpecial::ENTER) {
            if (typed_len_ < TEXT_BUF_MAX) {
                typed_buf_[typed_len_++] = ' ';
                typed_buf_[typed_len_] = '\0';
                text_dirty_ = true;
            }
        } else if (ch >= 0x20 && ch <= 0x7E) {
            if (typed_len_ < TEXT_BUF_MAX) {
                typed_buf_[typed_len_++] = ch;
                typed_buf_[typed_len_] = '\0';
                text_dirty_ = true;
            }
        }
    }

    push_event(KeyEvent{
        .ch       = ch,
        .scancode = code,
        .pressed  = !released,
        .shift    = shift,
        .ctrl     = ctrl_,
        .alt      = alt_,
        .special  = special,
    });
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
