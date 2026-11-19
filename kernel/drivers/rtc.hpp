#pragma once

/*
 * TTOS 1.0 - CMOS real time clock
 *
 * FROZEN INTERFACE (owner of the implementation: kernel_core, kernel/drivers/rtc.cpp).
 * Consumer: wm (top bar clock), shell_ui (`date`, file timestamps in UI).
 * QEMU is started with "-rtc base=localtime", so the value is local time.
 */

#include <stdint.h>

namespace ttos::drivers {

struct DateTime {
    uint16_t year;     // e.g. 2026
    uint8_t  month;    // 1..12
    uint8_t  day;      // 1..31
    uint8_t  hour;     // 0..23
    uint8_t  minute;   // 0..59
    uint8_t  second;   // 0..59
    uint8_t  weekday;  // 0 = Sunday .. 6
};

class Rtc {
public:
    static bool init();                // false if no CMOS RTC responds
    static bool now(DateTime* out);    // consistent read (update-in-progress safe, BCD/12h handled)
};

} // namespace ttos::drivers
