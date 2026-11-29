#include "arch/x86_64/idt.hpp"
#include "arch/x86_64/gdt.hpp"
#include "arch/x86_64/io.hpp"
#include "drivers/serial.hpp"
#include "proc/internal.hpp"
#include "syscall/syscall.hpp"
#include "ttos/abi/syscall.h"

extern "C" {
[[noreturn]] void arch_halt();
void idt_load(const ttos::arch::IdtDescriptor* idtr);
extern const uint64_t isr_stub_table[48];
void isr_stub_128();
}

static_assert(sizeof(ttos::arch::InterruptFrame) == 176, "InterruptFrame must be 176 bytes (spec 4.2)");
static_assert(ttos::arch::Idt::SYSCALL_VECTOR == TTOS_SYSCALL_VECTOR, "syscall vector mismatch");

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
    // int 0x80: DPL 3 interrupt gate (IF=0 while the syscall runs, spec 4.2)
    set_gate(SYSCALL_VECTOR, reinterpret_cast<uint64_t>(&isr_stub_128), 0, 0xEE);

    remap_pic();

    descriptor_.size = static_cast<uint16_t>(sizeof(entries_) - 1);
    descriptor_.offset = reinterpret_cast<uint64_t>(&entries_[0]);
    idt_load(&descriptor_);
}

void Idt::register_irq_handler(uint8_t irq, IrqHandlerFn handler) {
    // Spec rev 6 §4.2: install the handler and unmask the line in the PIC.
    // IRQs >= 16 do not exist on the legacy PIC pair and are ignored.
    if (irq >= 16) {
        return;
    }
    uint64_t rflags;
    asm volatile("pushfq; pop %0; cli" : "=r"(rflags) :: "memory");

    irq_handlers[irq] = handler;
    if (irq >= 8) {
        const uint8_t slave = inb(PIC2_DATA);
        outb(PIC2_DATA, static_cast<uint8_t>(slave & ~(1U << (irq - 8U))));
        // Keep the cascade line (master IRQ 2) open for every slave IRQ.
        const uint8_t master = inb(PIC1_DATA);
        outb(PIC1_DATA, static_cast<uint8_t>(master & ~(1U << 2U)));
    } else {
        const uint8_t master = inb(PIC1_DATA);
        outb(PIC1_DATA, static_cast<uint8_t>(master & ~(1U << irq)));
    }

    if (rflags & (1ULL << 9)) {
        asm volatile("sti" ::: "memory");
    }
}

void Idt::enable_interrupts() {
    asm volatile("sti" ::: "memory");
}

void Idt::disable_interrupts() {
    asm volatile("cli" ::: "memory");
}

namespace {

// Exit code of a ring-3 process killed by CPU exception `vector` (spec 10.4).
int64_t fault_exit_code(uint64_t vector) {
    switch (vector) {
        case 0:  return -8;    // #DE
        case 6:  return -4;    // #UD
        case 16: return -8;    // #MF (x87 floating-point error)
        case 19: return -8;    // #XM (SIMD floating-point exception)
        case 7:  return -11;   // #NM must never happen (CR0.TS stays 0, E12.6)
        default: return -11;   // #PF, #GP, #SS and everything else
    }
}

[[noreturn]] void kernel_panic(const InterruptFrame* frame) {
    const uint64_t cr2 = read_cr2();
    Serial::printf("[TTOS][PANIC] TTOS_PANIC vec=%lu rip=0x%016lx err=0x%lx cr2=0x%016lx (%s)\n",
                   frame->vector, frame->rip, frame->error_code, cr2,
                   EXCEPTION_NAMES[frame->vector & 31U]);
    Serial::printf("  RAX=0x%016lx RBX=0x%016lx RCX=0x%016lx RDX=0x%016lx\n",
                   frame->rax, frame->rbx, frame->rcx, frame->rdx);
    Serial::printf("  RSI=0x%016lx RDI=0x%016lx RBP=0x%016lx RSP=0x%016lx\n",
                   frame->rsi, frame->rdi, frame->rbp, frame->rsp);
    Serial::printf("  R8 =0x%016lx R9 =0x%016lx R10=0x%016lx R11=0x%016lx\n",
                   frame->r8, frame->r9, frame->r10, frame->r11);
    Serial::printf("  R12=0x%016lx R13=0x%016lx R14=0x%016lx R15=0x%016lx\n",
                   frame->r12, frame->r13, frame->r14, frame->r15);
    Serial::printf("  CS=0x%04lx SS=0x%04lx RFLAGS=0x%016lx pid=%lu\n",
                   frame->cs, frame->ss, frame->rflags,
                   static_cast<uint64_t>(ttos::proc::current_pid()));
    arch_halt();
}

InterruptFrame* handle_exception(InterruptFrame* frame) {
    namespace pd = ttos::proc::detail;
    const bool from_user = (frame->cs & 3U) == 3U;
    // #DF and #MC are aborts: never attributable to a process.
    // #NM (vector 7) from ring 0 is a kernel bug (the kernel is FPU-free, E12)
    // and panics through the !from_user branch below.
    const bool abort = frame->vector == 8 || frame->vector == 18;
    pd::Task* task = pd::ready() ? pd::current() : nullptr;

    if (!from_user || abort || !task || task->pid == ttos::proc::KERNEL_PID) {
        kernel_panic(frame);
    }

    const uint64_t addr = (frame->vector == 14) ? read_cr2() : 0;
    Serial::printf("[TTOS][WARN] TTOS_PROC_FAULT pid=%lu vec=%lu rip=0x%lx addr=0x%lx\n",
                   static_cast<uint64_t>(task->pid), frame->vector, frame->rip, addr);
    pd::terminate(task, fault_exit_code(frame->vector), pd::ExitKind::FAULT);
    return pd::schedule(frame, -1);
}

InterruptFrame* handle_irq(InterruptFrame* frame) {
    const uint8_t irq = static_cast<uint8_t>(frame->vector - Idt::IRQ_BASE);
    if (is_spurious_irq(irq)) {
        return frame;
    }
    // A registered handler runs first; an IRQ without handler is only acknowledged.
    if (irq_handlers[irq]) {
        irq_handlers[irq](frame);
    }
    pic_send_eoi(irq);   // IRQ >= 8: slave and master, else master only
    return ttos::proc::detail::schedule(frame, irq);
}

InterruptFrame* handle_syscall(InterruptFrame* frame) {
    namespace pd = ttos::proc::detail;
    if ((frame->cs & 3U) != 3U || !pd::ready() || pd::current()->pid == ttos::proc::KERNEL_PID) {
        // int 0x80 is only valid from ring 3 user tasks.
        frame->rax = static_cast<uint64_t>(static_cast<int64_t>(TTOS_ERR_NOSYS));
        return frame;
    }
    ttos::sys::dispatch(frame);
    return pd::schedule(frame, -1);
}

} // namespace

} // namespace ttos::arch

extern "C" ttos::arch::InterruptFrame* isr_dispatch(ttos::arch::InterruptFrame* frame) {
    using ttos::arch::Idt;
    if (frame->vector < 32) {
        return ttos::arch::handle_exception(frame);
    }
    if (frame->vector >= Idt::IRQ_BASE && frame->vector < static_cast<uint64_t>(Idt::IRQ_BASE) + 16U) {
        return ttos::arch::handle_irq(frame);
    }
    if (frame->vector == Idt::SYSCALL_VECTOR) {
        return ttos::arch::handle_syscall(frame);
    }
    return frame;
}
