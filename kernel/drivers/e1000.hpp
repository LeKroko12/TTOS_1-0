#pragma once

#include <stdint.h>

namespace ttos::drivers {

/**
 * @brief Intel 8254x (e1000) NIC driver with legacy RX/TX descriptor rings
 *        (spec rev 6 §5.8). Init at boot (pid 0, IF = 0). The frame path is
 *        exposed to Rust through the Section B functions c_net_*, which live
 *        in nic.cpp since spec rev 7 §5.10 and dispatch to the active driver.
 *        The IRQ handler only acknowledges ICR and counts (E10).
 */
class E1000 {
public:
    static constexpr uint32_t RX_DESC_COUNT = 32;
    static constexpr uint32_t TX_DESC_COUNT = 32;
    static constexpr uint32_t BUFFER_SIZE   = 2048;
    static constexpr uint32_t MMIO_SIZE     = 128U * 1024U;

    // Requires Pci::init() first. Logs "TTOS_NET_OK nic=e1000 mac=<mac> irq=<n|none>"
    // on success; failures are logged as warnings without TTOS_NET_NONE (the
    // NIC dispatcher logs that once no driver is left). Returns true if ready.
    static bool init();

    static bool present();
    static bool link_up();
    // Copies the MAC address (valid only if present()).
    static void mac(uint8_t out[6]);
    // Legacy IRQ line in use, 0 = polling only.
    static uint8_t irq_line();
    // Interrupts seen since init (diagnostics).
    static uint64_t irq_count();

    // Frame path (called via c_net_rx / c_net_tx, pid 0 or syscall context).
    static int32_t rx(uint8_t* buf, uint64_t cap);
    static int32_t tx(const uint8_t* frame, uint64_t len);

    // Zero-trace shutdown (spec rev 7 §5.8): RCTL = 0, TCTL = 0,
    // IMC = 0xFFFFFFFF, rings and buffers zeroed; present() is false afterwards.
    static void shutdown();
};

} // namespace ttos::drivers
