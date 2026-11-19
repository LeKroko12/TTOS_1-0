#pragma once

#include <stdint.h>

namespace ttos::arch {

struct [[gnu::packed]] InterruptFrame {
    uint64_t r15;
    uint64_t r14;
    uint64_t r13;
    uint64_t r12;
    uint64_t r11;
    uint64_t r10;
    uint64_t r9;
    uint64_t r8;
    uint64_t rbp;
    uint64_t rdi;
    uint64_t rsi;
    uint64_t rdx;
    uint64_t rcx;
    uint64_t rbx;
    uint64_t rax;
    uint64_t vector;
    uint64_t error_code;
    uint64_t rip;
    uint64_t cs;
    uint64_t rflags;
    uint64_t rsp;
    uint64_t ss;
};

struct [[gnu::packed]] IdtEntry {
    uint16_t offset_low;
    uint16_t selector;
    uint8_t  ist;
    uint8_t  type_attr;
    uint16_t offset_mid;
    uint32_t offset_high;
    uint32_t zero;
};

struct [[gnu::packed]] IdtDescriptor {
    uint16_t size;
    uint64_t offset;
};

using IrqHandlerFn = void (*)(InterruptFrame* frame);

class Idt {
public:
    static constexpr int ENTRY_COUNT = 256;
    static constexpr int STUB_COUNT  = 48;
    static constexpr uint8_t IRQ_BASE = 32;
    static constexpr uint8_t SYSCALL_VECTOR = 0x80;   // == TTOS_SYSCALL_VECTOR

    static void init();
    static void register_irq_handler(uint8_t irq, IrqHandlerFn handler);
    static void enable_interrupts();
    static void disable_interrupts();

private:
    static void set_gate(uint8_t vector, uint64_t handler, uint8_t ist, uint8_t type_attr);
    static void remap_pic();

    static IdtEntry entries_[ENTRY_COUNT];
    static IdtDescriptor descriptor_;
};

} // namespace ttos::arch

// C++ entry of isr_common_stub (spec 4.2). Returns the frame to resume: either
// `frame` itself or the saved frame of another task (frame swap).
extern "C" ttos::arch::InterruptFrame* isr_dispatch(ttos::arch::InterruptFrame* frame);
