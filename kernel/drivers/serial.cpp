#include "drivers/serial.hpp"
#include "arch/x86_64/idt.hpp"
#include "arch/x86_64/io.hpp"
#include "ttos/abi/kernel_rust.h"

namespace ttos::drivers {

using namespace ttos::arch;

bool Serial::ready_ = false;

namespace {

// ---- COM2 state (spec rev 6 §5.9) --------------------------------------------
// Two single-producer/single-consumer rings with free-running 32-bit indices.
//   RX: producer = IRQ handler (writes g_rx_head), consumer = com2_read (g_rx_tail)
//   TX: producer = com2_write (writes g_tx_head), consumer = IRQ handler (g_tx_tail)
constexpr uint32_t RING_MASK = Serial::COM2_RING_SIZE - 1U;
static_assert((Serial::COM2_RING_SIZE & RING_MASK) == 0, "ring size must be a power of two");

constexpr uint16_t UART_DATA = 0;   // RBR / THR (DLAB = 0), divisor low (DLAB = 1)
constexpr uint16_t UART_IER  = 1;   // divisor high when DLAB = 1
constexpr uint16_t UART_IIR  = 2;   // read: IIR, write: FCR
constexpr uint16_t UART_LCR  = 3;
constexpr uint16_t UART_MCR  = 4;
constexpr uint16_t UART_LSR  = 5;
constexpr uint16_t UART_MSR  = 6;
constexpr uint16_t UART_SCR  = 7;

constexpr uint8_t IER_RDA    = 0x01;  // received data available
constexpr uint8_t IER_THRE   = 0x02;  // transmitter holding register empty
constexpr uint8_t LSR_DR     = 0x01;
constexpr uint8_t LSR_THRE   = 0x20;
constexpr uint8_t IIR_NO_INT = 0x01;
constexpr uint32_t TX_BURST     = 16; // 16550 FIFO depth
constexpr uint32_t IRQ_LOOP_MAX = 64;

uint8_t g_com2_rx[Serial::COM2_RING_SIZE];
uint8_t g_com2_tx[Serial::COM2_RING_SIZE];
volatile uint32_t g_rx_head = 0;
volatile uint32_t g_rx_tail = 0;
volatile uint32_t g_tx_head = 0;
volatile uint32_t g_tx_tail = 0;
volatile uint64_t g_rx_dropped = 0;
bool g_com2_present = false;

inline void compiler_barrier() {
    asm volatile("" ::: "memory");
}

inline uint8_t com2_in(uint16_t reg) {
    return inb(static_cast<uint16_t>(Serial::COM2_PORT + reg));
}

inline void com2_out(uint16_t reg, uint8_t val) {
    outb(static_cast<uint16_t>(Serial::COM2_PORT + reg), val);
}

// Moves every received byte into the RX ring; drops (and counts) on overflow.
void com2_drain_rx() {
    for (uint32_t n = 0; n < Serial::COM2_RING_SIZE; ++n) {
        if ((com2_in(UART_LSR) & LSR_DR) == 0) {
            return;
        }
        const uint8_t byte = com2_in(UART_DATA);
        const uint32_t head = g_rx_head;
        if (head - g_rx_tail >= Serial::COM2_RING_SIZE) {
            g_rx_dropped = g_rx_dropped + 1;
            continue;
        }
        g_com2_rx[head & RING_MASK] = byte;
        compiler_barrier();
        g_rx_head = head + 1U;
    }
}

// Sends up to 16 bytes from the TX ring when the THR is empty. With an empty
// ring the THRE interrupt is switched off again.
void com2_pump_tx() {
    if ((com2_in(UART_LSR) & LSR_THRE) == 0) {
        return;
    }
    uint32_t tail = g_tx_tail;
    uint32_t sent = 0;
    while (sent < TX_BURST && tail != g_tx_head) {
        com2_out(UART_DATA, g_com2_tx[tail & RING_MASK]);
        ++tail;
        ++sent;
    }
    compiler_barrier();
    g_tx_tail = tail;
    if (tail == g_tx_head) {
        com2_out(UART_IER, IER_RDA);
    }
}

// IRQ 3 handler: interrupt context, IF = 0 (spec rev 6 E10). Only touches
// the UART and the two rings.
void com2_irq(InterruptFrame* frame) {
    (void)frame;
    for (uint32_t i = 0; i < IRQ_LOOP_MAX; ++i) {
        const uint8_t iir = com2_in(UART_IIR);
        if ((iir & IIR_NO_INT) != 0) {
            break;
        }
        switch ((iir >> 1) & 0x07U) {
            case 0x03:          // receiver line status
                (void)com2_in(UART_LSR);
                break;
            case 0x02:          // received data available
            case 0x06:          // character timeout (FIFO)
                com2_drain_rx();
                break;
            case 0x01:          // THR empty
                com2_pump_tx();
                break;
            default:            // modem status
                (void)com2_in(UART_MSR);
                break;
        }
    }
    // Defensive: never leave received bytes or a ready transmitter behind.
    com2_drain_rx();
    if (g_tx_tail != g_tx_head) {
        com2_pump_tx();
    }
}

} // namespace

bool Serial::init_com2() {
    g_com2_present = false;
    g_rx_head = 0;
    g_rx_tail = 0;
    g_tx_head = 0;
    g_tx_tail = 0;
    g_rx_dropped = 0;

    // Detection: scratch register round trip and a plausible LSR.
    com2_out(UART_SCR, 0xA5);
    const bool scr1 = com2_in(UART_SCR) == 0xA5;
    com2_out(UART_SCR, 0x5A);
    const bool scr2 = com2_in(UART_SCR) == 0x5A;
    const bool lsr_ok = com2_in(UART_LSR) != 0xFF;
    if (!scr1 || !scr2 || !lsr_ok) {
        warn("TTOS_COM2_NONE");
        return false;
    }

    com2_out(UART_IER, 0x00);   // interrupts off while programming
    com2_out(UART_LCR, 0x80);   // DLAB on
    com2_out(UART_DATA, 0x01);  // divisor 1 = 115200 baud
    com2_out(UART_IER, 0x00);
    com2_out(UART_LCR, 0x03);   // 8N1, DLAB off
    com2_out(UART_IIR, 0xC7);   // FCR: FIFO on, clear both, 14-byte trigger
    com2_out(UART_MCR, 0x0B);   // DTR, RTS, OUT2 (IRQ gate)

    // Flush stale state before the IRQ line is opened.
    for (uint32_t i = 0; i < 64 && (com2_in(UART_LSR) & LSR_DR) != 0; ++i) {
        (void)com2_in(UART_DATA);
    }
    (void)com2_in(UART_IIR);
    (void)com2_in(UART_MSR);

    g_com2_present = true;
    Idt::register_irq_handler(COM2_IRQ, com2_irq);
    com2_out(UART_IER, IER_RDA);
    ok("TTOS_COM2_OK port=0x2f8 irq=%u", static_cast<unsigned>(COM2_IRQ));
    return true;
}

bool Serial::com2_present() {
    return g_com2_present;
}

uint64_t Serial::com2_read(uint8_t* buf, uint64_t cap) {
    if (!g_com2_present || !buf || cap == 0) {
        return 0;
    }
    uint32_t tail = g_rx_tail;
    const uint32_t head = g_rx_head;
    compiler_barrier();
    uint64_t n = 0;
    while (n < cap && tail != head) {
        buf[n++] = g_com2_rx[tail & RING_MASK];
        ++tail;
    }
    compiler_barrier();
    g_rx_tail = tail;
    return n;
}

uint64_t Serial::com2_write(const uint8_t* buf, uint64_t len) {
    if (!g_com2_present || !buf || len == 0) {
        return 0;
    }
    uint32_t head = g_tx_head;
    const uint32_t tail = g_tx_tail;
    const uint64_t space = COM2_RING_SIZE - (head - tail);
    const uint64_t n = len < space ? len : space;
    for (uint64_t i = 0; i < n; ++i) {
        g_com2_tx[head & RING_MASK] = buf[i];
        ++head;
    }
    compiler_barrier();
    g_tx_head = head;

    if (n > 0) {
        // The only cli outside IRQ handlers (spec rev 6 §5.9): re-arm THRE and
        // restore the previous RFLAGS afterwards (never enables IF by itself).
        // One asm block, so the compiler cannot touch the stack between
        // pushfq and popfq.
        const uint8_t ier = IER_RDA | IER_THRE;
        const uint16_t port = static_cast<uint16_t>(COM2_PORT + UART_IER);
        asm volatile("pushfq\n\tcli\n\toutb %0, %1\n\tpopfq"
                     :
                     : "a"(ier), "d"(port)
                     : "memory", "cc");
    }
    return n;
}

uint64_t Serial::com2_rx_dropped() {
    return g_rx_dropped;
}

void Serial::wipe_com2() {
    if (g_com2_present) {
        com2_out(UART_IER, 0x00);   // no further RX/TX interrupts
    }
    volatile uint8_t* rx = g_com2_rx;
    volatile uint8_t* tx = g_com2_tx;
    for (uint32_t i = 0; i < COM2_RING_SIZE; ++i) {
        rx[i] = 0;
        tx[i] = 0;
    }
    g_rx_head = 0;
    g_rx_tail = 0;
    g_tx_head = 0;
    g_tx_tail = 0;
    compiler_barrier();
}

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

// ---- Section B: COM2 UART (spec rev 6 §5.9, abi/kernel_rust.h) -----------------

extern "C" bool c_com2_present(void) {
    return ttos::drivers::Serial::com2_present();
}

extern "C" size_t c_com2_read(uint8_t* buf, size_t cap) {
    return static_cast<size_t>(ttos::drivers::Serial::com2_read(buf, static_cast<uint64_t>(cap)));
}

extern "C" size_t c_com2_write(const uint8_t* buf, size_t len) {
    return static_cast<size_t>(ttos::drivers::Serial::com2_write(buf, static_cast<uint64_t>(len)));
}
