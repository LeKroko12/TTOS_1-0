#pragma once

#include <stdint.h>

namespace ttos::drivers {

/**
 * @brief NIC dispatch between E1000 and legacy VirtIO-Net (spec rev 7 §5.10).
 *        Internal API of kernel_core. At most one driver is active. nic.cpp
 *        also defines the Section B functions c_net_present, c_net_link_up,
 *        c_net_rx, c_net_tx and c_net_driver (abi/kernel_rust.h).
 */
class Nic {
public:
    enum class Pref : uint8_t { AUTO = 0, E1000 = 1, VIRTIO = 2 };
    enum class Driver : uint8_t { NONE = 0, E1000 = 1, VIRTIO = 2 };

    // Boot step 8b (after Pci::init). AUTO: E1000 first, then VirtIO-Net;
    // with a preference that driver first, then the other one. Logs
    // "TTOS_NET_NONE" (warning) if no driver came up. Returns present().
    static bool init(Pref pref);

    static bool present();
    static Driver driver();
    // "e1000", "virtio" or "" (no driver).
    static const char* driver_name();
    static void mac(uint8_t out[6]);

    // Zero-trace shutdown (spec rev 7 §5.12 step 4): stops the active driver
    // and zeroes its rings and buffers. present() is false afterwards.
    static void shutdown();
};

} // namespace ttos::drivers
