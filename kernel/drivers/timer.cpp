#include "drivers/timer.hpp"
#include "arch/x86_64/io.hpp"

namespace ttos::drivers {

using namespace ttos::arch;

volatile uint64_t Timer::ticks_ = 0;
uint64_t Timer::last_frame_tick_ = 0;
uint32_t Timer::frequency_hz_ = Timer::FREQUENCY_HZ;
uint64_t Timer::tsc_base_ = 0;
uint64_t Timer::tsc_khz_ = 0;

namespace {

constexpr uint16_t PIT_CH0_DATA = 0x40;
constexpr uint16_t PIT_CMD_PORT = 0x43;
constexpr uint32_t PIT_BASE_HZ  = 1193182U;

// PIT channel 2 (gate and output through port 0x61) for the TSC calibration.
constexpr uint16_t PIT_CH2_DATA     = 0x42;
constexpr uint16_t PIT_GATE_PORT    = 0x61;
constexpr uint8_t  GATE_CH2_ENABLE  = 0x01;   // bit 0: timer 2 gate
constexpr uint8_t  GATE_SPEAKER     = 0x02;   // bit 1: speaker data (kept off)
constexpr uint8_t  GATE_CH2_OUT     = 0x20;   // bit 5: timer 2 output (read only)
constexpr uint32_t CALIBRATE_MS     = 10;
constexpr uint32_t CALIBRATE_COUNT  = PIT_BASE_HZ / (1000U / CALIBRATE_MS);   // 11931
// Upper bound for the busy wait on OUT2 (the PIT may be absent or broken).
constexpr uint32_t CALIBRATE_SPIN_MAX = 50000000U;

constexpr uint32_t CPUID1_EDX_TSC = (1U << 4);

inline uint64_t rdtsc() {
    uint32_t lo = 0, hi = 0;
    asm volatile("rdtsc" : "=a"(lo), "=d"(hi) :: "memory");
    return (static_cast<uint64_t>(hi) << 32) | lo;
}

inline bool cpu_has_tsc() {
    uint32_t eax = 0, ebx = 0, ecx = 0, edx = 0;
    asm volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0U), "c"(0U));
    if (eax < 1U) {
        return false;
    }
    asm volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(1U), "c"(0U));
    return (edx & CPUID1_EDX_TSC) != 0;
}

// Measures TSC ticks during 10 ms of PIT channel 2 (mode 0, one shot).
// Runs at boot with IF = 0. Returns the TSC frequency in kHz or 0.
uint64_t calibrate_tsc_khz() {
    if (!cpu_has_tsc()) {
        return 0;
    }
    const uint8_t saved = inb(PIT_GATE_PORT);
    // Gate low, speaker off while programming.
    outb(PIT_GATE_PORT, static_cast<uint8_t>(saved & ~(GATE_CH2_ENABLE | GATE_SPEAKER)));
    outb(PIT_CMD_PORT, 0xB0);   // channel 2, lobyte/hibyte, mode 0, binary
    outb(PIT_CH2_DATA, static_cast<uint8_t>(CALIBRATE_COUNT & 0xFFU));
    outb(PIT_CH2_DATA, static_cast<uint8_t>((CALIBRATE_COUNT >> 8) & 0xFFU));

    // Rising gate starts the count; OUT2 goes high when it reaches zero.
    const uint8_t gate_on =
        static_cast<uint8_t>((saved & ~GATE_SPEAKER) | GATE_CH2_ENABLE);
    outb(PIT_GATE_PORT, gate_on);
    const uint64_t t0 = rdtsc();
    bool expired = false;
    for (uint32_t i = 0; i < CALIBRATE_SPIN_MAX; ++i) {
        if ((inb(PIT_GATE_PORT) & GATE_CH2_OUT) != 0) {
            expired = true;
            break;
        }
    }
    const uint64_t t1 = rdtsc();
    outb(PIT_GATE_PORT, static_cast<uint8_t>(saved & ~GATE_SPEAKER));

    if (!expired || t1 <= t0) {
        return 0;
    }
    const uint64_t khz = (t1 - t0) / CALIBRATE_MS;
    // Plausibility: 1 MHz .. 100 GHz.
    if (khz < 1000ULL || khz > 100000000ULL) {
        return 0;
    }
    return khz;
}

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

    // TSC calibration first (PIT channel 2, independent of channel 0).
    tsc_khz_ = calibrate_tsc_khz();
    tsc_base_ = (tsc_khz_ != 0) ? rdtsc() : 0;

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

uint64_t Timer::uptime_us() {
    const uint64_t khz = tsc_khz_;
    if (khz == 0) {
        return uptime_ms() * 1000ULL;
    }
    const uint64_t delta = rdtsc() - tsc_base_;
    // delta / (khz / 1000) without 128-bit division (no compiler-rt).
    return (delta / khz) * 1000ULL + ((delta % khz) * 1000ULL) / khz;
}

uint64_t Timer::tsc_khz() {
    return tsc_khz_;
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
