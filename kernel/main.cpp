#include <stddef.h>
#include <stdint.h>

#include "limine.h"
#include "arch/x86_64/gdt.hpp"
#include "arch/x86_64/idt.hpp"
#include "drivers/acpi.hpp"
#include "drivers/ata.hpp"
#include "drivers/nic.hpp"
#include "drivers/pci.hpp"
#include "drivers/serial.hpp"
#include "drivers/framebuffer.hpp"
#include "drivers/timer.hpp"
#include "drivers/keyboard.hpp"
#include "drivers/rtc.hpp"
#include "fs/initrd.hpp"
#include "fs/sbdb.hpp"
#include "fs/vfs.hpp"
#include "mm/pmm.hpp"
#include "mm/vmm.hpp"
#include "mm/heap.hpp"
#include "gui/compositor.hpp"
#include "gui/cursor.hpp"
#include "power/power.hpp"
#include "proc/proc.hpp"
#include "ttos/abi/kernel_rust.h"

// Build kind (spec rev 7 §2.2, §9.9): build_iso.py passes -DTTOS_RELEASE=0
// (dev) or -DTTOS_RELEASE=1 (release). A release kernel ignores every test
// token and never starts test code.
#ifndef TTOS_RELEASE
#define TTOS_RELEASE 0
#endif

extern "C" [[noreturn]] void arch_halt();
extern "C" void arch_enable_sse();

// ---------------------------------------------------------------------------
// Limine boot protocol requests (base revision 2, protocol v8, spec rev 7 §3.1)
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

__attribute__((used, section(".requests")))
static volatile limine_rsdp_request rsdp_request = {
    .id = LIMINE_RSDP_REQUEST,
    .revision = 0,
    .response = nullptr,
};

__attribute__((used, section(".requests_end_marker")))
static volatile LIMINE_REQUESTS_END_MARKER

