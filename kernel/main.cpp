#include <stddef.h>
#include <stdint.h>

#include "include/limine.h"
#include "arch/x86_64/io.hpp"
#include "arch/x86_64/gdt.hpp"
#include "arch/x86_64/idt.hpp"
#include "drivers/ata.hpp"
#include "drivers/serial.hpp"
#include "drivers/framebuffer.hpp"
#include "drivers/timer.hpp"
#include "drivers/keyboard.hpp"
#include "fs/vfs.hpp"
#include "mm/pmm.hpp"
#include "mm/vmm.hpp"
#include "mm/heap.hpp"
#include "gui/compositor.hpp"
#include "gui/cursor.hpp"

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
    uint8_t byte = static_cast<uint8_t>(val);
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
}

// Limine Boot Protocol Requests
LIMINE_REQUESTS_START_MARKER

LIMINE_BASE_REVISION(2)

__attribute__((used, section(".requests")))
static volatile limine_framebuffer_request framebuffer_request = {
    .id = LIMINE_FRAMEBUFFER_REQUEST,
    .revision = 0,
    .response = nullptr,
};

__attribute__((used, section(".requests")))
static volatile limine_memmap_request memmap_request = {
    .id = LIMINE_MEMMAP_REQUEST,
    .revision = 0,
    .response = nullptr,
};

__attribute__((used, section(".requests")))
static volatile limine_kernel_file_request kernel_file_request = {
    .id = LIMINE_KERNEL_FILE_REQUEST,
    .revision = 0,
    .response = nullptr,
};

__attribute__((used, section(".requests")))
static volatile limine_hhdm_request hhdm_request = {
    .id = LIMINE_HHDM_REQUEST,
    .revision = 0,
    .response = nullptr,
};

__attribute__((used, section(".requests")))
static volatile limine_bootloader_info_request bootloader_info_request = {
    .id = LIMINE_BOOTLOADER_INFO_REQUEST,
    .revision = 0,
    .response = nullptr,
};

LIMINE_REQUESTS_END_MARKER

namespace {

using namespace ttos::arch;
using namespace ttos::drivers;
using namespace ttos::mm;
using namespace ttos::gui;

bool str_contains(const char* haystack, const char* needle) {
    if (!haystack || !needle || !*needle) {
        return false;
    }
    for (size_t i = 0; haystack[i] != '\0'; ++i) {
        size_t j = 0;
        while (needle[j] != '\0' && haystack[i + j] == needle[j]) {
            ++j;
        }
        if (needle[j] == '\0') {
            return true;
        }
    }
    return false;
}

bool verify_heap() {
    auto* raw_buf = static_cast<uint8_t*>(kzalloc(128));
    if (!raw_buf) {
        return false;
    }
    for (int i = 0; i < 128; ++i) {
        if (raw_buf[i] != 0) {
            kfree(raw_buf);
            return false;
        }
        raw_buf[i] = 0xA5;
    }
    kfree(raw_buf);

    uint64_t* cpp_arr = new uint64_t[16];
    if (!cpp_arr) {
        return false;
    }
    for (int i = 0; i < 16; ++i) {
        cpp_arr[i] = 0xCAFEBABE00000000ULL + static_cast<uint64_t>(i);
    }
    delete[] cpp_arr;

    return Heap::alloc_count() == 0 && Heap::used_bytes() == 0;
}

} // namespace

