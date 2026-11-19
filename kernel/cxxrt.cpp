#include <stddef.h>
#include <stdint.h>

#include "drivers/serial.hpp"

/*
 * TTOS 1.0 - Freestanding C/C++ runtime support for the kernel.
 *
 * - mem* primitives required by clang/rustc code generation
 * - __cxa_pure_virtual (spec §13.1.4)
 *
 * Global constructors/destructors are forbidden (spec §0.4.4); linker.ld
 * enforces empty .init_array/.ctors/.fini_array sections.
 */

extern "C" {

[[noreturn]] void arch_halt();

void* memcpy(void* dst, const void* src, size_t n) {
    auto* d = static_cast<uint8_t*>(dst);
    const auto* s = static_cast<const uint8_t*>(src);
    for (size_t i = 0; i < n; ++i) {
        d[i] = s[i];
    }
    return dst;
}

void* memset(void* dst, int val, size_t n) {
    auto* d = static_cast<uint8_t*>(dst);
    const uint8_t byte = static_cast<uint8_t>(val);
    for (size_t i = 0; i < n; ++i) {
        d[i] = byte;
    }
    return dst;
}

void* memmove(void* dst, const void* src, size_t n) {
    auto* d = static_cast<uint8_t*>(dst);
    const auto* s = static_cast<const uint8_t*>(src);
    if (d < s) {
        for (size_t i = 0; i < n; ++i) {
            d[i] = s[i];
        }
    } else if (d > s) {
        for (size_t i = n; i > 0; --i) {
            d[i - 1] = s[i - 1];
        }
    }
    return dst;
}

int memcmp(const void* a, const void* b, size_t n) {
    const auto* p1 = static_cast<const uint8_t*>(a);
    const auto* p2 = static_cast<const uint8_t*>(b);
    for (size_t i = 0; i < n; ++i) {
        if (p1[i] != p2[i]) {
            return static_cast<int>(p1[i]) - static_cast<int>(p2[i]);
        }
    }
    return 0;
}

int bcmp(const void* a, const void* b, size_t n) {
    return memcmp(a, b, n);
}

// Called if a pure virtual function is invoked through a partially
// constructed/destroyed object. This is always a kernel bug.
[[noreturn]] void __cxa_pure_virtual() {
    asm volatile("cli" ::: "memory");
    ttos::drivers::Serial::puts("TTOS_PANIC pure virtual\n");
    arch_halt();
}

} // extern "C"
