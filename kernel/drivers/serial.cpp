#include "drivers/serial.hpp"
#include "arch/x86_64/io.hpp"

namespace ttos::drivers {

using namespace ttos::arch;

bool Serial::ready_ = false;

bool Serial::init() {
    outb(COM1_PORT + 1, 0x00); // Disable interrupts
    outb(COM1_PORT + 3, 0x80); // Enable DLAB (set baud rate divisor)
    outb(COM1_PORT + 0, 0x01); // Divisor low byte: 1 (115200 baud)
    outb(COM1_PORT + 1, 0x00); // Divisor high byte: 0
    outb(COM1_PORT + 3, 0x03); // 8 bits, no parity, one stop bit (8N1)
    outb(COM1_PORT + 2, 0xC7); // Enable FIFO, clear queues, 14-byte threshold
    outb(COM1_PORT + 4, 0x0B); // IRQs enabled, RTS/DSR set

    // Loopback test to verify UART hardware presence
    outb(COM1_PORT + 4, 0x1E);
    outb(COM1_PORT + 0, 0xAE);
    bool loopback_ok = (inb(COM1_PORT + 0) == 0xAE);

    // Restore normal operation mode (OUT1/OUT2, RTS, DTR active)
    outb(COM1_PORT + 4, 0x0F);
    ready_ = loopback_ok;
    return ready_;
}

bool Serial::is_ready() {
    return ready_;
}

void Serial::putc(char c) {
    if (!ready_) {
        return;
    }
    if (c == '\n') {
        putc('\r');
    }

    // Bounded wait on Line Status Register THRE bit (bit 5)
    for (uint32_t i = 0; i < 100000; ++i) {
        if ((inb(COM1_PORT + 5) & 0x20U) != 0) {
            break;
        }
    }
    outb(COM1_PORT, static_cast<uint8_t>(c));
}

void Serial::puts(const char* str) {
    if (!str) {
        puts("(null)");
        return;
    }
    while (*str) {
        putc(*str++);
    }
}

void Serial::print_uint(uint64_t val, uint32_t base, bool uppercase, int width, char pad) {
    char buf[32];
    const char* digits = uppercase ? "0123456789ABCDEF" : "0123456789abcdef";
    int idx = 0;

    if (val == 0) {
        buf[idx++] = '0';
    } else {
        while (val > 0 && idx < 31) {
            buf[idx++] = digits[val % base];
            val /= base;
        }
    }

    while (idx < width && idx < 31) {
        buf[idx++] = pad;
    }

    for (int i = idx - 1; i >= 0; --i) {
        putc(buf[i]);
    }
}

void Serial::print_int(int64_t val, int width, char pad) {
    if (val < 0) {
        putc('-');
        uint64_t abs_val = static_cast<uint64_t>(-(val + 1)) + 1ULL;
        print_uint(abs_val, 10, false, width > 0 ? width - 1 : 0, pad);
    } else {
        print_uint(static_cast<uint64_t>(val), 10, false, width, pad);
    }
}

void Serial::vprintf(const char* fmt, va_list args) {
    if (!fmt || !ready_) {
        return;
    }

    while (*fmt) {
        if (*fmt != '%') {
            putc(*fmt++);
            continue;
        }
        ++fmt;

        char pad = ' ';
        if (*fmt == '0') {
            pad = '0';
            ++fmt;
        }

        int width = 0;
        while (*fmt >= '0' && *fmt <= '9') {
            width = width * 10 + (*fmt - '0');
            ++fmt;
        }

        bool is_long = false;
        if (*fmt == 'l') {
            is_long = true;
            ++fmt;
            if (*fmt == 'l') {
                ++fmt;
            }
        }

        switch (*fmt) {
            case '\0':
                return;
            case '%':
                putc('%');
                break;
            case 'c':
                putc(static_cast<char>(va_arg(args, int)));
                break;
            case 's': {
                const char* s = va_arg(args, const char*);
                puts(s);
                break;
            }
            case 'd':
            case 'i': {
                int64_t v = is_long ? va_arg(args, int64_t) : static_cast<int64_t>(va_arg(args, int));
                print_int(v, width, pad);
                break;
            }
            case 'u': {
                uint64_t v = is_long ? va_arg(args, uint64_t) : static_cast<uint64_t>(va_arg(args, unsigned int));
                print_uint(v, 10, false, width, pad);
                break;
            }
            case 'x': {
                uint64_t v = is_long ? va_arg(args, uint64_t) : static_cast<uint64_t>(va_arg(args, unsigned int));
                print_uint(v, 16, false, width, pad);
                break;
            }
            case 'X': {
                uint64_t v = is_long ? va_arg(args, uint64_t) : static_cast<uint64_t>(va_arg(args, unsigned int));
                print_uint(v, 16, true, width, pad);
                break;
            }
            case 'p': {
                uint64_t ptr = reinterpret_cast<uint64_t>(va_arg(args, void*));
                puts("0x");
                print_uint(ptr, 16, false, 16, '0');
                break;
            }
            default:
                putc('%');
                putc(*fmt);
                break;
        }
        ++fmt;
    }
}

void Serial::printf(const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    vprintf(fmt, args);
    va_end(args);
}

void Serial::info(const char* fmt, ...) {
    puts("[TTOS][INFO] ");
    va_list args;
    va_start(args, fmt);
    vprintf(fmt, args);
    va_end(args);
    putc('\n');
}

void Serial::ok(const char* fmt, ...) {
    puts("[TTOS][ OK ] ");
    va_list args;
    va_start(args, fmt);
    vprintf(fmt, args);
    va_end(args);
    putc('\n');
}

void Serial::warn(const char* fmt, ...) {
    puts("[TTOS][WARN] ");
    va_list args;
    va_start(args, fmt);
    vprintf(fmt, args);
    va_end(args);
    putc('\n');
}

void Serial::error(const char* fmt, ...) {
    puts("[TTOS][ERR ] ");
    va_list args;
    va_start(args, fmt);
    vprintf(fmt, args);
    va_end(args);
    putc('\n');
}

} // namespace ttos::drivers
