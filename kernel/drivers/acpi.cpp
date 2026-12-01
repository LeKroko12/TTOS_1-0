#include "drivers/acpi.hpp"
#include "drivers/serial.hpp"
#include "arch/x86_64/idt.hpp"
#include "arch/x86_64/io.hpp"
#include "mm/pmm.hpp"
#include "mm/vmm.hpp"

/*
 * TTOS 1.0 - ACPI static tables, power button and S5/reset registers
 * (spec rev 7 §3.1, §4.3 E10, §5.12). No AML interpreter: the DSDT is only
 * searched for the _S5_ package with strict bounds checks.
 */

namespace ttos::drivers {

using namespace ttos::arch;
using ttos::mm::Pmm;
using ttos::mm::Vmm;

namespace {

constexpr uint64_t TABLE_HEADER_LEN = 36;
constexpr uint64_t TABLE_MAX_LEN    = 1024ULL * 1024ULL;   // 1 MiB
constexpr uint64_t RSDP_V1_LEN      = 20;
constexpr uint64_t RSDP_V2_LEN      = 36;
constexpr uint32_t ENTRIES_MAX      = 256;

// FADT field offsets (spec rev 7 §5.12 step 3)
constexpr uint32_t FADT_DSDT          = 40;
constexpr uint32_t FADT_SCI_INT       = 46;
constexpr uint32_t FADT_SMI_CMD       = 48;
constexpr uint32_t FADT_ACPI_ENABLE   = 52;
constexpr uint32_t FADT_PM1A_EVT_BLK  = 56;
constexpr uint32_t FADT_PM1B_EVT_BLK  = 60;
constexpr uint32_t FADT_PM1A_CNT_BLK  = 64;
constexpr uint32_t FADT_PM1B_CNT_BLK  = 68;
constexpr uint32_t FADT_GPE0_BLK      = 80;
constexpr uint32_t FADT_PM1_EVT_LEN   = 88;
constexpr uint32_t FADT_GPE0_BLK_LEN  = 92;
constexpr uint32_t FADT_FLAGS         = 112;
constexpr uint32_t FADT_RESET_REG     = 116;   // GAS, 12 bytes
constexpr uint32_t FADT_RESET_VALUE   = 128;
constexpr uint32_t FADT_X_DSDT        = 140;

constexpr uint32_t FADT_FLAG_RESET_REG_SUP = (1U << 10);
constexpr uint8_t  GAS_SPACE_MEMORY = 0;
constexpr uint8_t  GAS_SPACE_IO     = 1;

constexpr uint16_t PM1_CNT_SCI_EN   = (1U << 0);
constexpr uint16_t PM1_CNT_SLP_EN   = (1U << 13);
constexpr uint16_t PM1_PWRBTN       = (1U << 8);    // PWRBTN_STS / PWRBTN_EN
constexpr uint32_t ACPI_ENABLE_WAIT_US = 300000;    // 300 ms in ~1 us io_wait steps

// AML opcodes used by the _S5_ search
constexpr uint8_t AML_NAME_OP    = 0x08;
constexpr uint8_t AML_ROOT_CHAR  = 0x5C;
constexpr uint8_t AML_PACKAGE_OP = 0x12;
constexpr uint8_t AML_BYTE_PREFIX = 0x0A;
constexpr uint8_t AML_ZERO_OP    = 0x00;
constexpr uint8_t AML_ONE_OP     = 0x01;

// ---- State (plain data, no constructors) ------------------------------------
bool     g_available = false;
uint8_t  g_rsdp_rev = 0;
uint8_t  g_sci_irq = 0;
uint16_t g_pm1a_evt = 0;
uint16_t g_pm1a_cnt = 0;
uint16_t g_pm1b_cnt = 0;
uint8_t  g_pm1_evt_len = 0;
uint8_t  g_slp_typ_a = 0;
uint8_t  g_slp_typ_b = 0;
bool     g_s5_found = false;
bool     g_reset_supported = false;
uint8_t  g_reset_space = 0;
uint64_t g_reset_addr = 0;
uint8_t  g_reset_value = 0;
volatile bool g_button_latched = false;
volatile uint64_t g_sci_count = 0;
IrqHandlerFn g_chained_handler = nullptr;

inline uint16_t rd16(const uint8_t* p) {
    return static_cast<uint16_t>(p[0] | (static_cast<uint16_t>(p[1]) << 8));
}

inline uint32_t rd32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}

inline uint64_t rd64(const uint8_t* p) {
    return static_cast<uint64_t>(rd32(p)) | (static_cast<uint64_t>(rd32(p + 4)) << 32);
}

uint8_t checksum(const uint8_t* p, uint64_t len) {
    uint8_t sum = 0;
    for (uint64_t i = 0; i < len; ++i) {
        sum = static_cast<uint8_t>(sum + p[i]);
    }
    return sum;
}

bool sig_equals(const uint8_t* p, const char* sig, uint32_t n) {
    for (uint32_t i = 0; i < n; ++i) {
        if (p[i] != static_cast<uint8_t>(sig[i])) {
            return false;
        }
    }
    return true;
}

// True if every page of [phys, phys+len) is reachable through the HHDM.
bool hhdm_mapped(uint64_t phys, uint64_t len) {
    const uint64_t hhdm = Pmm::hhdm_offset();
    const uint64_t first = phys & ~0xFFFULL;
    const uint64_t last = (phys + len - 1ULL) & ~0xFFFULL;
    for (uint64_t page = first; page <= last; page += Pmm::PAGE_SIZE) {
        if (Vmm::virt_to_phys(hhdm + page) != page) {
            return false;
        }
        if (page == last) {
            break;
        }
    }
    return true;
}

// Kernel pointer for the physical range [phys, phys+len): HHDM alias if
// mapped there, otherwise a fresh MMIO-window mapping. nullptr on error.
const uint8_t* map_phys(uint64_t phys, uint64_t len) {
    if (phys == 0 || len == 0 || len > TABLE_MAX_LEN + Pmm::PAGE_SIZE ||
        phys + len < phys || (phys & ~Vmm::ADDR_MASK & ~0xFFFULL) != 0) {
        return nullptr;
    }
    if (hhdm_mapped(phys, len)) {
        return static_cast<const uint8_t*>(Pmm::phys_to_virt(phys));
    }
    const uint64_t virt = Vmm::map_mmio(phys, static_cast<size_t>(len));
    return virt != 0 ? reinterpret_cast<const uint8_t*>(virt) : nullptr;
}

// Maps and validates one SDT (length 36..1 MiB, checksum 0, optional
// signature). Returns the table or nullptr; *len_out receives its length.
const uint8_t* map_table(uint64_t phys, const char* sig, uint32_t* len_out) {
    const uint8_t* hdr = map_phys(phys, TABLE_HEADER_LEN);
    if (!hdr) {
        return nullptr;
    }
    if (sig && !sig_equals(hdr, sig, 4)) {
        return nullptr;
    }
    const uint32_t len = rd32(hdr + 4);
    if (len < TABLE_HEADER_LEN || len > TABLE_MAX_LEN) {
        return nullptr;
    }
    const uint8_t* table = map_phys(phys, len);
    if (!table || checksum(table, len) != 0) {
        return nullptr;
    }
    *len_out = len;
    return table;
}

// FADT field reader: fields beyond the table length count as 0.
struct FadtView {
    const uint8_t* p;
    uint32_t len;
};

uint64_t fadt_field(const FadtView& f, uint32_t off, uint32_t size) {
    if (static_cast<uint64_t>(off) + size > f.len) {
        return 0;
    }
    switch (size) {
        case 1: return f.p[off];
        case 2: return rd16(f.p + off);
        case 4: return rd32(f.p + off);
        default: return rd64(f.p + off);
    }
}

// One _S5_ package element: BytePrefix <b>, Zero or One. Advances *pos.
bool parse_s5_element(const uint8_t* body, uint32_t len, uint32_t* pos, uint8_t* out) {
    if (*pos >= len) {
        return false;
    }
    const uint8_t op = body[*pos];
    if (op == AML_BYTE_PREFIX) {
        if (*pos + 1U >= len) {
            return false;
        }
        *out = body[*pos + 1U];
        *pos += 2U;
        return true;
    }
    if (op == AML_ZERO_OP || op == AML_ONE_OP) {
        *out = op;
        *pos += 1U;
        return true;
    }
    return false;
}

// Searches the DSDT body (from byte 36) for "NameOp [\] _S5_ PackageOp
// PkgLength NumElements a b" (spec rev 7 §5.12 step 4).
bool find_s5(const uint8_t* dsdt, uint32_t len, uint8_t* typ_a, uint8_t* typ_b) {
    for (uint32_t i = static_cast<uint32_t>(TABLE_HEADER_LEN) + 1U; i + 4U <= len; ++i) {
        if (!sig_equals(dsdt + i, "_S5_", 4)) {
            continue;
        }
        const bool name_direct = dsdt[i - 1U] == AML_NAME_OP;
        const bool name_root = dsdt[i - 1U] == AML_ROOT_CHAR && i >= TABLE_HEADER_LEN + 2U &&
                               dsdt[i - 2U] == AML_NAME_OP;
        if (!name_direct && !name_root) {
            continue;
        }
        uint32_t pos = i + 4U;
        if (pos >= len || dsdt[pos] != AML_PACKAGE_OP) {
            continue;
        }
        ++pos;
        if (pos >= len) {
            continue;
        }
        // PkgLength: bits 7..6 of the lead byte = number of following bytes (0..3).
        const uint32_t follow = static_cast<uint32_t>(dsdt[pos] >> 6);
        pos += 1U + follow;
        if (pos >= len) {
            continue;
        }
        const uint8_t num_elements = dsdt[pos];
        ++pos;
        if (num_elements < 2U) {
            continue;
        }
        uint8_t a = 0;
        uint8_t b = 0;
        if (!parse_s5_element(dsdt, len, &pos, &a) || !parse_s5_element(dsdt, len, &pos, &b)) {
            continue;
        }
        *typ_a = static_cast<uint8_t>(a & 0x07U);
        *typ_b = static_cast<uint8_t>(b & 0x07U);
        return true;
    }
    return false;
}

// SCI handler: IRQ context, IF = 0 (E10). Reads PM1a_STS, acknowledges a
// power-button event (write 1 to PWRBTN_STS) and latches it.
void sci_irq_handler(InterruptFrame* frame) {
    g_sci_count = g_sci_count + 1;
    if (g_pm1a_evt != 0) {
        const uint16_t sts = inw(g_pm1a_evt);
        if ((sts & PM1_PWRBTN) != 0) {
            outw(g_pm1a_evt, PM1_PWRBTN);
            g_button_latched = true;
        }
    }
    if (g_chained_handler) {
        g_chained_handler(frame);
    }
}

bool none(const char* why) {
    Serial::warn("TTOS_ACPI_NONE (%s)", why);
    g_available = false;
    return false;
}

} // namespace

