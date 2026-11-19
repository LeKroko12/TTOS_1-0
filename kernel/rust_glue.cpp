#include <stddef.h>
#include <stdint.h>

#include "drivers/serial.hpp"
#include "drivers/timer.hpp"
#include "ttos/abi/kernel_rust.h"

/*
 * TTOS 1.0 - Section B of the C++ <-> Rust contract (abi/kernel_rust.h, spec §8.2).
 * ttos_k_log / ttos_k_uptime_ms are called by the Rust crate (klog.rs).
 */

namespace {

constexpr size_t RUST_LOG_MAX = 256;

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
