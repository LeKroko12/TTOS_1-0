#pragma once

#include <stdint.h>

namespace ttos::drivers {

// Location and identity of one PCI function.
struct PciAddress {
    uint8_t  bus;
    uint8_t  device;
    uint8_t  function;
    uint8_t  _pad;
    uint16_t vendor_id;
    uint16_t device_id;
};

/**
 * @brief PCI configuration access via mechanism #1 (ports 0xCF8/0xCFC) and a
 *        boot-time bus scan for the supported NICs: E1000 (spec rev 6 §5.8)
 *        and legacy VirtIO-Net (spec rev 7 §5.10). Internal API of
 *        kernel_core, used by the NIC drivers. 32-bit accesses only.
 */
class Pci {
public:
    static constexpr uint16_t CONFIG_ADDRESS = 0xCF8;
    static constexpr uint16_t CONFIG_DATA    = 0xCFC;

    static constexpr uint16_t VENDOR_INTEL      = 0x8086;
    static constexpr uint16_t DEVICE_82540EM    = 0x100E;   // QEMU default e1000
    static constexpr uint16_t DEVICE_82545EM    = 0x100F;
    static constexpr uint16_t VENDOR_VIRTIO     = 0x1AF4;
    static constexpr uint16_t DEVICE_VIRTIO_NET = 0x1000;   // legacy/transitional
    static constexpr uint16_t SUBSYS_VIRTIO_NET = 1;        // virtio device type: network

    // Config space offsets
    static constexpr uint8_t REG_VENDOR_DEVICE  = 0x00;
    static constexpr uint8_t REG_COMMAND_STATUS = 0x04;
    static constexpr uint8_t REG_HEADER_TYPE    = 0x0C;   // byte 2 of this dword
    static constexpr uint8_t REG_BAR0           = 0x10;
    static constexpr uint8_t REG_BAR1           = 0x14;
    static constexpr uint8_t REG_SUBSYSTEM      = 0x2C;   // vendor (low), id (high)
    static constexpr uint8_t REG_INTERRUPT      = 0x3C;   // byte 0 = interrupt line

    // Command register bits
    static constexpr uint16_t CMD_IO_SPACE      = (1U << 0);
    static constexpr uint16_t CMD_MEMORY_SPACE  = (1U << 1);
    static constexpr uint16_t CMD_BUS_MASTER    = (1U << 2);
    static constexpr uint16_t CMD_INTX_DISABLE  = (1U << 10);

    // Scans bus 0-255, device 0-31, function 0 (1-7 only for multi-function
    // devices) and remembers the first Intel 82540EM/82545EM and the first
    // VirtIO-Net function (1AF4:1000, subsystem id 1). Returns true if at
    // least one supported NIC was found. Safe to call more than once (rescans).
    static bool init();

    // Number of functions seen during the last scan.
    static uint32_t device_count();

    // First E1000 found by init(); false if none.
    static bool find_e1000(PciAddress* out);
    // First legacy VirtIO-Net function found by init(); false if none.
    static bool find_virtio_net(PciAddress* out);

    static uint32_t read32(uint8_t bus, uint8_t device, uint8_t function, uint8_t offset);
    static void     write32(uint8_t bus, uint8_t device, uint8_t function, uint8_t offset,
                            uint32_t value);

private:
    static void probe_function(uint8_t bus, uint8_t device, uint8_t function);

    static PciAddress e1000_;
    static bool       e1000_found_;
    static PciAddress virtio_net_;
    static bool       virtio_net_found_;
    static uint32_t   device_count_;
};

} // namespace ttos::drivers
