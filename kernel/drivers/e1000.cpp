#include "drivers/e1000.hpp"
#include "drivers/acpi.hpp"
#include "drivers/pci.hpp"
#include "drivers/serial.hpp"
#include "arch/x86_64/idt.hpp"
#include "arch/x86_64/io.hpp"
#include "mm/pmm.hpp"
#include "mm/vmm.hpp"
#include "ttos/abi/kernel_rust.h"

extern "C" void* memcpy(void* dst, const void* src, size_t n);
extern "C" void* memset(void* dst, int val, size_t n);

namespace ttos::drivers {

using namespace ttos::arch;
using ttos::mm::Pmm;
using ttos::mm::Vmm;

namespace {

// ---- Register offsets (8254x software developer's manual) ------------------
constexpr uint32_t REG_CTRL   = 0x0000;
constexpr uint32_t REG_STATUS = 0x0008;
constexpr uint32_t REG_EERD   = 0x0014;
constexpr uint32_t REG_ICR    = 0x00C0;
constexpr uint32_t REG_IMS    = 0x00D0;
constexpr uint32_t REG_IMC    = 0x00D8;
constexpr uint32_t REG_RCTL   = 0x0100;
constexpr uint32_t REG_TCTL   = 0x0400;
constexpr uint32_t REG_TIPG   = 0x0410;
constexpr uint32_t REG_RDBAL  = 0x2800;
constexpr uint32_t REG_RDBAH  = 0x2804;
constexpr uint32_t REG_RDLEN  = 0x2808;
constexpr uint32_t REG_RDH    = 0x2810;
constexpr uint32_t REG_RDT    = 0x2818;
constexpr uint32_t REG_TDBAL  = 0x3800;
constexpr uint32_t REG_TDBAH  = 0x3804;
constexpr uint32_t REG_TDLEN  = 0x3808;
constexpr uint32_t REG_TDH    = 0x3810;
constexpr uint32_t REG_TDT    = 0x3818;
constexpr uint32_t REG_MTA    = 0x5200;   // 128 dwords up to 0x53FC
constexpr uint32_t REG_RAL0   = 0x5400;
constexpr uint32_t REG_RAH0   = 0x5404;

// ---- Register bits --------------------------------------------------------
constexpr uint32_t CTRL_ASDE  = (1U << 5);
constexpr uint32_t CTRL_SLU   = (1U << 6);
constexpr uint32_t CTRL_RST   = (1U << 26);
constexpr uint32_t STATUS_LU  = (1U << 1);
constexpr uint32_t EERD_START = (1U << 0);
constexpr uint32_t EERD_DONE  = (1U << 4);
constexpr uint32_t RAH_AV     = (1U << 31);

constexpr uint32_t RCTL_EN    = (1U << 1);
constexpr uint32_t RCTL_BAM   = (1U << 15);
constexpr uint32_t RCTL_SECRC = (1U << 26);   // BSIZE = 00 (2048 B), BSEX = 0

constexpr uint32_t TCTL_EN    = (1U << 1);
constexpr uint32_t TCTL_PSP   = (1U << 3);
constexpr uint32_t TCTL_CT    = (0x10U << 4);
constexpr uint32_t TCTL_COLD  = (0x40U << 12);
constexpr uint32_t TIPG_VALUE = 0x0060200AU;

constexpr uint32_t IMS_LSC    = (1U << 2);
constexpr uint32_t IMS_RXDMT0 = (1U << 4);
constexpr uint32_t IMS_RXO    = (1U << 6);
constexpr uint32_t IMS_RXT0   = (1U << 7);

constexpr uint8_t RX_STATUS_DD  = (1U << 0);
constexpr uint8_t RX_STATUS_EOP = (1U << 1);
constexpr uint8_t TX_CMD_EOP    = (1U << 0);
constexpr uint8_t TX_CMD_IFCS   = (1U << 1);
constexpr uint8_t TX_CMD_RS     = (1U << 3);
constexpr uint8_t TX_STATUS_DD  = (1U << 0);

constexpr uint32_t RESET_WAIT_US  = 100000;   // 100 ms in ~1 us io_wait steps
constexpr uint32_t EEPROM_WAIT_US = 10000;

constexpr uint64_t FRAME_MIN = 14;
constexpr uint64_t FRAME_MAX = 1514;

// ---- Legacy descriptors (16 bytes each) -------------------------------------
struct [[gnu::packed]] RxDesc {
    uint64_t addr;
    uint16_t length;
    uint16_t checksum;
    uint8_t  status;
    uint8_t  errors;
    uint16_t special;
};
static_assert(sizeof(RxDesc) == 16, "RxDesc must be 16 bytes");

struct [[gnu::packed]] TxDesc {
    uint64_t addr;
    uint16_t length;
    uint8_t  cso;
    uint8_t  cmd;
    uint8_t  status;
    uint8_t  css;
    uint16_t special;
};
static_assert(sizeof(TxDesc) == 16, "TxDesc must be 16 bytes");

constexpr uint32_t BUFS_PER_PAGE = static_cast<uint32_t>(Pmm::PAGE_SIZE) / E1000::BUFFER_SIZE;
constexpr uint32_t RX_BUF_PAGES  = E1000::RX_DESC_COUNT / BUFS_PER_PAGE;
constexpr uint32_t TX_BUF_PAGES  = E1000::TX_DESC_COUNT / BUFS_PER_PAGE;
static_assert(E1000::RX_DESC_COUNT * sizeof(RxDesc) <= Pmm::PAGE_SIZE, "RX ring must fit one page");
static_assert(E1000::TX_DESC_COUNT * sizeof(TxDesc) <= Pmm::PAGE_SIZE, "TX ring must fit one page");

// ---- Driver state (plain data, no constructors) ------------------------------
volatile uint8_t* g_mmio = nullptr;
bool     g_present = false;
uint8_t  g_mac[6] = {0, 0, 0, 0, 0, 0};
uint8_t  g_irq = 0;
volatile uint64_t g_irq_count = 0;

volatile RxDesc* g_rx_ring = nullptr;
volatile TxDesc* g_tx_ring = nullptr;
uint64_t g_rx_ring_phys = 0;
uint64_t g_tx_ring_phys = 0;
uint64_t g_rx_page_phys[RX_BUF_PAGES];
uint64_t g_tx_page_phys[TX_BUF_PAGES];
uint8_t* g_rx_buf[E1000::RX_DESC_COUNT];
uint8_t* g_tx_buf[E1000::TX_DESC_COUNT];
uint64_t g_tx_buf_phys[E1000::TX_DESC_COUNT];
bool     g_tx_used[E1000::TX_DESC_COUNT];
uint32_t g_rx_next = 0;
uint32_t g_tx_next = 0;

inline void barrier() {
    asm volatile("" ::: "memory");
}

inline uint32_t rd(uint32_t reg) {
    return *reinterpret_cast<volatile uint32_t*>(g_mmio + reg);
}

inline void wr(uint32_t reg, uint32_t val) {
    *reinterpret_cast<volatile uint32_t*>(g_mmio + reg) = val;
}

void io_delay(uint32_t us) {
    for (uint32_t i = 0; i < us; ++i) {
        io_wait();
    }
}

// Reads one 16-bit EEPROM word through EERD. Returns false on timeout.
bool eeprom_read(uint8_t word, uint16_t* out) {
    wr(REG_EERD, (static_cast<uint32_t>(word) << 8) | EERD_START);
    for (uint32_t i = 0; i < EEPROM_WAIT_US; ++i) {
        const uint32_t v = rd(REG_EERD);
        if ((v & EERD_DONE) != 0) {
            *out = static_cast<uint16_t>(v >> 16);
            return true;
        }
        io_wait();
    }
    return false;
}

void e1000_irq(InterruptFrame* frame) {
    (void)frame;
    // Reading ICR acknowledges (clears) all causes and deasserts INTx.
    // No ring processing in IRQ context (spec rev 6 E10).
    if (g_mmio) {
        (void)rd(REG_ICR);
    }
    g_irq_count = g_irq_count + 1;
}

void free_dma_pages() {
    if (g_rx_ring_phys) {
        Pmm::free_page(g_rx_ring_phys);
        g_rx_ring_phys = 0;
    }
    if (g_tx_ring_phys) {
        Pmm::free_page(g_tx_ring_phys);
        g_tx_ring_phys = 0;
    }
    for (uint32_t i = 0; i < RX_BUF_PAGES; ++i) {
        if (g_rx_page_phys[i]) {
            Pmm::free_page(g_rx_page_phys[i]);
            g_rx_page_phys[i] = 0;
        }
    }
    for (uint32_t i = 0; i < TX_BUF_PAGES; ++i) {
        if (g_tx_page_phys[i]) {
            Pmm::free_page(g_tx_page_phys[i]);
            g_tx_page_phys[i] = 0;
        }
    }
    g_rx_ring = nullptr;
    g_tx_ring = nullptr;
}

// One zeroed PMM page, 0 on failure.
uint64_t alloc_zeroed_page() {
    const uint64_t phys = Pmm::alloc_page();
    if (phys != 0) {
        memset(Pmm::phys_to_virt(phys), 0, Pmm::PAGE_SIZE);
    }
    return phys;
}

bool alloc_dma() {
    g_rx_ring_phys = alloc_zeroed_page();
    g_tx_ring_phys = alloc_zeroed_page();
    if (!g_rx_ring_phys || !g_tx_ring_phys) {
        return false;
    }
    for (uint32_t i = 0; i < RX_BUF_PAGES; ++i) {
        g_rx_page_phys[i] = alloc_zeroed_page();
        if (!g_rx_page_phys[i]) {
            return false;
        }
    }
    for (uint32_t i = 0; i < TX_BUF_PAGES; ++i) {
        g_tx_page_phys[i] = alloc_zeroed_page();
        if (!g_tx_page_phys[i]) {
            return false;
        }
    }
    g_rx_ring = static_cast<volatile RxDesc*>(Pmm::phys_to_virt(g_rx_ring_phys));
    g_tx_ring = static_cast<volatile TxDesc*>(Pmm::phys_to_virt(g_tx_ring_phys));

    for (uint32_t i = 0; i < E1000::RX_DESC_COUNT; ++i) {
        const uint64_t phys = g_rx_page_phys[i / BUFS_PER_PAGE] +
                              static_cast<uint64_t>(i % BUFS_PER_PAGE) * E1000::BUFFER_SIZE;
        g_rx_buf[i] = static_cast<uint8_t*>(Pmm::phys_to_virt(phys));
        g_rx_ring[i].addr = phys;
        g_rx_ring[i].length = 0;
        g_rx_ring[i].checksum = 0;
        g_rx_ring[i].status = 0;
        g_rx_ring[i].errors = 0;
        g_rx_ring[i].special = 0;
    }
    for (uint32_t i = 0; i < E1000::TX_DESC_COUNT; ++i) {
        const uint64_t phys = g_tx_page_phys[i / BUFS_PER_PAGE] +
                              static_cast<uint64_t>(i % BUFS_PER_PAGE) * E1000::BUFFER_SIZE;
        g_tx_buf[i] = static_cast<uint8_t*>(Pmm::phys_to_virt(phys));
        g_tx_buf_phys[i] = phys;
        g_tx_used[i] = false;
        g_tx_ring[i].addr = phys;
        g_tx_ring[i].length = 0;
        g_tx_ring[i].cso = 0;
        g_tx_ring[i].cmd = 0;
        g_tx_ring[i].status = 0;
        g_tx_ring[i].css = 0;
        g_tx_ring[i].special = 0;
    }
    return true;
}

bool fail(const char* why) {
    Serial::warn("e1000: %s", why);
    if (g_mmio) {
        wr(REG_IMC, 0xFFFFFFFFU);
        wr(REG_RCTL, 0);
        wr(REG_TCTL, 0);
    }
    free_dma_pages();
    g_present = false;
    g_irq = 0;
    return false;
}

} // namespace

bool E1000::init() {
    g_present = false;
    g_irq = 0;
    g_irq_count = 0;
    g_rx_next = 0;
    g_tx_next = 0;

    PciAddress pci{};
    if (!Pci::find_e1000(&pci)) {
        Serial::info("e1000: no device on PCI");
        return false;
    }

    // 1. Memory space + bus master on, INTx enabled. The upper half (status)
    //    is written as 0: its error bits are write-1-to-clear.
    uint32_t cmd = Pci::read32(pci.bus, pci.device, pci.function, Pci::REG_COMMAND_STATUS) & 0xFFFFU;
    cmd |= Pci::CMD_MEMORY_SPACE | Pci::CMD_BUS_MASTER;
    cmd &= ~static_cast<uint32_t>(Pci::CMD_INTX_DISABLE);
    Pci::write32(pci.bus, pci.device, pci.function, Pci::REG_COMMAND_STATUS, cmd);

    // 2. BAR0 must be a memory BAR (32 or 64 bit).
    const uint32_t bar0 = Pci::read32(pci.bus, pci.device, pci.function, Pci::REG_BAR0);
    if ((bar0 & 0x1U) != 0) {
        return fail("BAR0 is an I/O BAR");
    }
    uint64_t bar_phys = bar0 & ~0xFULL;
    const uint32_t bar_type = (bar0 >> 1) & 0x3U;
    if (bar_type == 0x2U) {
        const uint32_t bar1 = Pci::read32(pci.bus, pci.device, pci.function, Pci::REG_BAR1);
        bar_phys |= static_cast<uint64_t>(bar1) << 32;
    } else if (bar_type != 0x0U) {
        return fail("unsupported BAR0 type");
    }
    if (bar_phys == 0) {
        return fail("BAR0 not assigned");
    }
    const uint64_t virt = Vmm::map_mmio(bar_phys, MMIO_SIZE);
    if (virt == 0) {
        return fail("MMIO mapping failed");
    }
    g_mmio = reinterpret_cast<volatile uint8_t*>(virt);

    // 3. Device reset. IF = 0 at boot: wait with io_wait only, never on ticks.
    wr(REG_CTRL, rd(REG_CTRL) | CTRL_RST);
    io_delay(10);
    bool reset_done = false;
    for (uint32_t i = 0; i < RESET_WAIT_US; ++i) {
        if ((rd(REG_CTRL) & CTRL_RST) == 0) {
            reset_done = true;
            break;
        }
        io_wait();
    }
    if (!reset_done) {
        return fail("reset timeout");
    }
    wr(REG_IMC, 0xFFFFFFFFU);
    (void)rd(REG_ICR);

    // 4. Link up, MAC address, multicast table.
    wr(REG_CTRL, rd(REG_CTRL) | CTRL_SLU | CTRL_ASDE);
    const uint32_t ral = rd(REG_RAL0);
    const uint32_t rah = rd(REG_RAH0);
    if ((rah & RAH_AV) != 0) {
        g_mac[0] = static_cast<uint8_t>(ral);
        g_mac[1] = static_cast<uint8_t>(ral >> 8);
        g_mac[2] = static_cast<uint8_t>(ral >> 16);
        g_mac[3] = static_cast<uint8_t>(ral >> 24);
        g_mac[4] = static_cast<uint8_t>(rah);
        g_mac[5] = static_cast<uint8_t>(rah >> 8);
    } else {
        for (uint8_t w = 0; w < 3; ++w) {
            uint16_t word = 0;
            if (!eeprom_read(w, &word)) {
                return fail("EEPROM read timeout");
            }
            g_mac[w * 2] = static_cast<uint8_t>(word);
            g_mac[w * 2 + 1] = static_cast<uint8_t>(word >> 8);
        }
    }
    wr(REG_RAL0, static_cast<uint32_t>(g_mac[0]) | (static_cast<uint32_t>(g_mac[1]) << 8) |
                 (static_cast<uint32_t>(g_mac[2]) << 16) | (static_cast<uint32_t>(g_mac[3]) << 24));
    wr(REG_RAH0, static_cast<uint32_t>(g_mac[4]) | (static_cast<uint32_t>(g_mac[5]) << 8) | RAH_AV);
    for (uint32_t off = 0; off < 128U * 4U; off += 4U) {
        wr(REG_MTA + off, 0);
    }

    if (!alloc_dma()) {
        return fail("out of memory for descriptor rings");
    }

    // 5. Receive: 32 legacy descriptors, 2048-byte buffers, no promiscuous mode.
    wr(REG_RDBAL, static_cast<uint32_t>(g_rx_ring_phys & 0xFFFFFFFFULL));
    wr(REG_RDBAH, static_cast<uint32_t>(g_rx_ring_phys >> 32));
    wr(REG_RDLEN, RX_DESC_COUNT * static_cast<uint32_t>(sizeof(RxDesc)));
    wr(REG_RDH, 0);
    wr(REG_RDT, RX_DESC_COUNT - 1U);
    wr(REG_RCTL, RCTL_EN | RCTL_BAM | RCTL_SECRC);

    // 6. Transmit: 32 descriptors with their own 2048-byte buffers.
    wr(REG_TDBAL, static_cast<uint32_t>(g_tx_ring_phys & 0xFFFFFFFFULL));
    wr(REG_TDBAH, static_cast<uint32_t>(g_tx_ring_phys >> 32));
    wr(REG_TDLEN, TX_DESC_COUNT * static_cast<uint32_t>(sizeof(TxDesc)));
    wr(REG_TDH, 0);
    wr(REG_TDT, 0);
    wr(REG_TCTL, TCTL_EN | TCTL_PSP | TCTL_CT | TCTL_COLD);
    wr(REG_TIPG, TIPG_VALUE);

    g_present = true;

    // 7. Legacy INTx line, else polling only.
    const uint32_t intr = Pci::read32(pci.bus, pci.device, pci.function, Pci::REG_INTERRUPT);
    const uint8_t line = static_cast<uint8_t>(intr & 0xFFU);
    if (line >= 1 && line <= 15) {
        g_irq = line;
        if (!Acpi::share_sci_line(line, e1000_irq)) {
            Idt::register_irq_handler(line, e1000_irq);
        }
        wr(REG_IMS, IMS_RXT0 | IMS_RXO | IMS_RXDMT0 | IMS_LSC);
    } else {
        g_irq = 0;
    }

    // 8. Marker (MAC lower case with ':').
    if (g_irq != 0) {
        Serial::ok("TTOS_NET_OK nic=e1000 mac=%02x:%02x:%02x:%02x:%02x:%02x irq=%u",
                   g_mac[0], g_mac[1], g_mac[2], g_mac[3], g_mac[4], g_mac[5],
                   static_cast<unsigned>(g_irq));
    } else {
        Serial::ok("TTOS_NET_OK nic=e1000 mac=%02x:%02x:%02x:%02x:%02x:%02x irq=none",
                   g_mac[0], g_mac[1], g_mac[2], g_mac[3], g_mac[4], g_mac[5]);
    }
    return true;
}

bool E1000::present() {
    return g_present;
}

bool E1000::link_up() {
    if (!g_present) {
        return false;
    }
    return (rd(REG_STATUS) & STATUS_LU) != 0;
}

void E1000::mac(uint8_t out[6]) {
    if (!out) {
        return;
    }
    for (int i = 0; i < 6; ++i) {
        out[i] = g_mac[i];
    }
}

uint8_t E1000::irq_line() {
    return g_irq;
}

uint64_t E1000::irq_count() {
    return g_irq_count;
}

int32_t E1000::rx(uint8_t* buf, uint64_t cap) {
    if (!g_present || !buf) {
        return 0;
    }
    for (uint32_t tries = 0; tries < RX_DESC_COUNT; ++tries) {
        const uint32_t idx = g_rx_next;
        volatile RxDesc& d = g_rx_ring[idx];
        const uint8_t status = d.status;
        if ((status & RX_STATUS_DD) == 0) {
            return 0;
        }
        barrier();   // descriptor fields and buffer are valid after DD
        const uint8_t errors = d.errors;
        const uint32_t len = d.length;

        int32_t result = -1;   // -1 = dropped, look at the next descriptor
        if (errors != 0 || (status & RX_STATUS_EOP) == 0 || len == 0) {
            result = -1;
        } else if (len > cap) {
            result = TTOS_ERR_TOOBIG;
        } else {
            memcpy(buf, g_rx_buf[idx], len);
            result = static_cast<int32_t>(len);
        }

        // Recycle the descriptor and hand it back to the NIC.
        d.status = 0;
        d.errors = 0;
        d.length = 0;
        barrier();
        g_rx_next = (idx + 1U) % RX_DESC_COUNT;
        wr(REG_RDT, idx);

        if (result != -1) {
            return result;
        }
    }
    return 0;
}

int32_t E1000::tx(const uint8_t* frame, uint64_t len) {
    if (!frame || len < FRAME_MIN || len > FRAME_MAX) {
        return TTOS_ERR_INVAL;
    }
    if (!g_present) {
        return TTOS_ERR_AGAIN;
    }
    const uint32_t idx = g_tx_next;
    volatile TxDesc& d = g_tx_ring[idx];
    if (g_tx_used[idx] && (d.status & TX_STATUS_DD) == 0) {
        return TTOS_ERR_AGAIN;   // descriptor still owned by the NIC
    }
    // Keep one descriptor free: TDT == TDH means "ring empty" to the NIC.
    const uint32_t next = (idx + 1U) % TX_DESC_COUNT;
    if (next == rd(REG_TDH)) {
        return TTOS_ERR_AGAIN;
    }

    memcpy(g_tx_buf[idx], frame, static_cast<size_t>(len));
    d.addr = g_tx_buf_phys[idx];
    d.length = static_cast<uint16_t>(len);
    d.cso = 0;
    d.css = 0;
    d.special = 0;
    d.status = 0;
    d.cmd = TX_CMD_EOP | TX_CMD_IFCS | TX_CMD_RS;
    g_tx_used[idx] = true;
    barrier();
    g_tx_next = next;
    wr(REG_TDT, next);
    return 0;
}

void E1000::shutdown() {
    if (g_mmio) {
        wr(REG_IMC, 0xFFFFFFFFU);
        wr(REG_RCTL, 0);
        wr(REG_TCTL, 0);
        (void)rd(REG_ICR);
    }
    g_present = false;
    barrier();
    // Zero descriptor rings and every DMA buffer (they hold frame data).
    if (g_rx_ring_phys) {
        volatile uint64_t* p = static_cast<volatile uint64_t*>(Pmm::phys_to_virt(g_rx_ring_phys));
        for (uint64_t i = 0; i < Pmm::PAGE_SIZE / sizeof(uint64_t); ++i) {
            p[i] = 0;
        }
    }
    if (g_tx_ring_phys) {
        volatile uint64_t* p = static_cast<volatile uint64_t*>(Pmm::phys_to_virt(g_tx_ring_phys));
        for (uint64_t i = 0; i < Pmm::PAGE_SIZE / sizeof(uint64_t); ++i) {
            p[i] = 0;
        }
    }
    for (uint32_t k = 0; k < RX_BUF_PAGES; ++k) {
        if (g_rx_page_phys[k]) {
            volatile uint64_t* p = static_cast<volatile uint64_t*>(Pmm::phys_to_virt(g_rx_page_phys[k]));
            for (uint64_t i = 0; i < Pmm::PAGE_SIZE / sizeof(uint64_t); ++i) {
                p[i] = 0;
            }
        }
    }
    for (uint32_t k = 0; k < TX_BUF_PAGES; ++k) {
        if (g_tx_page_phys[k]) {
            volatile uint64_t* p = static_cast<volatile uint64_t*>(Pmm::phys_to_virt(g_tx_page_phys[k]));
            for (uint64_t i = 0; i < Pmm::PAGE_SIZE / sizeof(uint64_t); ++i) {
                p[i] = 0;
            }
        }
    }
    for (uint32_t i = 0; i < TX_DESC_COUNT; ++i) {
        g_tx_used[i] = false;
    }
    g_rx_next = 0;
    g_tx_next = 0;
}

} // namespace ttos::drivers
