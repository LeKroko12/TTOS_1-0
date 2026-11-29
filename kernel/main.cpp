#include <stddef.h>
#include <stdint.h>

#include "limine.h"
#include "arch/x86_64/gdt.hpp"
#include "arch/x86_64/idt.hpp"
#include "drivers/ata.hpp"
#include "drivers/e1000.hpp"
#include "drivers/pci.hpp"
#include "drivers/serial.hpp"
#include "drivers/framebuffer.hpp"
#include "drivers/timer.hpp"
#include "drivers/keyboard.hpp"
#include "drivers/rtc.hpp"
#include "fs/initrd.hpp"
#include "fs/vfs.hpp"
#include "mm/pmm.hpp"
#include "mm/vmm.hpp"
#include "mm/heap.hpp"
#include "gui/compositor.hpp"
#include "gui/cursor.hpp"
#include "proc/proc.hpp"
#include "ttos/abi/kernel_rust.h"

extern "C" [[noreturn]] void arch_halt();
extern "C" void arch_enable_sse();

// ---------------------------------------------------------------------------
// Limine boot protocol requests (base revision 2, protocol v8, spec §3.1)
// ---------------------------------------------------------------------------

__attribute__((used, section(".requests_start_marker")))
static volatile LIMINE_REQUESTS_START_MARKER

__attribute__((used, section(".requests")))
static volatile LIMINE_BASE_REVISION(2)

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

__attribute__((used, section(".requests")))
static volatile limine_module_request module_request = {
    .id = LIMINE_MODULE_REQUEST,
    .revision = 0,
    .response = nullptr,
    .internal_module_count = 0,
    .internal_modules = nullptr,
};

__attribute__((used, section(".requests_end_marker")))
static volatile LIMINE_REQUESTS_END_MARKER