bool Acpi::init(uint64_t rsdp) {
    g_available = false;
    g_button_latched = false;
    g_sci_irq = 0;
    g_pm1a_evt = 0;
    g_pm1a_cnt = 0;
    g_pm1b_cnt = 0;
    g_reset_supported = false;
    g_s5_found = false;

    if (rsdp == 0) {
        return none("no RSDP");
    }
    // Base revision 2: HHDM address; revision 3+: physical (spec rev 7 §3.1).
    const uint64_t hhdm = Pmm::hhdm_offset();
    const uint64_t rsdp_phys = (rsdp >= hhdm) ? rsdp - hhdm : rsdp;

    // ---- 1. RSDP ---------------------------------------------------------------
    const uint8_t* r = map_phys(rsdp_phys, RSDP_V2_LEN);
    if (!r || !sig_equals(r, "RSD PTR ", 8) || checksum(r, RSDP_V1_LEN) != 0) {
        return none("invalid RSDP");
    }
    g_rsdp_rev = r[15];
    uint64_t root_phys = rd32(r + 16);
    bool use_xsdt = false;
    if (g_rsdp_rev >= 2) {
        const uint32_t rsdp_len = rd32(r + 20);
        if (rsdp_len < RSDP_V2_LEN || rsdp_len > 4096U) {
            return none("invalid RSDP length");
        }
        const uint8_t* rx = map_phys(rsdp_phys, rsdp_len);
        if (!rx || checksum(rx, rsdp_len) != 0) {
            return none("invalid RSDP extended checksum");
        }
        const uint64_t xsdt = rd64(r + 24);
        if (xsdt != 0) {
            root_phys = xsdt;
            use_xsdt = true;
        }
    }

    // ---- 2. RSDT / XSDT -> FADT --------------------------------------------------
    uint32_t root_len = 0;
    const uint8_t* root = map_table(root_phys, use_xsdt ? "XSDT" : "RSDT", &root_len);
    if (!root) {
        return none(use_xsdt ? "invalid XSDT" : "invalid RSDT");
    }
    const uint32_t entry_size = use_xsdt ? 8U : 4U;
    uint32_t entries = (root_len - static_cast<uint32_t>(TABLE_HEADER_LEN)) / entry_size;
    if (entries > ENTRIES_MAX) {
        entries = ENTRIES_MAX;
    }
    FadtView fadt{nullptr, 0};
    for (uint32_t i = 0; i < entries && fadt.p == nullptr; ++i) {
        const uint8_t* ent = root + TABLE_HEADER_LEN + static_cast<uint64_t>(i) * entry_size;
        const uint64_t phys = use_xsdt ? rd64(ent) : rd32(ent);
        uint32_t len = 0;
        const uint8_t* t = map_table(phys, "FACP", &len);   // invalid tables are skipped
        if (t) {
            fadt.p = t;
            fadt.len = len;
        }
    }
    if (!fadt.p) {
        return none("no FADT");
    }

    // ---- 3. FADT fields ----------------------------------------------------------
    const uint64_t sci        = fadt_field(fadt, FADT_SCI_INT, 2);
    const uint64_t smi_cmd    = fadt_field(fadt, FADT_SMI_CMD, 4);
    const uint64_t acpi_en    = fadt_field(fadt, FADT_ACPI_ENABLE, 1);
    const uint64_t pm1a_evt   = fadt_field(fadt, FADT_PM1A_EVT_BLK, 4);
    const uint64_t pm1b_evt   = fadt_field(fadt, FADT_PM1B_EVT_BLK, 4);
    const uint64_t pm1a_cnt   = fadt_field(fadt, FADT_PM1A_CNT_BLK, 4);
    const uint64_t pm1b_cnt   = fadt_field(fadt, FADT_PM1B_CNT_BLK, 4);
    const uint64_t gpe0_blk   = fadt_field(fadt, FADT_GPE0_BLK, 4);
    const uint64_t evt_len    = fadt_field(fadt, FADT_PM1_EVT_LEN, 1);
    const uint64_t gpe0_len   = fadt_field(fadt, FADT_GPE0_BLK_LEN, 1);
    const uint64_t flags      = fadt_field(fadt, FADT_FLAGS, 4);
    const uint64_t dsdt32     = fadt_field(fadt, FADT_DSDT, 4);
    const uint64_t xdsdt      = fadt_field(fadt, FADT_X_DSDT, 8);
    (void)pm1b_evt;

    if (pm1a_cnt == 0 || pm1a_cnt > 0xFFFFULL) {
        return none("no PM1a_CNT_BLK");
    }
    g_pm1a_cnt = static_cast<uint16_t>(pm1a_cnt);
    g_pm1b_cnt = (pm1b_cnt <= 0xFFFFULL) ? static_cast<uint16_t>(pm1b_cnt) : 0;
    g_pm1a_evt = (pm1a_evt <= 0xFFFFULL) ? static_cast<uint16_t>(pm1a_evt) : 0;
    g_pm1_evt_len = static_cast<uint8_t>(evt_len);
    g_sci_irq = (sci >= 1 && sci <= 15) ? static_cast<uint8_t>(sci) : 0;

    // Reset register (GAS): space id, width, offset, access size, address.
    if ((flags & FADT_FLAG_RESET_REG_SUP) != 0 &&
        static_cast<uint64_t>(FADT_RESET_VALUE) + 1U <= fadt.len) {
        const uint8_t space = fadt.p[FADT_RESET_REG];
        const uint64_t addr = rd64(fadt.p + FADT_RESET_REG + 4);
        if (addr != 0 && (space == GAS_SPACE_IO || space == GAS_SPACE_MEMORY) &&
            (space != GAS_SPACE_IO || addr <= 0xFFFFULL)) {
            g_reset_supported = true;
            g_reset_space = space;
            g_reset_addr = addr;
            g_reset_value = fadt.p[FADT_RESET_VALUE];
        }
    }

    // ---- 4. _S5_ in the DSDT -----------------------------------------------------
    g_slp_typ_a = 0;
    g_slp_typ_b = 0;
    const uint64_t dsdt_phys = (xdsdt != 0) ? xdsdt : dsdt32;
    if (dsdt_phys != 0) {
        uint32_t dsdt_len = 0;
        const uint8_t* dsdt = map_table(dsdt_phys, "DSDT", &dsdt_len);
        if (dsdt) {
            g_s5_found = find_s5(dsdt, dsdt_len, &g_slp_typ_a, &g_slp_typ_b);
        }
    }
    if (!g_s5_found) {
        g_slp_typ_a = 0;   // QEMU default
        g_slp_typ_b = 0;
    }

    // ---- 5. ACPI mode ------------------------------------------------------------
    if ((inw(g_pm1a_cnt) & PM1_CNT_SCI_EN) == 0 && smi_cmd != 0 && smi_cmd <= 0xFFFFULL &&
        acpi_en != 0) {
        outb(static_cast<uint16_t>(smi_cmd), static_cast<uint8_t>(acpi_en));
        for (uint32_t i = 0; i < ACPI_ENABLE_WAIT_US; ++i) {
            if ((inw(g_pm1a_cnt) & PM1_CNT_SCI_EN) != 0) {
                break;
            }
            io_wait();
        }
        if ((inw(g_pm1a_cnt) & PM1_CNT_SCI_EN) == 0) {
            Serial::warn("ACPI: SCI_EN not set after ACPI_ENABLE");
        }
    }

    // ---- 6. Power button ---------------------------------------------------------
    // Keep stray GPE sources from asserting the (level-triggered) SCI: clear
    // the GPE0 status bytes and disable every GPE0 enable bit.
    if (gpe0_blk != 0 && gpe0_blk <= 0xFFFFULL && gpe0_len >= 2 && (gpe0_len & 1U) == 0) {
        const uint16_t half = static_cast<uint16_t>(gpe0_len / 2U);
        for (uint16_t k = 0; k < half; ++k) {
            outb(static_cast<uint16_t>(gpe0_blk + half + k), 0x00);
            outb(static_cast<uint16_t>(gpe0_blk + k), 0xFF);
        }
    }
    if (g_pm1a_evt != 0 && g_pm1_evt_len >= 4) {
        const uint16_t pm1a_en = static_cast<uint16_t>(g_pm1a_evt + g_pm1_evt_len / 2U);
        outw(g_pm1a_evt, 0xFFFF);          // clear all status bits (write 1)
        outw(pm1a_en, PM1_PWRBTN);         // only PWRBTN_EN
        if (g_sci_irq != 0) {
            Idt::register_irq_handler(g_sci_irq, sci_irq_handler);
        }
    } else {
        g_pm1a_evt = 0;
        Serial::warn("ACPI: no PM1a event block, power button disabled");
    }

    g_available = true;

    // ---- 7. Marker ---------------------------------------------------------------
    if (g_s5_found) {
        Serial::ok("TTOS_ACPI_OK rev=%u sci=%u pm1a_cnt=0x%x s5=%u reset=%u",
                   static_cast<unsigned>(g_rsdp_rev), static_cast<unsigned>(sci),
                   static_cast<unsigned>(g_pm1a_cnt), static_cast<unsigned>(g_slp_typ_a),
                   g_reset_supported ? 1U : 0U);
    } else {
        Serial::ok("TTOS_ACPI_OK rev=%u sci=%u pm1a_cnt=0x%x s5=0(default) reset=%u",
                   static_cast<unsigned>(g_rsdp_rev), static_cast<unsigned>(sci),
                   static_cast<unsigned>(g_pm1a_cnt), g_reset_supported ? 1U : 0U);
    }
    return true;
}