extern "C" void kmain() {
    Serial::init();
    Serial::info("============================================================");
    Serial::info("TTOS 1.0 Kernel Booting (Phase 3: Dock-Desktop Compositor)");
    Serial::info("============================================================");

    if (!LIMINE_BASE_REVISION_SUPPORTED) {
        Serial::error("Unsupported Limine base revision!");
        arch_halt();
    }
    Serial::ok("Limine base revision verified.");

    const char* boot_name = "Limine";
    const char* boot_ver = "";
    if (bootloader_info_request.response) {
        if (bootloader_info_request.response->name) {
            boot_name = bootloader_info_request.response->name;
        }
        if (bootloader_info_request.response->version) {
            boot_ver = bootloader_info_request.response->version;
        }
        Serial::info("Bootloader: %s %s", boot_name, boot_ver);
    }

    bool stealth_mode = false;
    if (kernel_file_request.response && kernel_file_request.response->kernel_file) {
        const char* cmdline = kernel_file_request.response->kernel_file->cmdline;
        Serial::info("Kernel cmdline: %s", cmdline ? cmdline : "(none)");
        if (str_contains(cmdline, "mode=stealth")) {
            stealth_mode = true;
        }
    }
    Serial::info("Boot Mode: %s", stealth_mode ? "STEALTH (RAM-Only Privacy)" : "NORMAL (Persistent TTFS)");

    // Hardware Descriptor Tables
    Gdt::init();
    Serial::ok("GDT & 64-bit TSS initialized (Ring 0/3 + IST1).");

    Idt::init();
    Serial::ok("IDT (48 gates) & 8259 PIC initialized.");

    // Memory Subsystems (PMM, VMM, Heap)
    uint64_t hhdm_offset = hhdm_request.response ? hhdm_request.response->offset : 0;
    if (!Pmm::init(memmap_request.response, hhdm_offset)) {
        Serial::error("PMM initialization failed!");
        arch_halt();
    }
    Serial::ok("PMM initialized: %lu MiB usable, %lu MiB free (HHDM=0x%016lx)",
               Pmm::total_bytes() / (1024ULL * 1024ULL),
               Pmm::free_bytes() / (1024ULL * 1024ULL),
               Pmm::hhdm_offset());

    if (!Vmm::init()) {
        Serial::error("VMM initialization failed!");
        arch_halt();
    }
    Serial::ok("VMM initialized: PML4=0x%016lx, NX-Bit=%s",
               Vmm::kernel_pml4(), Vmm::nx_enabled() ? "enabled" : "unsupported");

    if (!Heap::init(256)) {
        Serial::error("Kernel Heap initialization failed!");
        arch_halt();
    }
    bool heap_ok = verify_heap();
    if (heap_ok) {
        Serial::ok("Kernel Heap verified: %lu KiB ready (kzalloc/kfree + new/delete OK).",
                   Heap::total_bytes() / 1024ULL);
    } else {
        Serial::warn("Kernel Heap verification failed!");
    }

    // Phase 4 Storage & Rust TTFS / VFS Subsystems
    if (!Ata::init(stealth_mode)) {
        Serial::error("ATA / Stealth RAM-Disk initialization failed!");
        arch_halt();
    }
    Serial::ok("Storage ready: %lu KiB block store (ATA_disk=%s, WriteBlock=%s).",
               (Ata::BLOCK_COUNT * Ata::BLOCK_SIZE) / 1024ULL,
               Ata::disk_present() ? "present" : "ram-only",
               Ata::is_write_blocked() ? "ENABLED" : "OFF");

    if (!ttos::fs::Vfs::init(stealth_mode)) {
        Serial::error("Rust TTFS / VFS initialization failed!");
        arch_halt();
    }
    Serial::ok("Rust TTFS (ChaCha20-Poly1305 AEAD) initialized (Unlocked=%s).",
               ttos::fs::Vfs::is_unlocked() ? "YES (Stealth Ephemeral Key)" : "NO (Passphrase Required)");

    if (!framebuffer_request.response || framebuffer_request.response->framebuffer_count == 0) {
        Serial::error("No Limine framebuffer available. Halting.");
        arch_halt();
    }

    limine_framebuffer* hw_fb = framebuffer_request.response->framebuffers[0];
    if (!Framebuffer::init(hw_fb)) {
        Serial::error("Failed to initialize 32-bit Linear Framebuffer.");
        arch_halt();
    }
    Serial::ok("Linear Framebuffer initialized: %dx%d @ %u bpp (pitch=%lu)",
               Framebuffer::width(), Framebuffer::height(),
               Framebuffer::bpp(), Framebuffer::pitch());

    // Timer & PS/2 Input Drivers
    Timer::init(Timer::FREQUENCY_HZ);
    Serial::ok("PIT Timer initialized at %u Hz.", Timer::FREQUENCY_HZ);

    Keyboard::init(KeyLayout::DE_QWERTZ);
    Serial::ok("PS/2 Keyboard initialized (Layout: %s).", Keyboard::layout_name());

    Cursor::init(Framebuffer::width() / 2 + 80, Framebuffer::height() / 2 + 40);
    Serial::ok("PS/2 Mouse & Graphical Cursor initialized.");

    // Phase 3 Desktop Window Compositor
    Compositor::init(stealth_mode, heap_ok);
    Serial::ok("Phase 3 Clean Dock-Desktop Compositor initialized.");

    Idt::enable_interrupts();
    Serial::ok("Interrupts enabled (STI). Entering 60-FPS Compositor Loop.");

    for (;;) {
        Cursor::poll_and_update();

        KeyEvent ev{};
        while (Keyboard::poll_event(ev)) {
            Compositor::handle_key_event(ev);
        }

        Compositor::tick_and_render();
        asm volatile("hlt");
    }
}
