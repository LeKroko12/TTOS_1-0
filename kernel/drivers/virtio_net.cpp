#include "drivers/virtio_net.hpp"
#include "drivers/acpi.hpp"
#include "drivers/pci.hpp"
#include "drivers/serial.hpp"
#include "arch/x86_64/idt.hpp"
#include "arch/x86_64/io.hpp"
#include "mm/pmm.hpp"
#include "ttos/abi/kernel_rust.h"

extern "C" void* memcpy(void* dst, const void* src, size_t n);

/*
 * TTOS 1.0 - Legacy VirtIO-Net (virtio 0.9.5) over the I/O BAR
 * (spec rev 7 §5.10). No MSI-X, no modern capabilities, no offloads,
 * no MRG_RXBUF.
 */

namespace ttos::drivers {

using namespace ttos::arch;
using ttos::mm::Pmm;

namespace {

// ---- Legacy register layout (I/O, relative to BAR0) -------------------------
constexpr uint16_t REG_DEVICE_FEATURES = 0x00;   // 32
constexpr uint16_t REG_GUEST_FEATURES  = 0x04;   // 32
constexpr uint16_t REG_QUEUE_PFN       = 0x08;   // 32
constexpr uint16_t REG_QUEUE_SIZE      = 0x0C;   // 16
constexpr uint16_t REG_QUEUE_SELECT    = 0x0E;   // 16
constexpr uint16_t REG_QUEUE_NOTIFY    = 0x10;   // 16
constexpr uint16_t REG_DEVICE_STATUS   = 0x12;   // 8
constexpr uint16_t REG_ISR_STATUS      = 0x13;   // 8, read acknowledges
constexpr uint16_t REG_CONFIG_MAC      = 0x14;   // 6 bytes
constexpr uint16_t REG_CONFIG_STATUS   = 0x1A;   // 16

constexpr uint8_t STATUS_ACKNOWLEDGE = 1;
constexpr uint8_t STATUS_DRIVER      = 2;
constexpr uint8_t STATUS_DRIVER_OK   = 4;
constexpr uint8_t STATUS_FAILED      = 128;

constexpr uint32_t FEATURE_MAC    = (1U << 5);
constexpr uint32_t FEATURE_STATUS = (1U << 16);
constexpr uint16_t NET_S_LINK_UP  = 1;

constexpr uint16_t DESC_F_WRITE = 2;
constexpr uint64_t QUEUE_ALIGN  = 4096;

constexpr uint16_t QUEUE_RX = 0;
constexpr uint16_t QUEUE_TX = 1;

constexpr uint64_t FRAME_MIN = 14;
constexpr uint64_t FRAME_MAX = 1514;
constexpr uint32_t RX_LEN_MIN = VirtioNet::HEADER_SIZE + 14U;     // 24
constexpr uint32_t RX_LEN_MAX = VirtioNet::HEADER_SIZE + 1514U;   // 1524

struct [[gnu::packed]] VirtqDesc {
    uint64_t addr;
    uint32_t len;
    uint16_t flags;
    uint16_t next;
};
static_assert(sizeof(VirtqDesc) == 16, "VirtqDesc must be 16 bytes");

struct [[gnu::packed]] VirtqUsedElem {
    uint32_t id;
    uint32_t len;
};
static_assert(sizeof(VirtqUsedElem) == 8, "VirtqUsedElem must be 8 bytes");

// One legacy virtqueue: descriptor table, avail ring (flags, idx, ring[N]),
// used ring (flags, idx, ring[N]) at the next 4096-byte boundary.
struct Queue {
    uint16_t size;              // N from the device
    uint16_t buffers;           // descriptors in use (= buffers)
    uint64_t ring_phys;
    uint64_t ring_pages;
    uint64_t buf_phys;
    uint64_t buf_pages;
    volatile VirtqDesc* desc;
    volatile uint16_t* avail_flags;
    volatile uint16_t* avail_idx;
    volatile uint16_t* avail_ring;
    volatile uint16_t* used_flags;
    volatile uint16_t* used_idx;
    volatile VirtqUsedElem* used_ring;
    uint16_t avail_shadow;      // next avail index we publish
    uint16_t last_used;         // last used index we consumed
};

// ---- Driver state (plain data, no constructors) ------------------------------
bool     g_present = false;
uint16_t g_io = 0;
uint8_t  g_mac[6] = {0, 0, 0, 0, 0, 0};
uint8_t  g_irq = 0;
bool     g_has_status = false;
volatile uint64_t g_irq_count = 0;
Queue    g_rxq;
Queue    g_txq;
bool     g_tx_busy[VirtioNet::TX_BUFFERS];

inline void barrier() {
    asm volatile("" ::: "memory");
}

inline uint8_t io_in8(uint16_t reg) { return inb(static_cast<uint16_t>(g_io + reg)); }
inline uint16_t io_in16(uint16_t reg) { return inw(static_cast<uint16_t>(g_io + reg)); }
inline uint32_t io_in32(uint16_t reg) { return inl(static_cast<uint16_t>(g_io + reg)); }
inline void io_out8(uint16_t reg, uint8_t v) { outb(static_cast<uint16_t>(g_io + reg), v); }
inline void io_out16(uint16_t reg, uint16_t v) { outw(static_cast<uint16_t>(g_io + reg), v); }
inline void io_out32(uint16_t reg, uint32_t v) { outl(static_cast<uint16_t>(g_io + reg), v); }

inline uint64_t align_up(uint64_t v, uint64_t a) {
    return (v + a - 1ULL) & ~(a - 1ULL);
}

void zero_phys(uint64_t phys, uint64_t pages) {
    if (phys == 0) {
        return;
    }
    volatile uint64_t* p = static_cast<volatile uint64_t*>(Pmm::phys_to_virt(phys));
    const uint64_t n = pages * (Pmm::PAGE_SIZE / sizeof(uint64_t));
    for (uint64_t i = 0; i < n; ++i) {
        p[i] = 0;
    }
}

void reset_queue_struct(Queue& q) {
    q.size = 0;
    q.buffers = 0;
    q.ring_phys = 0;
    q.ring_pages = 0;
    q.buf_phys = 0;
    q.buf_pages = 0;
    q.desc = nullptr;
    q.avail_flags = nullptr;
    q.avail_idx = nullptr;
    q.avail_ring = nullptr;
    q.used_flags = nullptr;
    q.used_idx = nullptr;
    q.used_ring = nullptr;
    q.avail_shadow = 0;
    q.last_used = 0;
}

void free_queue(Queue& q) {
    if (q.ring_phys) {
        Pmm::free_pages(q.ring_phys, static_cast<size_t>(q.ring_pages));
    }
    if (q.buf_phys) {
        Pmm::free_pages(q.buf_phys, static_cast<size_t>(q.buf_pages));
    }
    reset_queue_struct(q);
}

inline uint8_t* buffer_virt(const Queue& q, uint32_t idx) {
    return static_cast<uint8_t*>(Pmm::phys_to_virt(q.buf_phys)) +
           static_cast<uint64_t>(idx) * VirtioNet::BUFFER_SIZE;
}

inline uint64_t buffer_phys(const Queue& q, uint32_t idx) {
    return q.buf_phys + static_cast<uint64_t>(idx) * VirtioNet::BUFFER_SIZE;
}

// Selects queue `index`, allocates the legacy ring layout and `want`
// buffers, and hands the PFN to the device. Returns false on error.
bool setup_queue(Queue& q, uint16_t index, uint32_t want) {
    reset_queue_struct(q);
    io_out16(REG_QUEUE_SELECT, index);
    const uint16_t n = io_in16(REG_QUEUE_SIZE);
    if (n == 0 || n > VirtioNet::QUEUE_MAX) {
        return false;
    }
    const uint64_t part1 = align_up(16ULL * n + 6ULL + 2ULL * n, QUEUE_ALIGN);
    const uint64_t part2 = align_up(6ULL + 8ULL * n, QUEUE_ALIGN);
    q.ring_pages = (part1 + part2) / Pmm::PAGE_SIZE;
    q.ring_phys = Pmm::alloc_pages(static_cast<size_t>(q.ring_pages));   // zeroed
    if (q.ring_phys == 0) {
        return false;
    }
    q.size = n;
    q.buffers = static_cast<uint16_t>(want < n ? want : n);
    q.buf_pages = align_up(static_cast<uint64_t>(q.buffers) * VirtioNet::BUFFER_SIZE,
                           Pmm::PAGE_SIZE) / Pmm::PAGE_SIZE;
    q.buf_phys = Pmm::alloc_pages(static_cast<size_t>(q.buf_pages));     // zeroed
    if (q.buf_phys == 0) {
        free_queue(q);
        return false;
    }

    uint8_t* base = static_cast<uint8_t*>(Pmm::phys_to_virt(q.ring_phys));
    q.desc = reinterpret_cast<volatile VirtqDesc*>(base);
    q.avail_flags = reinterpret_cast<volatile uint16_t*>(base + 16ULL * n);
    q.avail_idx = q.avail_flags + 1;
    q.avail_ring = q.avail_flags + 2;
    q.used_flags = reinterpret_cast<volatile uint16_t*>(base + part1);
    q.used_idx = q.used_flags + 1;
    q.used_ring = reinterpret_cast<volatile VirtqUsedElem*>(base + part1 + 4);
    q.avail_shadow = 0;
    q.last_used = 0;

    io_out32(REG_QUEUE_PFN, static_cast<uint32_t>(q.ring_phys >> 12));
    return true;
}

void virtio_irq(InterruptFrame* frame) {
    (void)frame;
    // Reading the ISR status register acknowledges and deasserts INTx.
    // No ring processing in IRQ context (spec rev 7 E10).
    if (g_io != 0) {
        (void)io_in8(REG_ISR_STATUS);
    }
    g_irq_count = g_irq_count + 1;
}

bool fail(const char* why, bool device_touched) {
    Serial::warn("virtio-net: %s", why);
    if (device_touched && g_io != 0) {
        io_out8(REG_DEVICE_STATUS, STATUS_FAILED);
    }
    free_queue(g_rxq);
    free_queue(g_txq);
    g_present = false;
    g_irq = 0;
    return false;
}

// Puts descriptor `id` into the avail ring of `q` (index update after a
// compiler barrier; x86 TSO keeps the stores ordered).
inline void publish(Queue& q, uint16_t id) {
    q.avail_ring[q.avail_shadow % q.size] = id;
    barrier();
    q.avail_shadow = static_cast<uint16_t>(q.avail_shadow + 1U);
    *q.avail_idx = q.avail_shadow;
}

// Returns finished TX buffers to the free pool.
void reclaim_tx() {
    while (true) {
        const uint16_t used = *g_txq.used_idx;
        barrier();
        if (used == g_txq.last_used) {
            break;
        }
        const uint32_t id = g_txq.used_ring[g_txq.last_used % g_txq.size].id;
        if (id < g_txq.buffers) {
            g_tx_busy[id] = false;
        }
        g_txq.last_used = static_cast<uint16_t>(g_txq.last_used + 1U);
    }
}

} // namespace

bool VirtioNet::init() {
    g_present = false;
    g_io = 0;
    g_irq = 0;
    g_irq_count = 0;
    g_has_status = false;
    reset_queue_struct(g_rxq);
    reset_queue_struct(g_txq);

    PciAddress pci{};
    if (!Pci::find_virtio_net(&pci)) {
        Serial::info("virtio-net: no device on PCI");
        return false;
    }

    // 1. BAR0 must be an I/O BAR.
    const uint32_t bar0 = Pci::read32(pci.bus, pci.device, pci.function, Pci::REG_BAR0);
    if ((bar0 & 0x1U) == 0) {
        return fail("BAR0 is not an I/O BAR", false);
    }
    const uint32_t io_base = bar0 & ~0x3U;
    if (io_base == 0 || io_base > 0xFFFFU) {
        return fail("BAR0 not assigned", false);
    }

    // 2. I/O space + bus master on, INTx enabled (status half written as 0).
    uint32_t cmd = Pci::read32(pci.bus, pci.device, pci.function, Pci::REG_COMMAND_STATUS) & 0xFFFFU;
    cmd |= Pci::CMD_IO_SPACE | Pci::CMD_BUS_MASTER;
    cmd &= ~static_cast<uint32_t>(Pci::CMD_INTX_DISABLE);
    Pci::write32(pci.bus, pci.device, pci.function, Pci::REG_COMMAND_STATUS, cmd);
    g_io = static_cast<uint16_t>(io_base);

    // 3. Reset, ACKNOWLEDGE, DRIVER, feature negotiation.
    io_out8(REG_DEVICE_STATUS, 0);
    io_out8(REG_DEVICE_STATUS, STATUS_ACKNOWLEDGE);
    io_out8(REG_DEVICE_STATUS, STATUS_ACKNOWLEDGE | STATUS_DRIVER);
    const uint32_t features = io_in32(REG_DEVICE_FEATURES);
    if ((features & FEATURE_MAC) == 0) {
        return fail("device offers no MAC feature", true);
    }
    uint32_t guest = FEATURE_MAC;
    if ((features & FEATURE_STATUS) != 0) {
        guest |= FEATURE_STATUS;
        g_has_status = true;
    }
    io_out32(REG_GUEST_FEATURES, guest);

    // 4. Queues: 0 = RX, 1 = TX.
    if (!setup_queue(g_rxq, QUEUE_RX, RX_BUFFERS)) {
        return fail("RX queue setup failed", true);
    }
    if (!setup_queue(g_txq, QUEUE_TX, TX_BUFFERS)) {
        return fail("TX queue setup failed", true);
    }

    // 5. RX: every buffer device-writable and available.
    for (uint32_t i = 0; i < g_rxq.buffers; ++i) {
        g_rxq.desc[i].addr = buffer_phys(g_rxq, i);
        g_rxq.desc[i].len = BUFFER_SIZE;
        g_rxq.desc[i].flags = DESC_F_WRITE;
        g_rxq.desc[i].next = 0;
        g_rxq.avail_ring[i] = static_cast<uint16_t>(i);
    }
    barrier();
    g_rxq.avail_shadow = g_rxq.buffers;
    *g_rxq.avail_idx = g_rxq.avail_shadow;

    // TX: descriptors are bound 1:1 to their buffers.
    for (uint32_t i = 0; i < g_txq.buffers; ++i) {
        g_txq.desc[i].addr = buffer_phys(g_txq, i);
        g_txq.desc[i].len = 0;
        g_txq.desc[i].flags = 0;
        g_txq.desc[i].next = 0;
    }
    for (uint32_t i = 0; i < TX_BUFFERS; ++i) {
        g_tx_busy[i] = false;
    }

    // 6. MAC from the device configuration.
    for (uint16_t i = 0; i < 6; ++i) {
        g_mac[i] = io_in8(static_cast<uint16_t>(REG_CONFIG_MAC + i));
    }

    // 7. DRIVER_OK, then hand the RX buffers to the device.
    io_out8(REG_DEVICE_STATUS, STATUS_ACKNOWLEDGE | STATUS_DRIVER | STATUS_DRIVER_OK);
    barrier();
    io_out16(REG_QUEUE_NOTIFY, QUEUE_RX);
    g_present = true;

    // 8. Legacy INTx line, else polling only.
    const uint32_t intr = Pci::read32(pci.bus, pci.device, pci.function, Pci::REG_INTERRUPT);
    const uint8_t line = static_cast<uint8_t>(intr & 0xFFU);
    if (line >= 1 && line <= 15) {
        g_irq = line;
        (void)io_in8(REG_ISR_STATUS);
        if (!Acpi::share_sci_line(line, virtio_irq)) {
            Idt::register_irq_handler(line, virtio_irq);
        }
    } else {
        g_irq = 0;
    }

    // 9. Marker (MAC lower case with ':').
    if (g_irq != 0) {
        Serial::ok("TTOS_NET_OK nic=virtio mac=%02x:%02x:%02x:%02x:%02x:%02x irq=%u",
                   g_mac[0], g_mac[1], g_mac[2], g_mac[3], g_mac[4], g_mac[5],
                   static_cast<unsigned>(g_irq));
    } else {
        Serial::ok("TTOS_NET_OK nic=virtio mac=%02x:%02x:%02x:%02x:%02x:%02x irq=none",
                   g_mac[0], g_mac[1], g_mac[2], g_mac[3], g_mac[4], g_mac[5]);
    }
    return true;
}

bool VirtioNet::present() {
    return g_present;
}

bool VirtioNet::link_up() {
    if (!g_present) {
        return false;
    }
    if (!g_has_status) {
        return true;
    }
    return (io_in16(REG_CONFIG_STATUS) & NET_S_LINK_UP) != 0;
}

void VirtioNet::mac(uint8_t out[6]) {
    if (!out) {
        return;
    }
    for (int i = 0; i < 6; ++i) {
        out[i] = g_mac[i];
    }
}

uint8_t VirtioNet::irq_line() {
    return g_irq;
}

uint64_t VirtioNet::irq_count() {
    return g_irq_count;
}

int32_t VirtioNet::rx(uint8_t* buf, uint64_t cap) {
    if (!g_present || !buf) {
        return 0;
    }
    bool requeued = false;
    int32_t result = 0;
    for (uint32_t tries = 0; tries < g_rxq.buffers; ++tries) {
        const uint16_t used = *g_rxq.used_idx;
        barrier();   // the used element and the buffer are valid after idx
        if (used == g_rxq.last_used) {
            break;
        }
        const volatile VirtqUsedElem& e = g_rxq.used_ring[g_rxq.last_used % g_rxq.size];
        const uint32_t id = e.id;
        const uint32_t len = e.len;
        g_rxq.last_used = static_cast<uint16_t>(g_rxq.last_used + 1U);
        if (id >= g_rxq.buffers) {
            continue;   // corrupt element: nothing to recycle
        }

        int32_t r = -1;   // -1 = dropped, look at the next element
        if (len < RX_LEN_MIN || len > RX_LEN_MAX) {
            r = -1;
        } else if (len - HEADER_SIZE > cap) {
            r = TTOS_ERR_TOOBIG;
        } else {
            memcpy(buf, buffer_virt(g_rxq, id) + HEADER_SIZE, len - HEADER_SIZE);
            r = static_cast<int32_t>(len - HEADER_SIZE);
        }

        // Hand the buffer straight back to the device.
        g_rxq.desc[id].addr = buffer_phys(g_rxq, id);
        g_rxq.desc[id].len = BUFFER_SIZE;
        g_rxq.desc[id].flags = DESC_F_WRITE;
        g_rxq.desc[id].next = 0;
        publish(g_rxq, static_cast<uint16_t>(id));
        requeued = true;

        if (r != -1) {
            result = r;
            break;
        }
    }
    if (requeued) {
        barrier();
        io_out16(REG_QUEUE_NOTIFY, QUEUE_RX);   // at most once per call
    }
    return result;
}

int32_t VirtioNet::tx(const uint8_t* frame, uint64_t len) {
    if (!frame || len < FRAME_MIN || len > FRAME_MAX) {
        return TTOS_ERR_INVAL;
    }
    if (!g_present) {
        return TTOS_ERR_AGAIN;
    }
    reclaim_tx();
    uint32_t id = g_txq.buffers;
    for (uint32_t i = 0; i < g_txq.buffers; ++i) {
        if (!g_tx_busy[i]) {
            id = i;
            break;
        }
    }
    if (id >= g_txq.buffers) {
        return TTOS_ERR_AGAIN;
    }

    uint8_t* dst = buffer_virt(g_txq, id);
    for (uint32_t i = 0; i < HEADER_SIZE; ++i) {
        dst[i] = 0;   // virtio_net_hdr: no offloads
    }
    memcpy(dst + HEADER_SIZE, frame, static_cast<size_t>(len));
    g_txq.desc[id].addr = buffer_phys(g_txq, id);
    g_txq.desc[id].len = static_cast<uint32_t>(HEADER_SIZE + len);
    g_txq.desc[id].flags = 0;
    g_txq.desc[id].next = 0;
    g_tx_busy[id] = true;
    publish(g_txq, static_cast<uint16_t>(id));
    barrier();
    io_out16(REG_QUEUE_NOTIFY, QUEUE_TX);
    return 0;
}

void VirtioNet::shutdown() {
    if (g_io != 0) {
        io_out8(REG_DEVICE_STATUS, 0);   // reset: the device stops all DMA
    }
    g_present = false;
    barrier();
    zero_phys(g_rxq.ring_phys, g_rxq.ring_pages);
    zero_phys(g_rxq.buf_phys, g_rxq.buf_pages);
    zero_phys(g_txq.ring_phys, g_txq.ring_pages);
    zero_phys(g_txq.buf_phys, g_txq.buf_pages);
    for (uint32_t i = 0; i < TX_BUFFERS; ++i) {
        g_tx_busy[i] = false;
    }
    g_rxq.avail_shadow = 0;
    g_rxq.last_used = 0;
    g_txq.avail_shadow = 0;
    g_txq.last_used = 0;
}

} // namespace ttos::drivers
