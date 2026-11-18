#pragma once

#include <stdarg.h>
#include <stdint.h>

namespace ttos::drivers {

/**
 * @brief UART 16550 serial console driver on COM1 (0x3F8) for kernel debug logging.
 */
class Serial {
public:
    static constexpr uint16_t COM1_PORT = 0x3F8;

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
