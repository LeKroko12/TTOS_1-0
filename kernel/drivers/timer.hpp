#pragma once

#include <stdint.h>
#include "arch/x86_64/idt.hpp"

namespace ttos::drivers {

/**
 * @brief Programmable Interval Timer (PIT Channel 0) running at 1000 Hz (1 ms ticks).
 */
class Timer {
public:
    static constexpr uint32_t FREQUENCY_HZ = 1000U;

    static void init(uint32_t freq_hz = FREQUENCY_HZ);
    static uint64_t ticks();
    static uint64_t uptime_ms();
    static uint64_t uptime_seconds();

    static bool consume_frame_tick();
    static void sleep_ms(uint64_t ms);

private:
    static void on_irq0(ttos::arch::InterruptFrame* frame);

    static volatile uint64_t ticks_;
    static uint64_t last_frame_tick_;
    static uint32_t frequency_hz_;
};

} // namespace ttos::drivers
