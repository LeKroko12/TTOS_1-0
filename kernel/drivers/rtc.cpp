#include "drivers/rtc.hpp"
#include "arch/x86_64/io.hpp"

/*
 * TTOS 1.0 - CMOS real time clock (spec §5.7)
 *
 * Reads are made consistent by waiting for the end of an update cycle
 * (status A bit 7) and reading all registers twice until two consecutive
 * snapshots match. BCD and 12-hour encodings (status B) are converted.
 * Called from pid 0 only (top bar, shell); never from IRQ context.
 */

namespace ttos::drivers {

namespace {

using ttos::arch::inb;
using ttos::arch::outb;

constexpr uint16_t CMOS_ADDR = 0x70;
constexpr uint16_t CMOS_DATA = 0x71;

constexpr uint8_t REG_SECONDS  = 0x00;
constexpr uint8_t REG_MINUTES  = 0x02;
constexpr uint8_t REG_HOURS    = 0x04;
constexpr uint8_t REG_WEEKDAY  = 0x06;
constexpr uint8_t REG_DAY      = 0x07;
constexpr uint8_t REG_MONTH    = 0x08;
constexpr uint8_t REG_YEAR     = 0x09;
constexpr uint8_t REG_STATUS_A = 0x0A;
constexpr uint8_t REG_STATUS_B = 0x0B;
constexpr uint8_t REG_STATUS_D = 0x0D;
constexpr uint8_t REG_CENTURY  = 0x32;   // ACPI FADT default; QEMU provides it

constexpr uint8_t STATUS_A_UIP    = 0x80;
constexpr uint8_t STATUS_B_24H    = 0x02;
constexpr uint8_t STATUS_B_BINARY = 0x04;
constexpr uint8_t STATUS_D_VRT    = 0x80;
constexpr uint8_t HOUR_PM_BIT     = 0x80;

constexpr uint32_t UIP_SPIN_LIMIT = 100000U;  // an update cycle lasts < 2 ms
constexpr int      MAX_ATTEMPTS   = 8;

bool g_ready = false;

struct RawTime {
    uint8_t second;
    uint8_t minute;
    uint8_t hour;
    uint8_t weekday;
    uint8_t day;
    uint8_t month;
    uint8_t year;
    uint8_t century;
};

uint8_t cmos_read(uint8_t reg) {
    // Bit 7 of the index port stays clear: NMIs remain enabled. No IRQ
    // handler touches the CMOS, so the index/data pair cannot be torn.
    outb(CMOS_ADDR, reg);
    ttos::arch::io_wait();
    return inb(CMOS_DATA);
}

bool wait_update_done() {
    for (uint32_t i = 0; i < UIP_SPIN_LIMIT; ++i) {
        if ((cmos_read(REG_STATUS_A) & STATUS_A_UIP) == 0) {
            return true;
        }
    }
    return false;
}

void read_raw(RawTime& t) {
    t.second  = cmos_read(REG_SECONDS);
    t.minute  = cmos_read(REG_MINUTES);
    t.hour    = cmos_read(REG_HOURS);
    t.weekday = cmos_read(REG_WEEKDAY);
    t.day     = cmos_read(REG_DAY);
    t.month   = cmos_read(REG_MONTH);
    t.year    = cmos_read(REG_YEAR);
    t.century = cmos_read(REG_CENTURY);
}

bool same(const RawTime& a, const RawTime& b) {
    return a.second == b.second && a.minute == b.minute && a.hour == b.hour &&
           a.weekday == b.weekday && a.day == b.day && a.month == b.month &&
           a.year == b.year && a.century == b.century;
}

inline uint8_t bcd_to_bin(uint8_t v) {
    return static_cast<uint8_t>((v & 0x0FU) + ((v >> 4) * 10U));
}

inline bool valid_bcd(uint8_t v) {
    return (v & 0x0FU) <= 9U && (v >> 4) <= 9U;
}

// Day of week (0 = Sunday) via Sakamoto's algorithm.
uint8_t weekday_of(uint16_t y, uint8_t m, uint8_t d) {
    static constexpr uint8_t OFFSETS[12] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4};
    if (m < 3) {
        --y;
    }
    const uint32_t v = static_cast<uint32_t>(y) + y / 4U - y / 100U + y / 400U +
                       OFFSETS[m - 1] + d;
    return static_cast<uint8_t>(v % 7U);
}

uint8_t days_in_month(uint16_t year, uint8_t month) {
    static constexpr uint8_t DAYS[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (month == 2) {
        const bool leap = (year % 4U == 0 && year % 100U != 0) || year % 400U == 0;
        return leap ? 29 : 28;
    }
    return DAYS[month - 1];
}

} // namespace

bool Rtc::init() {
    g_ready = false;

    // A missing CMOS reads back 0xFF from every register.
    const uint8_t status_b = cmos_read(REG_STATUS_B);
    const uint8_t status_d = cmos_read(REG_STATUS_D);
    if (status_b == 0xFF && status_d == 0xFF) {
        return false;
    }
    if ((status_d & STATUS_D_VRT) == 0) {
        return false;   // RTC battery / RAM contents invalid
    }
    if (!wait_update_done()) {
        return false;   // update-in-progress never clears: no ticking clock
    }

    g_ready = true;
    DateTime probe{};
    if (!now(&probe)) {
        g_ready = false;
        return false;
    }
    return true;
}

bool Rtc::now(DateTime* out) {
    if (!out || !g_ready) {
        return false;
    }

    RawTime a{};
    RawTime b{};
    bool stable = false;
    for (int attempt = 0; attempt < MAX_ATTEMPTS && !stable; ++attempt) {
        if (!wait_update_done()) {
            return false;
        }
        read_raw(a);
        if (!wait_update_done()) {
            return false;
        }
        read_raw(b);
        stable = same(a, b);
    }
    if (!stable) {
        return false;
    }

    const uint8_t status_b = cmos_read(REG_STATUS_B);
    const bool binary = (status_b & STATUS_B_BINARY) != 0;
    const bool mode_24h = (status_b & STATUS_B_24H) != 0;

    const bool pm = (b.hour & HOUR_PM_BIT) != 0;
    uint8_t hour_raw = static_cast<uint8_t>(b.hour & ~HOUR_PM_BIT);
    uint8_t second = b.second;
    uint8_t minute = b.minute;
    uint8_t day = b.day;
    uint8_t month = b.month;
    uint8_t year = b.year;
    uint8_t century = b.century;

    if (!binary) {
        if (!valid_bcd(second) || !valid_bcd(minute) || !valid_bcd(hour_raw) ||
            !valid_bcd(day) || !valid_bcd(month) || !valid_bcd(year)) {
            return false;
        }
        second = bcd_to_bin(second);
        minute = bcd_to_bin(minute);
        hour_raw = bcd_to_bin(hour_raw);
        day = bcd_to_bin(day);
        month = bcd_to_bin(month);
        year = bcd_to_bin(year);
        century = valid_bcd(century) ? bcd_to_bin(century) : 0;
    }

    uint8_t hour = hour_raw;
    if (!mode_24h) {
        // 12-hour clock: 12 AM -> 0, 1..11 PM -> 13..23, 12 PM -> 12.
        if (hour_raw == 0 || hour_raw > 12) {
            return false;
        }
        hour = static_cast<uint8_t>(hour_raw % 12U);
        if (pm) {
            hour = static_cast<uint8_t>(hour + 12U);
        }
    }

    uint16_t full_year = 0;
    if (century >= 19 && century <= 99) {
        full_year = static_cast<uint16_t>(century * 100U + year);
    } else {
        // No century register: the RTC covers 2000..2099.
        full_year = static_cast<uint16_t>(2000U + year);
    }

    if (second > 59 || minute > 59 || hour > 23 || month < 1 || month > 12 || day < 1 ||
        year > 99 || day > days_in_month(full_year, month)) {
        return false;
    }

    out->year = full_year;
    out->month = month;
    out->day = day;
    out->hour = hour;
    out->minute = minute;
    out->second = second;
    // The CMOS weekday register is not maintained by every firmware, so the
    // weekday is derived from the (validated) date.
    out->weekday = weekday_of(full_year, month, day);
    return true;
}

} // namespace ttos::drivers
