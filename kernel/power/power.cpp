#include "power/power.hpp"

#include "drivers/acpi.hpp"
#include "drivers/ata.hpp"
#include "drivers/nic.hpp"
#include "drivers/serial.hpp"
#include "arch/x86_64/io.hpp"
#include "fs/sbdb.hpp"
#include "fs/vfs.hpp"
#include "gui/wm.hpp"
#include "mm/heap.hpp"
#include "mm/pmm.hpp"
#include "proc/proc.hpp"
#include "ttos/abi/kernel_rust.h"

/*
 * TTOS 1.0 - Power management: zero-trace shutdown, ACPI S5 power-off and
 * reset (spec rev 7 §4.3 E14, §5.12, §9.10). Everything runs in pid 0 inside
 * poll(); IRQ handlers, syscalls and apps only record a request or a flag.
 */

namespace ttos::power {

namespace {

using ttos::drivers::Acpi;
using ttos::drivers::Ata;
using ttos::drivers::Nic;
using ttos::drivers::Serial;

constexpr uint32_t POWEROFF_WAIT_US = 200000;   // 200 ms in ~1 us io_wait steps
constexpr uint32_t RESET_WAIT_US    = 100000;   // 100 ms

volatile bool    g_pending = false;
volatile uint8_t g_action = 0;
volatile uint8_t g_reason = 0;

void io_delay_us(uint32_t us) {
    for (uint32_t i = 0; i < us; ++i) {
        ttos::arch::io_wait();
    }
}

inline void cpu_cli() {
    asm volatile("cli" ::: "memory");
}

[[noreturn]] void halt_forever() {
    for (;;) {
        asm volatile("cli; hlt" ::: "memory");
    }
}

const char* reason_name(uint8_t r) {
    switch (static_cast<Reason>(r)) {
        case Reason::BUTTON:   return "button";
        case Reason::SELFTEST: return "selftest";
        default:               return "user";
    }
}

[[noreturn]] void power_off() {
    if (Acpi::available()) {
        Serial::ok("TTOS_POWEROFF method=acpi slp_typ=%u", static_cast<unsigned>(Acpi::slp_typ_a()));
        Acpi::enter_s5();
        io_delay_us(POWEROFF_WAIT_US);
    }
    // Still running: QEMU/Bochs specific soft-off ports.
    Serial::warn("TTOS_POWEROFF method=fallback");
    ttos::arch::outw(0x604, 0x2000);
    ttos::arch::outw(0xB004, 0x2000);
    io_delay_us(POWEROFF_WAIT_US);
    Serial::error("TTOS_POWEROFF_FAIL");
    halt_forever();
}

[[noreturn]] void reset_machine() {
    if (Acpi::reset_supported()) {
        Serial::info("TTOS_REBOOT method=acpi");
        Acpi::reset();
        io_delay_us(RESET_WAIT_US);
    }
    Serial::info("TTOS_REBOOT method=cf9");
    ttos::arch::outb(0xCF9, 0x06);
    io_delay_us(RESET_WAIT_US);

    Serial::info("TTOS_REBOOT method=kbc");
    ttos::arch::outb(0x64, 0xFE);
    io_delay_us(RESET_WAIT_US);

    Serial::info("TTOS_REBOOT method=triple");
    struct [[gnu::packed]] {
        uint16_t limit;
        uint64_t base;
    } null_idt = {0, 0};
    asm volatile("lidt %0\n\tint3" : : "m"(null_idt) : "memory");
    halt_forever();
}

// The binding shutdown sequence (spec rev 7 §5.12, steps 1-11). pid 0 only.
[[noreturn]] void execute(Action action, Reason reason) {
    const bool reboot = action == Action::REBOOT;
    const bool stealth = Ata::is_write_blocked();

    // 1. Log
    Serial::ok("TTOS_SHUTDOWN action=%s reason=%s mode=%s",
               reboot ? "reboot" : "poweroff",
               reason_name(static_cast<uint8_t>(reason)),
               stealth ? "stealth" : "normal");

    // 2. Shutdown screen, built-in apps, clipboard, TTOS_WM_PERF
    ttos::gui::Wm::shutdown_begin(reboot);

    // 3. End every user process
    ttos::proc::shutdown_all();

    // 4. Network off
    ttnet_set_killswitch(true, 0);
    Nic::shutdown();

    // 5. Policy DB (only if TTFS is unlocked, the DB was loaded and changed;
    //    flush_if_dirty checks exactly that, the large `now` skips its
    //    1000 ms rate limit), then lock the volume and the vault.
    if (ttos::fs::Vfs::is_unlocked()) {
        ttos::fs::Sbdb::flush_if_dirty(~0ULL);
    }
    ttos::fs::Vfs::lock();

    // 6. No interrupts, no scheduler from here on (E14).
    cpu_cli();

    // 7. Last Rust call (R16)
    ttos_rust_wipe();

    // 8. RAM disk, free heap blocks, free frames, COM2 rings
    Ata::wipe();
    const size_t heap_free = ttos::mm::Heap::wipe_free();
    const uint64_t free_frames = ttos::mm::Pmm::wipe_free();
    Serial::wipe_com2();

    // 9. Back buffer and framebuffer black
    ttos::gui::Wm::shutdown_final();

    // 10. Log
    Serial::ok("TTOS_ZERO_TRACE ok free_frames=%lu heap_free=%lu ramdisk=%u",
               static_cast<unsigned long>(free_frames),
               static_cast<unsigned long>(heap_free),
               stealth ? 1U : 0U);

    // 11. Power-off or reset
    if (reboot) {
        reset_machine();
    }
    power_off();
}

} // namespace

void request(Action action, Reason reason) {
    if (action != Action::POWEROFF && action != Action::REBOOT) {
        return;
    }
    if (g_pending) {
        return;   // the first request wins
    }
    g_action = static_cast<uint8_t>(action);
    g_reason = static_cast<uint8_t>(reason);
    asm volatile("" ::: "memory");
    g_pending = true;
}

bool pending() {
    return g_pending;
}

void poll() {
    if (Acpi::take_button_event()) {
        request(Action::POWEROFF, Reason::BUTTON);
    }
    if (!g_pending) {
        return;
    }
    execute(static_cast<Action>(g_action), static_cast<Reason>(g_reason));
}

bool acpi_available() {
    return Acpi::available();
}

} // namespace ttos::power
