#include <stddef.h>
#include <stdint.h>

#include "drivers/rtc.hpp"
#include "drivers/serial.hpp"
#include "drivers/timer.hpp"
#include "ttos/abi/kernel_rust.h"

/*
 * TTOS 1.0 - Section B of the C++ <-> Rust contract (abi/kernel_rust.h, spec §8.2).
 * ttos_k_log / ttos_k_uptime_ms / ttos_k_unix_time are called by the Rust
 * crate (klog.rs, sandbox).
 */

namespace {

constexpr size_t RUST_LOG_MAX = 256;

// Days since 1970-01-01 of the proleptic Gregorian date y-m-d
// (H. Hinnant's days_from_civil, same formula as syscall 27).
int64_t days_from_civil(int64_t y, uint32_t m, uint32_t d) {
    y -= (m <= 2) ? 1 : 0;
    const int64_t era = (y >= 0 ? y : y - 399) / 400;
    const uint32_t yoe = static_cast<uint32_t>(y - era * 400);
    const uint32_t mp = (m > 2) ? (m - 3) : (m + 9);
    const uint32_t doy = (153U * mp + 2U) / 5U + d - 1U;
    const uint32_t doe = yoe * 365U + yoe / 4U - yoe / 100U + doy;
    return era * 146097 + static_cast<int64_t>(doe) - 719468;
}

uint32_t days_in_month(uint32_t y, uint32_t m) {
    static constexpr uint8_t DAYS[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    const bool leap = (y % 4U == 0U && y % 100U != 0U) || (y % 400U == 0U);
    if (m == 2 && leap) {
        return 29;
    }
    return DAYS[m - 1];
}

} // namespace

extern "C" void ttos_k_log(const uint8_t* msg_ptr, size_t msg_len) {
    using ttos::drivers::Serial;

    if (!msg_ptr) {
        msg_len = 0;
    }
    if (msg_len > RUST_LOG_MAX) {
        msg_len = RUST_LOG_MAX;
    }

    // One serial line per call: "[TTOS][RUST] <msg>". Non-printable bytes
    // (including embedded line breaks) are replaced so the line stays intact.
    Serial::puts("[TTOS][RUST] ");
    for (size_t i = 0; i < msg_len; ++i) {
        const uint8_t c = msg_ptr[i];
        Serial::putc((c >= 0x20 && c <= 0x7E) ? static_cast<char>(c) : '?');
    }
    Serial::putc('\n');
}

extern "C" uint64_t ttos_k_uptime_ms(void) {
    return ttos::drivers::Timer::uptime_ms();
}

// Wall clock for Rust (spec rev 7 §8.8): local RTC time as seconds since
// 1970-01-01 00:00:00, identical to syscall 27 (TTOS_SYS_TIME); 0 if the RTC
// does not answer or reports an invalid date.
extern "C" uint64_t ttos_k_unix_time(void) {
    ttos::drivers::DateTime dt{};
    if (!ttos::drivers::Rtc::now(&dt)) {
        return 0;
    }
    if (dt.year < 1970 || dt.month < 1 || dt.month > 12 || dt.day < 1 ||
        dt.day > days_in_month(dt.year, dt.month) || dt.hour > 23 || dt.minute > 59 ||
        dt.second > 59) {
        return 0;
    }
    const int64_t days = days_from_civil(dt.year, dt.month, dt.day);
    const int64_t secs = days * 86400 + static_cast<int64_t>(dt.hour) * 3600 +
                         static_cast<int64_t>(dt.minute) * 60 + static_cast<int64_t>(dt.second);
    return secs > 0 ? static_cast<uint64_t>(secs) : 0;
}
