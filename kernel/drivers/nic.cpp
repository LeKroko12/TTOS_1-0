#include "drivers/nic.hpp"
#include "drivers/e1000.hpp"
#include "drivers/serial.hpp"
#include "drivers/virtio_net.hpp"
#include "ttos/abi/kernel_rust.h"

/*
 * TTOS 1.0 - NIC dispatch (spec rev 7 §5.10) and the Section B network
 * functions (abi/kernel_rust.h). c_net_present/link_up/rx/tx keep the
 * semantics of spec rev 6 §5.8 byte for byte; they forward to the active
 * driver. Without a driver: present/link false, rx 0, tx AGAIN (INVAL for an
 * invalid frame), exactly as the E1000 path behaved without a NIC.
 */

namespace ttos::drivers {

namespace {

Nic::Driver g_driver = Nic::Driver::NONE;

bool try_driver(Nic::Driver d) {
    if (d == Nic::Driver::E1000) {
        if (E1000::init()) {
            g_driver = Nic::Driver::E1000;
            return true;
        }
        return false;
    }
    if (d == Nic::Driver::VIRTIO) {
        if (VirtioNet::init()) {
            g_driver = Nic::Driver::VIRTIO;
            return true;
        }
        return false;
    }
    return false;
}

} // namespace

bool Nic::init(Pref pref) {
    g_driver = Driver::NONE;
    const Driver first = (pref == Pref::VIRTIO) ? Driver::VIRTIO : Driver::E1000;
    const Driver second = (first == Driver::E1000) ? Driver::VIRTIO : Driver::E1000;
    if (!try_driver(first) && !try_driver(second)) {
        Serial::warn("TTOS_NET_NONE (no supported NIC)");
        return false;
    }
    return true;
}

bool Nic::present() {
    switch (g_driver) {
        case Driver::E1000:  return E1000::present();
        case Driver::VIRTIO: return VirtioNet::present();
        default:             return false;
    }
}

Nic::Driver Nic::driver() {
    return g_driver;
}

const char* Nic::driver_name() {
    switch (g_driver) {
        case Driver::E1000:  return "e1000";
        case Driver::VIRTIO: return "virtio";
        default:             return "";
    }
}

void Nic::mac(uint8_t out[6]) {
    if (!out) {
        return;
    }
    switch (g_driver) {
        case Driver::E1000:  E1000::mac(out); break;
        case Driver::VIRTIO: VirtioNet::mac(out); break;
        default:
            for (int i = 0; i < 6; ++i) {
                out[i] = 0;
            }
            break;
    }
}

void Nic::shutdown() {
    switch (g_driver) {
        case Driver::E1000:  E1000::shutdown(); break;
        case Driver::VIRTIO: VirtioNet::shutdown(); break;
        default:             break;
    }
}

} // namespace ttos::drivers

// ---- Section B: NIC (spec rev 6 §5.8, rev 7 §5.10, abi/kernel_rust.h) -----------

namespace {

constexpr size_t FRAME_MIN = 14;
constexpr size_t FRAME_MAX = 1514;

} // namespace

using ttos::drivers::E1000;
using ttos::drivers::Nic;
using ttos::drivers::VirtioNet;

extern "C" bool c_net_present(void) {
    return Nic::present();
}

extern "C" bool c_net_link_up(void) {
    switch (Nic::driver()) {
        case Nic::Driver::E1000:  return E1000::link_up();
        case Nic::Driver::VIRTIO: return VirtioNet::link_up();
        default:                  return false;
    }
}

extern "C" int32_t c_net_rx(uint8_t* buf, size_t cap) {
    switch (Nic::driver()) {
        case Nic::Driver::E1000:  return E1000::rx(buf, static_cast<uint64_t>(cap));
        case Nic::Driver::VIRTIO: return VirtioNet::rx(buf, static_cast<uint64_t>(cap));
        default:                  return 0;
    }
}

extern "C" int32_t c_net_tx(const uint8_t* frame, size_t len) {
    switch (Nic::driver()) {
        case Nic::Driver::E1000:  return E1000::tx(frame, static_cast<uint64_t>(len));
        case Nic::Driver::VIRTIO: return VirtioNet::tx(frame, static_cast<uint64_t>(len));
        default:
            if (!frame || len < FRAME_MIN || len > FRAME_MAX) {
                return TTOS_ERR_INVAL;
            }
            return TTOS_ERR_AGAIN;
    }
}

extern "C" size_t c_net_driver(uint8_t* out, size_t cap) {
    const char* name = Nic::driver_name();
    size_t len = 0;
    while (name[len] != '\0') {
        ++len;
    }
    if (!out) {
        return len;
    }
    const size_t n = len < cap ? len : cap;
    for (size_t i = 0; i < n; ++i) {
        out[i] = static_cast<uint8_t>(name[i]);
    }
    return n;
}
