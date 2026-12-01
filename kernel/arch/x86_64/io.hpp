#pragma once

#include <stdint.h>

// User-access windows for SMAP (spec rev 7 §4.3 E15, §4.5), boot.asm.
// begin sets RFLAGS.AC, end clears it (pushfq/popfq, no stac/clac, so they
// also work on CPUs without SMAP). Only kernel/syscall/usercopy.cpp opens
// windows, with IF = 0 and nothing but copy loops inside.
extern "C" void arch_user_access_begin(void);
extern "C" void arch_user_access_end(void);

namespace ttos::arch {

inline void outb(uint16_t port, uint8_t val) {
    asm volatile("outb %0, %1" : : "a"(val), "Nd"(port) : "memory");
}

inline uint8_t inb(uint16_t port) {
    uint8_t ret;
    asm volatile("inb %1, %0" : "=a"(ret) : "Nd"(port) : "memory");
    return ret;
}

inline void outw(uint16_t port, uint16_t val) {
    asm volatile("outw %0, %1" : : "a"(val), "Nd"(port) : "memory");
}

inline uint16_t inw(uint16_t port) {
    uint16_t ret;
    asm volatile("inw %1, %0" : "=a"(ret) : "Nd"(port) : "memory");
    return ret;
}

inline void outl(uint16_t port, uint32_t val) {
    asm volatile("outl %0, %1" : : "a"(val), "Nd"(port) : "memory");
}

inline uint32_t inl(uint16_t port) {
    uint32_t ret;
    asm volatile("inl %1, %0" : "=a"(ret) : "Nd"(port) : "memory");
    return ret;
}

inline void io_wait() {
    outb(0x80, 0);
}

} // namespace ttos::arch
