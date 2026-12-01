#pragma once

#include <stddef.h>
#include <stdint.h>

namespace ttos::drivers {

/**
 * @brief ATA Primary Master PIO driver and PMM-backed Stealth RAM-Disk block device.
 */
class Ata {
public:
    static constexpr size_t BLOCK_SIZE  = 4096;
    static constexpr size_t BLOCK_COUNT = 256; // 1 MiB encrypted TTFS volume

    static bool init(bool stealth_mode);
    static bool is_ready();
    static bool disk_present();
    static bool is_write_blocked();

    static bool read_block(uint64_t block_idx, uint8_t* buf_4k);
    static bool write_block(uint64_t block_idx, const uint8_t* buf_4k);
    static void zero_ram_disk();
    // Zero-trace shutdown (spec rev 7 §5.1, §5.12 step 8): zero-fills the RAM
    // copy of the block device. The disk itself is never written here.
    static void wipe();

    static uint64_t blocked_write_attempts();

private:
    static bool probe_primary_master();
    static bool ata_read_sectors(uint32_t lba, uint8_t count, uint8_t* data);
    static bool ata_write_sectors(uint32_t lba, uint8_t count, const uint8_t* data);

    static uint8_t* ram_disk_;
    static bool ready_;
    static bool disk_present_;
    static bool write_blocked_;
    static uint64_t blocked_writes_;
};

} // namespace ttos::drivers

extern "C" {
bool c_block_read(uint64_t block_idx, uint8_t* buf_4k);
bool c_block_write(uint64_t block_idx, const uint8_t* buf_4k);
}
