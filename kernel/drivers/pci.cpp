#include "drivers/pci.hpp"
#include "arch/x86_64/io.hpp"

namespace ttos::drivers {

using namespace ttos::arch;

PciAddress Pci::e1000_ = {0, 0, 0, 0, 0, 0};
bool Pci::e1000_found_ = false;
uint32_t Pci::device_count_ = 0;

namespace {

inline uint32_t config_address(uint8_t bus, uint8_t device, uint8_t function, uint8_t offset) {
    return (1U << 31) |
           (static_cast<uint32_t>(bus) << 16) |
           (static_cast<uint32_t>(device & 0x1FU) << 11) |
           (static_cast<uint32_t>(function & 0x07U) << 8) |
           (static_cast<uint32_t>(offset) & 0xFCU);
}

} // namespace

uint32_t Pci::read32(uint8_t bus, uint8_t device, uint8_t function, uint8_t offset) {
    outl(CONFIG_ADDRESS, config_address(bus, device, function, offset));
    return inl(CONFIG_DATA);
}

void Pci::write32(uint8_t bus, uint8_t device, uint8_t function, uint8_t offset, uint32_t value) {
    outl(CONFIG_ADDRESS, config_address(bus, device, function, offset));
    outl(CONFIG_DATA, value);
}

void Pci::probe_function(uint8_t bus, uint8_t device, uint8_t function) {
    const uint32_t id = read32(bus, device, function, REG_VENDOR_DEVICE);
    const uint16_t vendor = static_cast<uint16_t>(id & 0xFFFFU);
    if (vendor == 0xFFFFU) {
        return;
    }
    ++device_count_;
    const uint16_t dev_id = static_cast<uint16_t>(id >> 16);
    if (!e1000_found_ && vendor == VENDOR_INTEL &&
        (dev_id == DEVICE_82540EM || dev_id == DEVICE_82545EM)) {
        e1000_.bus = bus;
        e1000_.device = device;
        e1000_.function = function;
        e1000_._pad = 0;
        e1000_.vendor_id = vendor;
        e1000_.device_id = dev_id;
        e1000_found_ = true;
    }
}

bool Pci::init() {
    e1000_found_ = false;
    device_count_ = 0;
    for (uint32_t bus = 0; bus < 256; ++bus) {
        for (uint8_t dev = 0; dev < 32; ++dev) {
            const uint8_t b = static_cast<uint8_t>(bus);
            const uint32_t id = read32(b, dev, 0, REG_VENDOR_DEVICE);
            if ((id & 0xFFFFU) == 0xFFFFU) {
                continue;
            }
            probe_function(b, dev, 0);
            const uint32_t hdr = read32(b, dev, 0, REG_HEADER_TYPE);
            const uint8_t header_type = static_cast<uint8_t>((hdr >> 16) & 0xFFU);
            if ((header_type & 0x80U) != 0) {
                for (uint8_t fn = 1; fn < 8; ++fn) {
                    probe_function(b, dev, fn);
                }
            }
        }
    }
    return e1000_found_;
}

uint32_t Pci::device_count() {
    return device_count_;
}

bool Pci::find_e1000(PciAddress* out) {
    if (!e1000_found_) {
        return false;
    }
    if (out) {
        *out = e1000_;
    }
    return true;
}

} // namespace ttos::drivers
