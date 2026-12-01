#pragma once

#include <stdarg.h>
#include <stdint.h>

namespace ttos::drivers {

/**
 * @brief UART 16550 driver: COM1 (0x3F8, polled, send only) for kernel debug
 *        logging and COM2 (0x2F8, IRQ 3, interrupt-driven RX/TX rings) for the
 *        AI host bridge (spec rev 6 §5.9). The COM2 byte path is exposed to
 *        Rust through the Section B functions c_com2_* (serial.cpp).
 */
class Serial {
public:
    static constexpr uint16_t COM1_PORT = 0x3F8;
    static constexpr uint16_t COM2_PORT = 0x2F8;
    static constexpr uint8_t  COM2_IRQ  = 3;
    static constexpr uint32_t COM2_RING_SIZE = 4096;   // power of two

    // COM2 (spec rev 6 §5.9): detects the UART (scratch register + LSR),
    // programs 115200 8N1 with FIFO, installs the IRQ 3 handler and enables
    // the receive interrupt. Logs "TTOS_COM2_OK" or "TTOS_COM2_NONE".
    static bool init_com2();
    static bool com2_present();
    // Bytes taken from / queued into the COM2 rings (c_com2_read/c_com2_write).
    static uint64_t com2_read(uint8_t* buf, uint64_t cap);
    static uint64_t com2_write(const uint8_t* buf, uint64_t len);
    // RX bytes dropped because the RX ring was full.
    static uint64_t com2_rx_dropped();
    // Zero-trace shutdown (spec rev 7 §5.1, §5.12 step 8, IF = 0): disables
    // the COM2 interrupts and zero-fills both rings and their indices.
    static void wipe_com2();

    static bool init();
    static bool is_ready();

    static void putc(char c);
    static void puts(const char* str);
    static void vprintf(const char* fmt, va_list args);
    static void printf(const char* fmt, ...);

    static void info(const char* fmt, ...);
    static void ok(const char* fmt, ...);
    static void warn(const char* fmt, ...);
    static void error(const char* fmt, ...);

private:
    static bool ready_;
    static void print_uint(uint64_t val, uint32_t base, bool uppercase, int width, char pad);
    static void print_int(int64_t val, int width, char pad);
};

} // namespace ttos::drivers
