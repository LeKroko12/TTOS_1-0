#include "arch/x86_64/idt.hpp"
#include "arch/x86_64/gdt.hpp"
#include "arch/x86_64/io.hpp"
#include "drivers/serial.hpp"

extern "C" {
[[noreturn]] void arch_halt();
void idt_load(const ttos::arch::IdtDescriptor* idtr);
extern const uint64_t isr_stub_table[48];
}

namespace ttos::arch {

using ttos::drivers::Serial;

IdtEntry Idt::entries_[Idt::ENTRY_COUNT]{};
IdtDescriptor Idt::descriptor_{};

namespace {

constexpr uint16_t PIC1_CMD  = 0x20;
constexpr uint16_t PIC1_DATA = 0x21;
constexpr uint16_t PIC2_CMD  = 0xA0;
constexpr uint16_t PIC2_DATA = 0xA1;
constexpr uint8_t  PIC_EOI   = 0x20;

IrqHandlerFn irq_handlers[16]{};

const char* const EXCEPTION_NAMES[32] = {
    "Division Error (#DE)",
    "Debug (#DB)",
    "Non-Maskable Interrupt",
    "Breakpoint (#BP)",
    "Overflow (#OF)",
    "Bound Range Exceeded (#BR)",
    "Invalid Opcode (#UD)",
    "Device Not Available (#NM)",
    "Double Fault (#DF)",
    "Coprocessor Segment Overrun",
    "Invalid TSS (#TS)",
    "Segment Not Present (#NP)",
    "Stack-Segment Fault (#SS)",
    "General Protection Fault (#GP)",
    "Page Fault (#PF)",
    "Reserved (15)",
    "x87 Floating-Point (#MF)",
    "Alignment Check (#AC)",
    "Machine Check (#MC)",
    "SIMD Floating-Point (#XM)",
    "Virtualization (#VE)",
    "Control Protection (#CP)",
    "Reserved (22)",
    "Reserved (23)",
    "Reserved (24)",
    "Reserved (25)",
    "Reserved (26)",
    "Reserved (27)",
    "Hypervisor Injection (#HV)",
    "VMM Communication (#VC)",
    "Security Exception (#SX)",
    "Reserved (31)",
};

inline uint64_t read_cr2() {
    uint64_t cr2;
    asm volatile("mov %%cr2, %0" : "=r"(cr2));
    return cr2;
}

void pic_send_eoi(uint8_t irq) {
    if (irq >= 8) {
        outb(PIC2_CMD, PIC_EOI);
    }
    outb(PIC1_CMD, PIC_EOI);
}

bool is_spurious_irq(uint8_t irq) {
    if (irq == 7) {
        outb(PIC1_CMD, 0x0B);
        return (inb(PIC1_CMD) & 0x80U) == 0;
    }
    if (irq == 15) {
        outb(PIC2_CMD, 0x0B);
        if ((inb(PIC2_CMD) & 0x80U) == 0) {
            outb(PIC1_CMD, PIC_EOI);
            return true;
        }
    }
    return false;
}

} // namespace

void Idt::set_gate(uint8_t vector, uint64_t handler, uint8_t ist, uint8_t type_attr) {
    IdtEntry& gate = entries_[vector];
    gate.offset_low  = static_cast<uint16_t>(handler & 0xFFFFU);
    gate.selector    = Gdt::SEL_KERNEL_CODE;
    gate.ist         = ist & 0x07U;
    gate.type_attr   = type_attr;
    gate.offset_mid  = static_cast<uint16_t>((handler >> 16) & 0xFFFFU);
    gate.offset_high = static_cast<uint32_t>((handler >> 32) & 0xFFFFFFFFU);
    gate.zero        = 0;
}

void Idt::remap_pic() {
    outb(PIC1_CMD, 0x11);
    io_wait();
    outb(PIC2_CMD, 0x11);
    io_wait();

    outb(PIC1_DATA, IRQ_BASE);      // Master IRQs -> 32..39
    io_wait();
    outb(PIC2_DATA, IRQ_BASE + 8);  // Slave IRQs  -> 40..47
    io_wait();

    outb(PIC1_DATA, 0x04);          // Slave on IRQ2
    io_wait();
    outb(PIC2_DATA, 0x02);          // Slave cascade identity
    io_wait();

    outb(PIC1_DATA, 0x01);          // 8086 mode
    io_wait();
    outb(PIC2_DATA, 0x01);
    io_wait();

    // Unmask IRQ0 (Timer), IRQ1 (Keyboard), IRQ2 (Cascade), and IRQ12 (Mouse = Slave IRQ4)
    outb(PIC1_DATA, 0xF8);
    io_wait();
    outb(PIC2_DATA, 0xEF);
    io_wait();
}

void Idt::init() {
    for (int i = 0; i < STUB_COUNT; ++i) {
        uint8_t ist = (i == 8) ? 1 : 0; // Use dedicated IST1 for #DF
        set_gate(static_cast<uint8_t>(i), isr_stub_table[i], ist, 0x8E);
    }

    remap_pic();

    descriptor_.size = static_cast<uint16_t>(sizeof(entries_) - 1);
    descriptor_.offset = reinterpret_cast<uint64_t>(&entries_[0]);
    idt_load(&descriptor_);
}

void Idt::register_irq_handler(uint8_t irq, IrqHandlerFn handler) {
    if (irq < 16) {
        irq_handlers[irq] = handler;
    }
}

void Idt::enable_interrupts() {
    asm volatile("sti" ::: "memory");
}

void Idt::disable_interrupts() {
    asm volatile("cli" ::: "memory");
}

extern "C" void isr_dispatch(InterruptFrame* frame) {
    if (frame->vector < 32) {
        Serial::error("CPU EXCEPTION %lu: %s", frame->vector, EXCEPTION_NAMES[frame->vector]);
        Serial::error("  ERR=0x%016lx  RIP=0x%016lx  CS=0x%04lx  RFLAGS=0x%016lx",
                      frame->error_code, frame->rip, frame->cs, frame->rflags);
        Serial::error("  RSP=0x%016lx  SS=0x%04lx", frame->rsp, frame->ss);
        if (frame->vector == 14) {
            Serial::error("  CR2=0x%016lx", read_cr2());
        }
        arch_halt();
    }

    if (frame->vector >= Idt::IRQ_BASE && frame->vector < Idt::IRQ_BASE + 16) {
        uint8_t irq = static_cast<uint8_t>(frame->vector - Idt::IRQ_BASE);
        if (is_spurious_irq(irq)) {
            return;
        }
        if (irq_handlers[irq]) {
            irq_handlers[irq](frame);
        }
        pic_send_eoi(irq);
    }
}

} // namespace ttos::arch