namespace {

using namespace ttos::arch;
using namespace ttos::drivers;
using namespace ttos::mm;
using namespace ttos::gui;

constexpr bool RELEASE_BUILD = TTOS_RELEASE != 0;

struct BootOptions {
    bool      stealth;
    bool      net_off;        // "net=off": kill switch engaged from boot
    Nic::Pref nic_pref;       // "nic=e1000|virtio", default AUTO
    bool      ip_present;     // "ip=..." token seen
    bool      ip_valid;       // ... and syntactically valid
    ttnet_ipcfg_t ipcfg;      // parsed "ip=" (mode STATIC, source CMDLINE)
    // Dev-only test tokens (spec rev 7 §3.3), already filtered: in a release
    // kernel all of them stay false/0; nettest/aitest/testunlock/persist/
    // poweroff only count together with selftest=1.
    bool      selftest;
    bool      aitest;         // "aitest=1"
    bool      testunlock;     // "testunlock=1"
    bool      poweroff;       // "poweroff=1"
    uint32_t  nettest_port;   // "nettest=<1..65535>", 0 = absent/invalid
    uint32_t  persist;        // "persist=1|2", 0 = absent/invalid
};

// Dev-only test tokens, in the order of the TTOS_TESTTOKEN warnings.
enum TestToken : uint32_t {
    TT_SELFTEST   = 1U << 0,
    TT_NETTEST    = 1U << 1,
    TT_AITEST     = 1U << 2,
    TT_TESTUNLOCK = 1U << 3,
    TT_PERSIST    = 1U << 4,
    TT_POWEROFF   = 1U << 5,
};

// Argument string for proc::boot_selftest (spec rev 7 §3.4 step 12):
// "nettest=<port>", "aitest=1", "persist=<n>" in this order, one space apart.
char g_selftest_args[48];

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

// True if the token starts with the NUL-terminated `prefix`.
bool token_has_prefix(const char* tok, size_t len, const char* prefix) {
    for (size_t i = 0; prefix[i] != '\0'; ++i) {
        if (i >= len || tok[i] != prefix[i]) {
            return false;
        }
    }
    return true;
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

// Parses 1..3 decimal digits from s[*pos..end) with a value <= max.
bool parse_u8_dec(const char* s, size_t end, size_t* pos, uint32_t max, uint8_t* out) {
    size_t i = *pos;
    uint32_t v = 0;
    size_t digits = 0;
    while (i < end && s[i] >= '0' && s[i] <= '9') {
        if (++digits > 3) {
            return false;
        }
        v = v * 10U + static_cast<uint32_t>(s[i] - '0');
        ++i;
    }
    if (digits == 0 || v > max) {
        return false;
    }
    *out = static_cast<uint8_t>(v);
    *pos = i;
    return true;
}

// "a.b.c.d" at s[*pos..end).
bool parse_ipv4(const char* s, size_t end, size_t* pos, uint8_t out[4]) {
    for (int k = 0; k < 4; ++k) {
        if (k > 0) {
            if (*pos >= end || s[*pos] != '.') {
                return false;
            }
            ++*pos;
        }
        if (!parse_u8_dec(s, end, pos, 255U, &out[k])) {
            return false;
        }
    }
    return true;
}

// "ip=<a.b.c.d>/<p>[,<gw>[,<dns>]]" (spec rev 7 §3.3). Syntax only; the
// semantic checks (prefix 1..30, network/broadcast, gateway in the net, ...)
// are done by ttnet_set_ipcfg (spec rev 7 §8.5).
bool parse_ip_token(const char* tok, size_t len, ttnet_ipcfg_t* cfg) {
    cfg->mode = TTNET_IPCFG_STATIC;
    cfg->prefix_len = 0;
    cfg->persist = 0;
    cfg->source = TTNET_IPCFG_SRC_CMDLINE;
    for (int k = 0; k < 4; ++k) {
        cfg->ip[k] = 0;
        cfg->gateway[k] = 0;
        cfg->dns[k] = 0;
    }
    size_t pos = 3;   // after "ip="
    if (!parse_ipv4(tok, len, &pos, cfg->ip)) {
        return false;
    }
    if (pos >= len || tok[pos] != '/') {
        return false;
    }
    ++pos;
    if (!parse_u8_dec(tok, len, &pos, 32U, &cfg->prefix_len)) {
        return false;
    }
    if (pos < len) {
        if (tok[pos] != ',') {
            return false;
        }
        ++pos;
        if (!parse_ipv4(tok, len, &pos, cfg->gateway)) {
            return false;
        }
        if (pos < len) {
            if (tok[pos] != ',') {
                return false;
            }
            ++pos;
            if (!parse_ipv4(tok, len, &pos, cfg->dns)) {
                return false;
            }
        }
    }
    return pos == len;
}

// Appends the NUL-terminated `src` to `dst` (capacity `cap`), keeps NUL.
void append_str(char* dst, size_t cap, size_t* pos, const char* src) {
    while (*src != '\0' && *pos + 1 < cap) {
        dst[(*pos)++] = *src++;
    }
    dst[*pos] = '\0';
}

// Appends the decimal form of `v`.
void append_u32(char* dst, size_t cap, size_t* pos, uint32_t v) {
    char digits[11];
    size_t n = 0;
    do {
        digits[n++] = static_cast<char>('0' + v % 10U);
        v /= 10U;
    } while (v != 0 && n < sizeof(digits) - 1);
    char text[11];
    for (size_t i = 0; i < n; ++i) {
        text[i] = digits[n - 1 - i];
    }
    text[n] = '\0';
    append_str(dst, cap, pos, text);
}

// Builds g_selftest_args from the options; nullptr if no token applies.
[[maybe_unused]] const char* build_selftest_args(const BootOptions& opts) {
    size_t pos = 0;
    g_selftest_args[0] = '\0';
    if (opts.nettest_port != 0) {
        append_str(g_selftest_args, sizeof(g_selftest_args), &pos, "nettest=");
        append_u32(g_selftest_args, sizeof(g_selftest_args), &pos, opts.nettest_port);
    }
    if (opts.aitest) {
        if (pos != 0) {
            append_str(g_selftest_args, sizeof(g_selftest_args), &pos, " ");
        }
        append_str(g_selftest_args, sizeof(g_selftest_args), &pos, "aitest=1");
    }
    if (opts.persist != 0) {
        if (pos != 0) {
            append_str(g_selftest_args, sizeof(g_selftest_args), &pos, " ");
        }
        append_str(g_selftest_args, sizeof(g_selftest_args), &pos, "persist=");
        append_u32(g_selftest_args, sizeof(g_selftest_args), &pos, opts.persist);
    }
    return pos != 0 ? g_selftest_args : nullptr;
}

// Kernel command line (spec rev 7 §3.3): space separated tokens. Always
// valid: "mode=normal|stealth", "net=off", "ip=...", "nic=e1000|virtio".
// Dev only: "selftest=1" and, with it, "nettest=<port>", "aitest=1",
// "testunlock=1", "persist=1|2", "poweroff=1". Unknown or invalid tokens are
// ignored. A release kernel ignores every dev token and logs
// "TTOS_TESTTOKEN ignored=<name>" once per token name present.
BootOptions parse_cmdline(const char* cmdline) {
    BootOptions opts{};
    opts.stealth = false;
    opts.net_off = false;
    opts.nic_pref = Nic::Pref::AUTO;
    opts.ip_present = false;
    opts.ip_valid = false;
    opts.selftest = false;
    opts.aitest = false;
    opts.testunlock = false;
    opts.poweroff = false;
    opts.nettest_port = 0;
    opts.persist = 0;
    if (!cmdline) {
        return opts;
    }

    uint32_t seen_test = 0;   // TestToken bits present on the line
    bool selftest = false;
    bool aitest = false;
    bool testunlock = false;
    bool poweroff = false;
    uint32_t nettest = 0;
    uint32_t persist = 0;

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
        } else if (token_equals(tok, len, "net=off")) {
            opts.net_off = true;
        } else if (token_equals(tok, len, "nic=e1000")) {
            opts.nic_pref = Nic::Pref::E1000;
        } else if (token_equals(tok, len, "nic=virtio")) {
            opts.nic_pref = Nic::Pref::VIRTIO;
        } else if (token_has_prefix(tok, len, "ip=")) {
            opts.ip_present = true;
            opts.ip_valid = parse_ip_token(tok, len, &opts.ipcfg);
        } else if (token_has_prefix(tok, len, "selftest=")) {
            seen_test |= TT_SELFTEST;
            selftest = selftest || token_equals(tok, len, "selftest=1");
        } else if (token_has_prefix(tok, len, "nettest=")) {
            seen_test |= TT_NETTEST;
            const uint32_t port = parse_port_token(tok, len, "nettest=");
            if (port != 0) {
                nettest = port;
            }
        } else if (token_has_prefix(tok, len, "aitest=")) {
            seen_test |= TT_AITEST;
            aitest = aitest || token_equals(tok, len, "aitest=1");
        } else if (token_has_prefix(tok, len, "testunlock=")) {
            seen_test |= TT_TESTUNLOCK;
            testunlock = testunlock || token_equals(tok, len, "testunlock=1");
        } else if (token_has_prefix(tok, len, "persist=")) {
            seen_test |= TT_PERSIST;
            if (token_equals(tok, len, "persist=1")) {
                persist = 1;
            } else if (token_equals(tok, len, "persist=2")) {
                persist = 2;
            }
        } else if (token_has_prefix(tok, len, "poweroff=")) {
            seen_test |= TT_POWEROFF;
            poweroff = poweroff || token_equals(tok, len, "poweroff=1");
        }
    }

