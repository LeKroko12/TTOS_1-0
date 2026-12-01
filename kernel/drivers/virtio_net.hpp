#pragma once

#include <stdint.h>

namespace ttos::drivers {

/**
 * @brief Legacy VirtIO-Net driver (virtio 0.9.5, PCI 1AF4:1000, subsystem 1,
 *        I/O BAR0), spec rev 7 §5.10. Internal API of kernel_core, used by
 *        the NIC dispatcher (nic.cpp). Init at boot (pid 0, IF = 0).
 *
 * Queue 0 = RX (64 buffers), queue 1 = TX (32 buffers), 2048 bytes each with
 * the 10-byte legacy virtio_net_hdr in front of the frame. Rings and buffers
 * come from the PMM (physically contiguous, zeroed) and are accessed through
 * the HHDM; nothing is mapped into ring 3. The IRQ handler only reads the
 * ISR status register (acknowledge) and counts (E10).
 */
class VirtioNet {
public:
    static constexpr uint32_t RX_BUFFERS  = 64;
    static constexpr uint32_t TX_BUFFERS  = 32;
    static constexpr uint32_t BUFFER_SIZE = 2048;
    static constexpr uint32_t HEADER_SIZE = 10;     // legacy virtio_net_hdr
    static constexpr uint32_t QUEUE_MAX   = 1024;

    // Requires Pci::init() first. Logs "TTOS_NET_OK nic=virtio mac=<mac>
    // irq=<n|none>" on success; failures are warnings without TTOS_NET_NONE.
    static bool init();

    static bool present();
    // STATUS feature: bit 0 (LINK_UP) of the status field, otherwise true.
    static bool link_up();
    static void mac(uint8_t out[6]);
    static uint8_t irq_line();
    static uint64_t irq_count();

    // Frame path (via c_net_rx / c_net_tx, pid 0 or syscall context).
    // rx: frame length, 0 = nothing pending, TTOS_ERR_TOOBIG (frame dropped).
    static int32_t rx(uint8_t* buf, uint64_t cap);
    // tx: 0, TTOS_ERR_INVAL (len outside 14..1514), TTOS_ERR_AGAIN (no buffer).
    static int32_t tx(const uint8_t* frame, uint64_t len);

    // Zero-trace shutdown: device reset (status 0), rings and buffers zeroed.
    static void shutdown();
};

} // namespace ttos::drivers