bool Acpi::available() {
    return g_available;
}

bool Acpi::take_button_event() {
    if (!g_button_latched) {
        return false;
    }
    g_button_latched = false;
    return true;
}

void Acpi::enter_s5() {
    if (!g_available) {
        return;
    }
    outw(g_pm1a_cnt, static_cast<uint16_t>((static_cast<uint16_t>(g_slp_typ_a) << 10) |
                                           PM1_CNT_SLP_EN));
    if (g_pm1b_cnt != 0) {
        outw(g_pm1b_cnt, static_cast<uint16_t>((static_cast<uint16_t>(g_slp_typ_b) << 10) |
                                               PM1_CNT_SLP_EN));
    }
}

uint8_t Acpi::slp_typ_a() {
    return g_slp_typ_a;
}

bool Acpi::reset_supported() {
    return g_available && g_reset_supported;
}

void Acpi::reset() {
    if (!reset_supported()) {
        return;
    }
    if (g_reset_space == GAS_SPACE_IO) {
        outb(static_cast<uint16_t>(g_reset_addr), g_reset_value);
        return;
    }
    const uint64_t virt = Vmm::map_mmio(g_reset_addr, 1);
    if (virt != 0) {
        *reinterpret_cast<volatile uint8_t*>(virt) = g_reset_value;
    }
}

uint8_t Acpi::sci_irq() {
    return g_available ? g_sci_irq : 0;
}

bool Acpi::share_sci_line(uint8_t line, IrqHandlerFn fn) {
    if (!g_available || g_pm1a_evt == 0 || g_sci_irq == 0 || line != g_sci_irq || !fn) {
        return false;
    }
    g_chained_handler = fn;
    return true;
}

} // namespace ttos::drivers