    if (RELEASE_BUILD) {
        static constexpr const char* NAMES[6] = {
            "selftest", "nettest", "aitest", "testunlock", "persist", "poweroff",
        };
        for (uint32_t i = 0; i < 6; ++i) {
            if ((seen_test & (1U << i)) != 0) {
                Serial::warn("TTOS_TESTTOKEN ignored=%s", NAMES[i]);
            }
        }
        return opts;
    }

    if (selftest) {
        opts.selftest = true;
        opts.nettest_port = nettest;
        opts.aitest = aitest;
        opts.testunlock = testunlock;
        opts.persist = persist;
        opts.poweroff = poweroff;
    }
    return opts;
}

// Selftest end (spec rev 7 §3.6): called once per main-loop round of a dev
// kernel booted with selftest=1.
[[maybe_unused]] void check_selftest_end(const BootOptions& opts) {
    int64_t code = 0;
    if (!ttos::proc::selftest_finished(&code)) {
        return;
    }
    Serial::info("Selftest finished (exit code %ld).", static_cast<long>(code));
    if (opts.persist == 1) {
        ttos::fs::Sbdb::boot_selftest(1);
    }
    if (opts.poweroff) {
        ttos::power::request(ttos::power::Action::POWEROFF, ttos::power::Reason::SELFTEST);
    }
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

// First Limine module whose path ends in `suffix` (spec rev 8 §3.1).
const limine_file* find_module_by_suffix(const char* suffix) {
    const limine_module_response* resp = module_request.response;
    if (!resp || !resp->modules) {
        return nullptr;
    }
    for (uint64_t i = 0; i < resp->module_count; ++i) {
        const limine_file* mod = resp->modules[i];
        if (mod && mod->address && ends_with(mod->path, suffix)) {
            return mod;
        }
    }
    return nullptr;
}

// First Limine module whose path ends in "initrd.tar" (spec §3.1).
const limine_file* find_initrd_module() {
    return find_module_by_suffix("initrd.tar");
}

// First Limine module whose path ends in "models.tar" (spec rev 8 §3.1, §5.13).
const limine_file* find_models_module() {
    return find_module_by_suffix("models.tar");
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
    // ---- 1. Serial, build line, Limine revision, command line ---------------
    Serial::init();
    Serial::info("============================================================");
    Serial::info("TTOS 1.0 Kernel Booting");
    Serial::info("============================================================");
    Serial::ok("TTOS_BUILD kind=%s version=1.0.0 spec=10", RELEASE_BUILD ? "release" : "dev");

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

    // ---- 3. Memory: PMM, VMM (NX/SMEP/SMAP), heap ---------------------------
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
    Serial::ok("VMM initialized: PML4=0x%016lx, NX=%s, SMEP=%s, SMAP=%s",
               Vmm::kernel_pml4(),
               Vmm::nx_enabled() ? "enabled" : "unsupported",
               Vmm::smep_enabled() ? "enabled" : "unsupported",
               Vmm::smap_enabled() ? "enabled" : "unsupported");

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
    Serial::ok("TTOS_CPU nx=%u smep=%u smap=%u",
               Vmm::nx_enabled() ? 1U : 0U,
               Vmm::smep_enabled() ? 1U : 0U,
               Vmm::smap_enabled() ? 1U : 0U);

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

    // ---- 5b. Model container models.tar (spec rev 8 §3.4, §5.13) ------------------
    // ModelStore::init logs TTOS_MODELS_OK / TTOS_MODELS_BAD itself.
    const limine_file* models = find_models_module();
    if (models) {
        ttos::fs::ModelStore::init(models->address, models->size);
    } else {
        Serial::warn("TTOS_MODELS_NONE (no models.tar module, local AI unavailable)");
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

    // ---- 8. Framebuffer, timer (+TSC calibration), input -------------------------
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
    if (Timer::tsc_khz() != 0) {
        Serial::ok("PIT Timer initialized at %u Hz, TSC %lu kHz.", Timer::FREQUENCY_HZ,
                   static_cast<unsigned long>(Timer::tsc_khz()));
    } else {
        Serial::ok("PIT Timer initialized at %u Hz (no TSC, us clock from ticks).",
                   Timer::FREQUENCY_HZ);
    }

    Keyboard::init(KeyLayout::DE_QWERTZ);
    Serial::ok("PS/2 Keyboard initialized (Layout: %s).", Keyboard::layout_name());

    Cursor::init(Framebuffer::width() / 2 + 80, Framebuffer::height() / 2 + 40);
    Serial::ok("PS/2 Mouse & Graphical Cursor initialized.");

    // ---- 8a. ACPI (spec rev 7 §5.12; logs TTOS_ACPI_OK / TTOS_ACPI_NONE) ----------
    uint64_t rsdp_addr = 0;
    if (rsdp_request.response) {
        rsdp_addr = reinterpret_cast<uint64_t>(rsdp_request.response->address);
    }
    Acpi::init(rsdp_addr);

    // ---- 8b. PCI, NIC dispatch, network stack (spec rev 7 §5.10) ------------------
    // The drivers log TTOS_NET_OK ...; Nic::init logs TTOS_NET_NONE if none came up.
    Pci::init();
    Serial::info("PCI: %u functions scanned.", Pci::device_count());
    const bool nic_present = Nic::init(opts.nic_pref);
    uint8_t nic_mac[6] = {0, 0, 0, 0, 0, 0};
    if (nic_present) {
        Nic::mac(nic_mac);
    }
    ttnet_init(nic_present, nic_mac, opts.net_off);
    if (opts.ip_present) {
        if (!opts.ip_valid) {
            Serial::warn("TTOS_NET_STATIC invalid (cmdline ip=, using DHCP)");
        } else {
            const int32_t rc = ttnet_set_ipcfg(&opts.ipcfg);
            if (rc == TTOS_ERR_INVAL) {
                Serial::warn("TTOS_NET_STATIC invalid (cmdline ip=, using DHCP)");
            } else if (rc != TTOS_OK) {
                Serial::warn("Static IPv4 from cmdline not applied (err=%d).", static_cast<int>(rc));
            }
        }
    }

    // ---- 8c. COM2 UART + AI host bridge (spec rev 6 §5.9), local AI route ---------
    // (spec rev 8 §3.4, §8.12; ttai_local_init logs TTOS_AI_ROUTE ... source=default)
    const bool com2_present = Serial::init_com2();
    ttai_init(com2_present);
    const bool local_ai_available = ttos::fs::ModelStore::model_count() > 0 &&
                                    ttos::fs::Initrd::find("bin/llm.elf") != nullptr;
    ttai_local_init(local_ai_available, stealth_mode);

    // ---- 8d. Test unlock (dev + selftest=1 + testunlock=1), policy DB ------------
#if !TTOS_RELEASE
    if (opts.selftest && opts.testunlock && !ttos::fs::Vfs::is_unlocked()) {
        if (ttos::fs::Vfs::unlock("ttos")) {
            Serial::ok("TTOS_TTFS_UNLOCK ok source=test");
        } else {
            Serial::warn("TTOS_TTFS_UNLOCK fail source=test");
        }
    }
#endif
    ttos::fs::Sbdb::boot_init();

    // ---- 8e. Persistence test phase 2 (dev + selftest=1 + persist=2) --------------
#if !TTOS_RELEASE
    if (opts.selftest && opts.persist == 2) {
        ttos::fs::Sbdb::boot_selftest(2);
    }
#endif

    // ---- 9. Processes / scheduler (logs TTOS_SCHED_OK) ----------------------------
    ttos::proc::init();

    // ---- 10. Window server (logs TTOS_WM_OK) ----------------------------------------
    Compositor::init(stealth_mode, heap_ok);

    // ---- 11. Interrupts on --------------------------------------------------------
    Idt::enable_interrupts();
    Serial::ok("TTOS_BOOT_OK");

    // ---- 12. Optional automated ring-3 selftest (dev kernel only, spec §9.9) -------
#if !TTOS_RELEASE
    if (opts.selftest) {
        ttos::proc::boot_selftest(build_selftest_args(opts));
    }
#endif

    // ---- 13. pid 0 main loop (spec rev 8 §3.5) -------------------------------------
    for (;;) {
        Cursor::poll_and_update();

        KeyEvent ev{};
        while (Keyboard::poll_event(ev)) {
            Compositor::handle_key_event(ev);
        }

        ttnet_poll();
        ttai_poll();
        ttos::proc::llm_service_poll(Timer::uptime_ms());   // 4b (spec rev 8 §3.5, E16)

        Compositor::tick_and_render();
        ttos::fs::Sbdb::flush_if_dirty(Timer::uptime_ms());
#if !TTOS_RELEASE
        if (opts.selftest) {
            check_selftest_end(opts);
        }
#endif
        ttos::power::poll();   // does not return once a shutdown runs
        ttos::proc::idle();
    }
}
