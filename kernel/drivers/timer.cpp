#include "drivers/timer.hpp"
#include "arch/x86_64/io.hpp"

namespace ttos::drivers {

using namespace ttos::arch;

volatile uint64_t Timer::ticks_ = 0;
uint64_t Timer::last_frame_tick_ = 0;
uint32_t Timer::frequency_hz_ = Timer::FREQUENCY_HZ;

namespace {

constexpr uint16_t PIT_CH0_DATA = 0x40;
constexpr uint16_t PIT_CMD_PORT = 0x43;
constexpr uint32_t PIT_BASE_HZ  = 1193182U;

} // namespace

void Timer::on_irq0(InterruptFrame*) {
    ticks_ = ticks_ + 1ULL;
}

void Timer::init(uint32_t freq_hz) {
    if (freq_hz == 0) {
        freq_hz = FREQUENCY_HZ;
    }
    frequency_hz_ = freq_hz;
    ticks_ = 0;
    last_frame_tick_ = 0;

    uint32_t divisor = PIT_BASE_HZ / freq_hz;
    if (divisor < 1) divisor = 1;
    if (divisor > 65535) divisor = 65535;

    outb(PIT_CMD_PORT, 0x36); // Channel 0, lobyte/hibyte, mode 3 square wave
    outb(PIT_CH0_DATA, static_cast<uint8_t>(divisor & 0xFFU));
    outb(PIT_CH0_DATA, static_cast<uint8_t>((divisor >> 8) & 0xFFU));

    Idt::register_irq_handler(0, &Timer::on_irq0);
}

uint64_t Timer::ticks() {
    return ticks_;
}

uint64_t Timer::uptime_ms() {
    if (frequency_hz_ == 1000U) {
        return ticks_;
    }
    return (ticks_ * 1000ULL) / frequency_hz_;
}

uint64_t Timer::uptime_seconds() {
    return uptime_ms() / 1000ULL;
}

bool Timer::consume_frame_tick() {
    uint64_t now = uptime_ms();
    if (now - last_frame_tick_ >= 16ULL) {
        last_frame_tick_ = now;
        return true;
    }
    return false;
}

void Timer::sleep_ms(uint64_t ms) {
    uint64_t target = uptime_ms() + ms;
    while (uptime_ms() < target) {
        asm volatile("hlt");
    }
}

} // namespace ttos::drivers
