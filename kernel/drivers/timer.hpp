#pragma once

#include <stdint.h>
#include "arch/x86_64/idt.hpp"

namespace ttos::drivers {

/**
 * @brief Programmable Interval Timer (PIT Channel 0) running at 1000 Hz (1 ms ticks)
 *        plus a microsecond clock from the TSC (spec rev 7 §6.11 R-FPS7).
 */
class Timer {
public:
    static constexpr uint32_t FREQUENCY_HZ = 1000U;

    static void init(uint32_t freq_hz = FREQUENCY_HZ);
    static uint64_t ticks();
    static uint64_t uptime_ms();
    static uint64_t uptime_seconds();
    // Microseconds since Timer::init (spec rev 7 §6.11). TSC based: init()
    // calibrates the TSC for 10 ms against PIT channel 2. Without a usable
    // TSC the value is uptime_ms() * 1000. Callable from any context.
    static uint64_t uptime_us();
    // TSC frequency in kHz found by the calibration, 0 = no TSC (fallback).
    static uint64_t tsc_khz();

    static bool consume_frame_tick();
    static void sleep_ms(uint64_t ms);

private:
    static void on_irq0(ttos::arch::InterruptFrame* frame);

    static volatile uint64_t ticks_;
    static uint64_t last_frame_tick_;
    static uint32_t frequency_hz_;
    static uint64_t tsc_base_;
    static uint64_t tsc_khz_;
};

} // namespace ttos::drivers
