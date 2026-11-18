#include "gui/cursor.hpp"
#include "arch/x86_64/io.hpp"
#include "drivers/framebuffer.hpp"
#include "drivers/keyboard.hpp"

namespace ttos::gui {

using namespace ttos::arch;
using ttos::drivers::Framebuffer;
using ttos::drivers::Keyboard;

int Cursor::x_ = 0;
int Cursor::y_ = 0;
volatile int Cursor::pending_dx_ = 0;
volatile int Cursor::pending_dy_ = 0;
volatile uint8_t Cursor::buttons_ = 0;
volatile bool Cursor::state_changed_ = false;
bool Cursor::visible_ = false;
bool Cursor::ps2_ready_ = false;
uint8_t Cursor::packet_[3] = {0, 0, 0};
int Cursor::packet_cycle_ = 0;
uint32_t Cursor::save_under_[Cursor::WIDTH * Cursor::HEIGHT] = {};

namespace {

constexpr uint16_t PS2_DATA_PORT   = 0x60;
constexpr uint16_t PS2_STATUS_PORT = 0x64;
constexpr uint16_t PS2_CMD_PORT    = 0x64;

// 24x24 macOS-style arrow cursor sprite with anti-aliased edges and drop shadow.
// Legend:
//   'W' = White outline (0xFFFFFFFF)
//   'w' = Anti-aliased outer white edge (0xB8FFFFFF)
//   'B' = Dark anthracite fill (0xFF1D1D1F)
//   'g' = Anti-aliased interior edge (0xFF545458)
//   'S' = Drop shadow core (0x58000000)
//   's' = Drop shadow feather (0x28000000)
//   '.' = Transparent
const char* const CURSOR_SPRITE[Cursor::HEIGHT] = {
    "Ww......................",
    "WWw.....................",
    "WBWw....................",
    "WBgWws..................",
    "WBBgWws.................",
    "WBBBgWws................",
    "WBBBBgWws...............",
    "WBBBBBgWws..............",
    "WBBBBBBgWws.............",
    "WBBBBBBBgWws............",
    "WBBBBBBBBgWws...........",
    "WBBBBBBBBBgWws..........",
    "WBBBBBBBBBBgWSs.........",
    "WBBBBBBWWWWWWWS.........",
    "WBBBgBWSssssss..........",
    "WBBWswBWs...............",
    "WBWs.wBBWs..............",
    "WWs...WBBWs.............",
    "Ws....wBBWws............",
    ".......WBBWs............",
    ".......wWWWs............",
    "........SSSs............",
    ".........sss............",
    "........................",
};

inline uint32_t decode_sprite_pixel(char ch) {
    switch (ch) {
        case 'W': return 0xFFFFFFFFU;
        case 'w': return 0xB8FFFFFFU;
        case 'B': return 0xFF1D1D1FU;
        case 'g': return 0xFF545458U;
        case 'S': return 0x58000000U;
        case 's': return 0x28000000U;
        default:  return 0x00000000U;
    }
}

inline int clamp_coord(int val, int min_v, int max_v) {
    if (val < min_v) return min_v;
    if (val > max_v) return max_v;
    return val;
}

bool ps2_wait_write() {
    for (uint32_t i = 0; i < 100000U; ++i) {
        if ((inb(PS2_STATUS_PORT) & 0x02U) == 0) {
            return true;
        }
    }
    return false;
}

bool ps2_wait_read() {
    for (uint32_t i = 0; i < 100000U; ++i) {
        if ((inb(PS2_STATUS_PORT) & 0x01U) != 0) {
            return true;
        }
    }
    return false;
}

void ps2_flush_output() {
    for (int i = 0; i < 32; ++i) {
        if ((inb(PS2_STATUS_PORT) & 0x01U) == 0) {
            break;
        }
        (void)inb(PS2_DATA_PORT);
    }
}

bool ps2_mouse_write(uint8_t cmd) {
    if (!ps2_wait_write()) return false;
    outb(PS2_CMD_PORT, 0xD4);
    if (!ps2_wait_write()) return false;
    outb(PS2_DATA_PORT, cmd);
    if (!ps2_wait_read()) return false;
    uint8_t ack = inb(PS2_DATA_PORT);
    return ack == 0xFA;
}

} // namespace

void Cursor::init_ps2_mouse() {
    ps2_flush_output();

    // Enable auxiliary PS/2 port
    if (!ps2_wait_write()) {
        ps2_ready_ = false;
        return;
    }
    outb(PS2_CMD_PORT, 0xA8);

    // Read controller configuration byte, enable keyboard & mouse clocks + IRQ1 & IRQ12
    if (ps2_wait_write()) {
        outb(PS2_CMD_PORT, 0x20);
        if (ps2_wait_read()) {
            uint8_t config = inb(PS2_DATA_PORT);
            config |= 0x03U;                       // Enable IRQ1 (bit 0) and IRQ12 (bit 1)
            config &= static_cast<uint8_t>(~0x30U); // Clear bits 4 & 5 (enable kbd & mouse clocks)
            if (ps2_wait_write()) {
                outb(PS2_CMD_PORT, 0x60);
                if (ps2_wait_write()) {
                    outb(PS2_DATA_PORT, config);
                }
            }
        }
    }

    // Set default mouse parameters & enable streaming
    bool ok_defaults = ps2_mouse_write(0xF6);
    bool ok_stream = ps2_mouse_write(0xF4);
    ps2_flush_output();

    packet_cycle_ = 0;
    pending_dx_ = 0;
    pending_dy_ = 0;
    ps2_ready_ = ok_defaults || ok_stream;

    Idt::register_irq_handler(12, &Cursor::on_irq12);
}

void Cursor::on_irq12(InterruptFrame*) {
    for (int i = 0; i < 8; ++i) {
        uint8_t status = inb(PS2_STATUS_PORT);
        if ((status & 0x01U) == 0) {
            break;
        }
        uint8_t data = inb(PS2_DATA_PORT);
        if ((status & 0x20U) != 0) {
            handle_mouse_byte(data);
        } else {
            Keyboard::handle_scancode(data);
        }
    }
}

void Cursor::handle_mouse_byte(uint8_t data) {
    if (packet_cycle_ == 0) {
        if ((data & 0x08U) == 0) {
            return;
        }
        packet_[0] = data;
        packet_cycle_ = 1;
    } else if (packet_cycle_ == 1) {
        packet_[1] = data;
        packet_cycle_ = 2;
    } else {
        packet_[2] = data;
        packet_cycle_ = 0;

        if ((packet_[0] & 0xC0U) != 0) {
            return;
        }

        uint8_t new_btns = packet_[0] & 0x07U;
        if (new_btns != buttons_) {
            buttons_ = new_btns;
            state_changed_ = true;
        }

        int dx = static_cast<int>(packet_[1]) - ((packet_[0] & 0x10U) ? 256 : 0);
        int dy = static_cast<int>(packet_[2]) - ((packet_[0] & 0x20U) ? 256 : 0);
        if (dx != 0 || dy != 0) {
            pending_dx_ = pending_dx_ + dx;
            pending_dy_ = pending_dy_ - dy; // Screen Y grows downward
            state_changed_ = true;
        }
    }
}

void Cursor::save_background(int px, int py) {
    for (int dy = 0; dy < HEIGHT; ++dy) {
        for (int dx = 0; dx < WIDTH; ++dx) {
            save_under_[dy * WIDTH + dx] = Framebuffer::get_pixel(px + dx, py + dy);
        }
    }
}

void Cursor::restore_background() {
    if (!visible_) {
        return;
    }
    for (int dy = 0; dy < HEIGHT; ++dy) {
        for (int dx = 0; dx < WIDTH; ++dx) {
            Framebuffer::put_pixel(x_ + dx, y_ + dy, save_under_[dy * WIDTH + dx]);
        }
    }
}

void Cursor::draw_sprite() {
    for (int dy = 0; dy < HEIGHT; ++dy) {
        const char* row = CURSOR_SPRITE[dy];
        for (int dx = 0; dx < WIDTH; ++dx) {
            uint32_t color = decode_sprite_pixel(row[dx]);
            if ((color >> 24) > 0) {
                Framebuffer::blend_pixel(x_ + dx, y_ + dy, color);
            }
        }
    }
}

void Cursor::init(int start_x, int start_y) {
    int max_x = Framebuffer::width() > 0 ? Framebuffer::width() - 1 : 0;
    int max_y = Framebuffer::height() > 0 ? Framebuffer::height() - 1 : 0;

    x_ = clamp_coord(start_x, 0, max_x);
    y_ = clamp_coord(start_y, 0, max_y);
    buttons_ = 0;
    visible_ = true;

    init_ps2_mouse();

    save_background(x_, y_);
    draw_sprite();
    Framebuffer::present_rect(x_, y_, WIDTH, HEIGHT);
}

void Cursor::move_to(int new_x, int new_y) {
    if (!Framebuffer::is_ready()) {
        return;
    }

    int max_x = Framebuffer::width() > 0 ? Framebuffer::width() - 1 : 0;
    int max_y = Framebuffer::height() > 0 ? Framebuffer::height() - 1 : 0;

    int clamped_x = clamp_coord(new_x, 0, max_x);
    int clamped_y = clamp_coord(new_y, 0, max_y);

    if (clamped_x == x_ && clamped_y == y_ && visible_) {
        return;
    }

    int old_x = x_;
    int old_y = y_;

    restore_background();
    x_ = clamped_x;
    y_ = clamped_y;
    visible_ = true;
    save_background(x_, y_);
    draw_sprite();

    // Update bounding union atomically if overlapping, else update old and new rects
    int min_x = (old_x < x_) ? old_x : x_;
    int min_y = (old_y < y_) ? old_y : y_;
    int max_rx = ((old_x > x_) ? old_x : x_) + WIDTH;
    int max_by = ((old_y > y_) ? old_y : y_) + HEIGHT;

    if ((max_rx - min_x) <= WIDTH * 2 && (max_by - min_y) <= HEIGHT * 2) {
        Framebuffer::present_rect(min_x, min_y, max_rx - min_x, max_by - min_y);
    } else {
        Framebuffer::present_rect(old_x, old_y, WIDTH, HEIGHT);
        Framebuffer::present_rect(x_, y_, WIDTH, HEIGHT);
    }
}

void Cursor::hide() {
    if (!visible_) {
        return;
    }
    restore_background();
    visible_ = false;
}

void Cursor::show() {
    if (visible_ || !Framebuffer::is_ready()) {
        return;
    }
    save_background(x_, y_);
    draw_sprite();
    visible_ = true;
}

void Cursor::poll_and_update() {
    uint64_t rflags = 0;
    asm volatile("pushfq; pop %0; cli" : "=r"(rflags) :: "memory");

    for (int iter = 0; iter < 48; ++iter) {
        uint8_t status = inb(PS2_STATUS_PORT);
        if ((status & 0x01U) == 0) {
            break;
        }

        uint8_t data = inb(PS2_DATA_PORT);
        if ((status & 0x20U) != 0) {
            handle_mouse_byte(data);
        } else {
            Keyboard::handle_scancode(data);
        }
    }

    int dx = pending_dx_;
    int dy = pending_dy_;
    pending_dx_ = 0;
    pending_dy_ = 0;

    if (rflags & (1ULL << 9)) {
        asm volatile("sti" ::: "memory");
    }

    if (dx != 0 || dy != 0) {
        move_to(x_ + dx, y_ + dy);
    }
}

int Cursor::x() { return x_; }
int Cursor::y() { return y_; }
uint8_t Cursor::buttons() { return buttons_; }

bool Cursor::consume_state_changed() {
    if (!state_changed_) {
        return false;
    }
    state_changed_ = false;
    return true;
}

} // namespace ttos::gui