namespace {

using namespace ttos::arch;
using namespace ttos::drivers;
using namespace ttos::mm;
using namespace ttos::gui;

struct BootOptions {
    bool     stealth;
    bool     selftest;
    bool     net_off;        // "net=off": kill switch engaged from boot
    bool     aitest;         // "aitest=1" (only forwarded with selftest=1)
    uint32_t nettest_port;   // "nettest=<1..65535>", 0 = absent/invalid
};

// Argument string for proc::boot_selftest (spec rev 6 §3.4 step 12):
// "nettest=<port>" and/or "aitest=1", separated by one space.
char g_selftest_args[40];

// Compares the token [tok, tok+len) with a NUL-terminated literal.
bool token_equals(const char* tok, size_t len, const char* lit) {
    size_t i = 0;
    for (; i < len; ++i) {
        if (lit[i] == '\0' || lit[i] != tok[i]) {
            return false;
        }
    }
    return lit[i] == '\0';
}

// Parses "<prefix><decimal>" with a value in 1..65535. Returns 0 otherwise.
uint32_t parse_port_token(const char* tok, size_t len, const char* prefix) {
    size_t plen = 0;
    while (prefix[plen] != '\0') {
        if (plen >= len || tok[plen] != prefix[plen]) {
            return 0;
        }
        ++plen;
    }
    if (plen == len || len - plen > 5) {
        return 0;
    }
    uint32_t value = 0;
    for (size_t i = plen; i < len; ++i) {
        if (tok[i] < '0' || tok[i] > '9') {
            return 0;
        }
        value = value * 10U + static_cast<uint32_t>(tok[i] - '0');
    }
    return (value >= 1U && value <= 65535U) ? value : 0U;
}

// Appends the NUL-terminated `src` to `dst` (capacity `cap`), keeps NUL.
void append_str(char* dst, size_t cap, size_t* pos, const char* src) {
    while (*src != '\0' && *pos + 1 < cap) {
        dst[(*pos)++] = *src++;
    }
    dst[*pos] = '\0';
}

// Builds g_selftest_args from the options; nullptr if no token applies.
const char* build_selftest_args(const BootOptions& opts) {
    size_t pos = 0;
    g_selftest_args[0] = '\0';
    if (opts.nettest_port != 0) {
        char digits[6];
        size_t n = 0;
        uint32_t v = opts.nettest_port;
        do {
            digits[n++] = static_cast<char>('0' + v % 10U);
            v /= 10U;
        } while (v != 0 && n < sizeof(digits) - 1);
        char port_text[6];
        for (size_t i = 0; i < n; ++i) {
            port_text[i] = digits[n - 1 - i];
        }
        port_text[n] = '\0';
        append_str(g_selftest_args, sizeof(g_selftest_args), &pos, "nettest=");
        append_str(g_selftest_args, sizeof(g_selftest_args), &pos, port_text);
    }
    if (opts.aitest) {
        if (pos != 0) {
            append_str(g_selftest_args, sizeof(g_selftest_args), &pos, " ");
        }
        append_str(g_selftest_args, sizeof(g_selftest_args), &pos, "aitest=1");
    }
    return pos != 0 ? g_selftest_args : nullptr;
}

// Kernel command line (spec rev 6 §3.3): space separated tokens,
// "mode=normal|stealth", "selftest=1", "net=off", "nettest=<port>",
// "aitest=1"; unknown or invalid tokens are ignored.
BootOptions parse_cmdline(const char* cmdline) {
    BootOptions opts{false, false, false, false, 0};
    if (!cmdline) {
        return opts;
    }
    size_t pos = 0;
    for (;;) {
        while (cmdline[pos] == ' ' || cmdline[pos] == '\t') {
            ++pos;
        }
        if (cmdline[pos] == '\0') {
            break;
        }
        size_t start = pos;
        while (cmdline[pos] != '\0' && cmdline[pos] != ' ' && cmdline[pos] != '\t') {
            ++pos;
        }
        const char* tok = cmdline + start;
        size_t len = pos - start;
        if (token_equals(tok, len, "mode=stealth")) {
            opts.stealth = true;
        } else if (token_equals(tok, len, "mode=normal")) {
            opts.stealth = false;
        } else if (token_equals(tok, len, "selftest=1")) {
            opts.selftest = true;
        } else if (token_equals(tok, len, "net=off")) {
            opts.net_off = true;
        } else if (token_equals(tok, len, "aitest=1")) {
            opts.aitest = true;
        } else {
            const uint32_t port = parse_port_token(tok, len, "nettest=");
            if (port != 0) {
                opts.nettest_port = port;
            }
        }
    }
    return opts;
}

// True if the NUL-terminated `path` ends with `suffix`.
bool ends_with(const char* path, const char* suffix) {
    if (!path || !suffix) {
        return false;
    }
    size_t plen = 0;
    while (path[plen] != '\0') {
        ++plen;
    }
    size_t slen = 0;
    while (suffix[slen] != '\0') {
        ++slen;
    }
    if (slen > plen) {
        return false;
    }
    for (size_t i = 0; i < slen; ++i) {
        if (path[plen - slen + i] != suffix[i]) {
            return false;
        }
    }
    return true;
}

// First Limine module whose path ends in "initrd.tar" (spec §3.1).
const limine_file* find_initrd_module() {
    const limine_module_response* resp = module_request.response;
    if (!resp || !resp->modules) {
        return nullptr;
    }
    for (uint64_t i = 0; i < resp->module_count; ++i) {
        const limine_file* mod = resp->modules[i];
        if (mod && mod->address && ends_with(mod->path, "initrd.tar")) {
            return mod;
        }
    }
    return nullptr;
}

bool smep_active() {
    uint64_t cr4 = 0;
    asm volatile("mov %%cr4, %0" : "=r"(cr4));
    return (cr4 & (1ULL << 20)) != 0;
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
    // ---- 1. Serial, Limine revision, command line --------------------------
    Serial::init();
    Serial::info("============================================================");
    Serial::info("TTOS 1.0 Kernel Booting (M6: Network & Security)");
    Serial::info("============================================================");

    if (!LIMINE_BASE_REVISION_SUPPORTED) {
        Serial::error("Unsupported Limine base revision!");
        arch_halt();
    }
    Serial::ok("Limine base revision verified.");

    if (bootloader_info_request.response) {
        const char* boot_name = bootloader_info_request.response->name;
        const char* boot_ver = bootloader_info_request.response->version;
        Serial::info("Bootloader: %s %s", boot_name ? boot_name : "Limine", boot_ver ? boot_ver : "");
    }

    const char* cmdline = nullptr;
    if (kernel_file_request.response && kernel_file_request.response->kernel_file) {
        cmdline = kernel_file_request.response->kernel_file->cmdline;
    }
    Serial::info("Kernel cmdline: %s", cmdline ? cmdline : "(none)");
    const BootOptions opts = parse_cmdline(cmdline);
    const bool stealth_mode = opts.stealth;
    Serial::info("Boot Mode: %s%s%s",
                 stealth_mode ? "STEALTH (RAM-Only Privacy)" : "NORMAL (Persistent TTFS)",
                 opts.selftest ? " + selftest" : "",
                 opts.net_off ? " + net=off (kill switch)" : "");

    // ---- 2. Descriptor tables ----------------------------------------------
    Gdt::init();
    Serial::ok("GDT & 64-bit TSS initialized (Ring 0/3 + IST1).");

    Idt::init();
    Serial::ok("IDT & 8259 PIC initialized (incl. syscall gate 0x80).");

    // ---- 3. Memory: PMM, VMM (NX/SMEP), heap --------------------------------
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
    Serial::ok("VMM initialized: PML4=0x%016lx, NX=%s, SMEP=%s",
               Vmm::kernel_pml4(),
               Vmm::nx_enabled() ? "enabled" : "unsupported",
               smep_active() ? "enabled" : "unsupported");

    if (!Heap::init(256)) {
        Serial::error("Kernel Heap initialization failed!");
        arch_halt();
    }
    const bool heap_ok = verify_heap();
    if (heap_ok) {
        Serial::ok("Kernel Heap verified: %lu KiB ready.", Heap::total_bytes() / 1024ULL);
    } else {
        Serial::warn("Kernel Heap verification failed!");
    }

    // Enable x87/SSE (CR0.MP, CR4.OSFXSR/OSXMMEXCPT) for ring 3 (spec §3.4, E12).
    // Kernel code itself stays free of FPU/SSE instructions.
    arch_enable_sse();
    Serial::ok("CPU: x87/SSE enabled for user mode (FXSAVE).");

    // ---- 4. RTC --------------------------------------------------------------
    if (Rtc::init()) {
        DateTime dt{};
        if (Rtc::now(&dt)) {
            Serial::ok("RTC: %04u-%02u-%02u %02u:%02u:%02u",
                       static_cast<unsigned>(dt.year), static_cast<unsigned>(dt.month),
                       static_cast<unsigned>(dt.day), static_cast<unsigned>(dt.hour),
                       static_cast<unsigned>(dt.minute), static_cast<unsigned>(dt.second));
        }
    } else {
        Serial::warn("CMOS RTC not responding; clock falls back to uptime.");
    }

    // ---- 5. Initrd -------------------------------------------------------------
    const limine_file* initrd = find_initrd_module();
    if (initrd) {
        if (!ttos::fs::Initrd::init(initrd->address, initrd->size)) {
            Serial::warn("Initrd module present but could not be parsed; /bin and /share unavailable.");
        }
    } else {
        Serial::warn("TTOS_INITRD_MISSING (continuing without /bin and /share)");
    }

    // ---- 6. Block storage + VFS/TTFS ------------------------------------------
    if (!Ata::init(stealth_mode)) {
        Serial::warn("ATA / RAM block store initialization failed (out of memory).");
    }
    if (ttos::fs::Vfs::init(stealth_mode)) {
        Serial::ok("TTOS_TTFS_OK mode=%s disk=%u unlocked=%u",
                   stealth_mode ? "stealth" : "normal",
                   Ata::disk_present() ? 1U : 0U,
                   ttos::fs::Vfs::is_unlocked() ? 1U : 0U);
    } else {
        Serial::warn("Vfs::init failed: TTFS unavailable (initrd stays readable).");
    }

    // ---- 7. Sandbox --------------------------------------------------------------
    ttsb_init();
    Serial::ok("TTOS_SANDBOX_OK");

    // ---- 7b. Crypto known-answer tests (logs TTOS_CRYPTO_OK / _FAIL itself) ----
    if (!ttcrypto_selftest()) {
        Serial::warn("Crypto self-test failed; continuing (see TTOS_CRYPTO_FAIL).");
    }

    // ---- 8. Framebuffer, timer, input -------------------------------------------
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

    Timer::init(Timer::FREQUENCY_HZ);
    Serial::ok("PIT Timer initialized at %u Hz.", Timer::FREQUENCY_HZ);

    Keyboard::init(KeyLayout::DE_QWERTZ);
    Serial::ok("PS/2 Keyboard initialized (Layout: %s).", Keyboard::layout_name());

    Cursor::init(Framebuffer::width() / 2 + 80, Framebuffer::height() / 2 + 40);
    Serial::ok("PS/2 Mouse & Graphical Cursor initialized.");

    // ---- 8b. PCI, E1000 NIC, network stack (spec rev 6 §5.8) --------------------
    // E1000::init logs TTOS_NET_OK ... or TTOS_NET_NONE (warning, boot continues).
    if (Pci::init()) {
        Serial::info("PCI: %u functions, e1000 found.", Pci::device_count());
    } else {
        Serial::info("PCI: %u functions, no e1000.", Pci::device_count());
    }
    const bool nic_present = E1000::init();
    uint8_t nic_mac[6] = {0, 0, 0, 0, 0, 0};
    if (nic_present) {
        E1000::mac(nic_mac);
    }
    ttnet_init(nic_present, nic_mac, opts.net_off);

    // ---- 8c. COM2 UART + AI host bridge (spec rev 6 §5.9) -----------------------
    const bool com2_present = Serial::init_com2();
    ttai_init(com2_present);

    // ---- 9. Processes / scheduler (logs TTOS_SCHED_OK) ----------------------------
    ttos::proc::init();

    // ---- 10. Window server (logs TTOS_WM_OK) ----------------------------------------
    Compositor::init(stealth_mode, heap_ok);

    // ---- 11. Interrupts on --------------------------------------------------------
    Idt::enable_interrupts();
    Serial::ok("TTOS_BOOT_OK");

    // ---- 12. Optional automated ring-3 selftest -----------------------------------
    if (opts.selftest) {
        ttos::proc::boot_selftest(build_selftest_args(opts));
    }

    // ---- 13. pid 0 main loop (spec §3.5) ------------------------------------------
    for (;;) {
        Cursor::poll_and_update();

        KeyEvent ev{};
        while (Keyboard::poll_event(ev)) {
            Compositor::handle_key_event(ev);
        }

        ttnet_poll();
        ttai_poll();

        Compositor::tick_and_render();
        ttos::proc::idle();
    }
}
