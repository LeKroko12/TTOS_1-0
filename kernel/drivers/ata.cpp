#include "drivers/ata.hpp"
#include "arch/x86_64/io.hpp"
#include "mm/pmm.hpp"

namespace ttos::drivers {

using namespace ttos::arch;
using ttos::mm::Pmm;

uint8_t* Ata::ram_disk_ = nullptr;
bool Ata::ready_ = false;
bool Ata::disk_present_ = false;
bool Ata::write_blocked_ = false;
uint64_t Ata::blocked_writes_ = 0;

namespace {

constexpr uint16_t ATA_DATA       = 0x1F0;
constexpr uint16_t ATA_SECT_CNT   = 0x1F2;
constexpr uint16_t ATA_LBA_LOW    = 0x1F3;
constexpr uint16_t ATA_LBA_MID    = 0x1F4;
constexpr uint16_t ATA_LBA_HIGH   = 0x1F5;
constexpr uint16_t ATA_DRIVE_SEL  = 0x1F6;
constexpr uint16_t ATA_STATUS_CMD = 0x1F7;
constexpr uint16_t ATA_ALT_STATUS = 0x3F6;

constexpr uint8_t ATA_SR_BSY  = 0x80;
constexpr uint8_t ATA_SR_DRQ  = 0x08;
constexpr uint8_t ATA_SR_ERR  = 0x01;
constexpr uint8_t ATA_CMD_IDENTIFY = 0xEC;
constexpr uint8_t ATA_CMD_READ     = 0x20;
constexpr uint8_t ATA_CMD_WRITE    = 0x30;
constexpr uint8_t ATA_CMD_FLUSH    = 0xE7;

bool ata_wait_not_busy() {
    for (uint32_t i = 0; i < 100000U; ++i) {
        uint8_t st = inb(ATA_STATUS_CMD);
        if ((st & ATA_SR_BSY) == 0) {
            return true;
        }
    }
    return false;
}

bool ata_wait_drq() {
    for (uint32_t i = 0; i < 100000U; ++i) {
        uint8_t st = inb(ATA_STATUS_CMD);
        if (st & ATA_SR_ERR) {
            return false;
        }
        if ((st & ATA_SR_BSY) == 0 && (st & ATA_SR_DRQ) != 0) {
            return true;
        }
    }
    return false;
}

} // namespace

bool Ata::probe_primary_master() {
    outb(ATA_DRIVE_SEL, 0xA0);
    io_wait();
    outb(ATA_SECT_CNT, 0);
    outb(ATA_LBA_LOW, 0);
    outb(ATA_LBA_MID, 0);
    outb(ATA_LBA_HIGH, 0);
    outb(ATA_STATUS_CMD, ATA_CMD_IDENTIFY);
    io_wait();

    uint8_t status = inb(ATA_STATUS_CMD);
    if (status == 0x00 || status == 0xFF) {
        return false;
    }

    if (!ata_wait_not_busy()) {
        return false;
    }

    // Reject ATAPI / non-ATA devices (e.g., optical CD-ROM drives)
    if (inb(ATA_LBA_MID) != 0 || inb(ATA_LBA_HIGH) != 0) {
        return false;
    }

    if (!ata_wait_drq()) {
        return false;
    }

    for (int i = 0; i < 256; ++i) {
        (void)inw(ATA_DATA);
    }
    return true;
}

bool Ata::ata_read_sectors(uint32_t lba, uint8_t count, uint8_t* data) {
    if (!disk_present_ || !data || count == 0) {
        return false;
    }
    if (!ata_wait_not_busy()) {
        return false;
    }

    outb(ATA_DRIVE_SEL, static_cast<uint8_t>(0xE0U | ((lba >> 24) & 0x0FU)));
    outb(ATA_SECT_CNT, count);
    outb(ATA_LBA_LOW, static_cast<uint8_t>(lba & 0xFFU));
    outb(ATA_LBA_MID, static_cast<uint8_t>((lba >> 8) & 0xFFU));
    outb(ATA_LBA_HIGH, static_cast<uint8_t>((lba >> 16) & 0xFFU));
    outb(ATA_STATUS_CMD, ATA_CMD_READ);

    uint16_t* words = reinterpret_cast<uint16_t*>(data);
    for (uint8_t s = 0; s < count; ++s) {
        if (!ata_wait_drq()) {
            return false;
        }
        for (int w = 0; w < 256; ++w) {
            words[static_cast<size_t>(s) * 256 + w] = inw(ATA_DATA);
        }
    }
    (void)inb(ATA_ALT_STATUS);
    return true;
}

bool Ata::ata_write_sectors(uint32_t lba, uint8_t count, const uint8_t* data) {
    if (write_blocked_ || !disk_present_) {
        return false;
    }
    if (!ata_wait_not_busy()) {
        return false;
    }

    outb(ATA_DRIVE_SEL, static_cast<uint8_t>(0xE0U | ((lba >> 24) & 0x0FU)));
    outb(ATA_SECT_CNT, count);
    outb(ATA_LBA_LOW, static_cast<uint8_t>(lba & 0xFFU));
    outb(ATA_LBA_MID, static_cast<uint8_t>((lba >> 8) & 0xFFU));
    outb(ATA_LBA_HIGH, static_cast<uint8_t>((lba >> 16) & 0xFFU));
    outb(ATA_STATUS_CMD, ATA_CMD_WRITE);

    const uint16_t* words = reinterpret_cast<const uint16_t*>(data);
    for (uint8_t s = 0; s < count; ++s) {
        if (!ata_wait_drq()) {
            return false;
        }
        for (int w = 0; w < 256; ++w) {
            outw(ATA_DATA, words[static_cast<size_t>(s) * 256 + w]);
        }
    }

    outb(ATA_STATUS_CMD, ATA_CMD_FLUSH);
    (void)ata_wait_not_busy();
    (void)inb(ATA_ALT_STATUS);
    return true;
}

bool Ata::init(bool stealth_mode) {
    write_blocked_ = stealth_mode;
    blocked_writes_ = 0;

    uint64_t phys = Pmm::alloc_pages(BLOCK_COUNT);
    if (phys == 0) {
        ready_ = false;
        return false;
    }
    ram_disk_ = static_cast<uint8_t*>(Pmm::phys_to_virt(phys));
    disk_present_ = stealth_mode ? false : probe_primary_master();
    if (!stealth_mode && disk_present_) {
        for (size_t blk = 0; blk < BLOCK_COUNT; ++blk) {
            if (!ata_read_sectors(static_cast<uint32_t>(blk * 8U), 8, ram_disk_ + blk * BLOCK_SIZE)) {
                zero_ram_disk();
                disk_present_ = false;
                break;
            }
        }
    }
    ready_ = true;
    return true;
}

bool Ata::is_ready() { return ready_; }
bool Ata::disk_present() { return disk_present_; }
bool Ata::is_write_blocked() { return write_blocked_; }
uint64_t Ata::blocked_write_attempts() { return blocked_writes_; }

bool Ata::read_block(uint64_t block_idx, uint8_t* buf_4k) {
    if (!ready_ || !buf_4k || block_idx >= BLOCK_COUNT) {
        return false;
    }
    const uint8_t* src = ram_disk_ + block_idx * BLOCK_SIZE;
    for (size_t i = 0; i < BLOCK_SIZE; ++i) {
        buf_4k[i] = src[i];
    }
    return true;
}

bool Ata::write_block(uint64_t block_idx, const uint8_t* buf_4k) {
    if (!ready_ || !buf_4k || block_idx >= BLOCK_COUNT) {
        return false;
    }
    uint8_t* dst = ram_disk_ + block_idx * BLOCK_SIZE;
    for (size_t i = 0; i < BLOCK_SIZE; ++i) {
        dst[i] = buf_4k[i];
    }

    if (write_blocked_) {
        // Hardware Write-Block enforced in Stealth RAM-Only Mode
        ++blocked_writes_;
        return true;
    }

    if (disk_present_) {
        ata_write_sectors(static_cast<uint32_t>(block_idx * 8ULL), 8, buf_4k);
    }
    return true;
}

void Ata::zero_ram_disk() {
    if (!ready_ || !ram_disk_) {
        return;
    }
    volatile uint8_t* ptr = ram_disk_;
    for (size_t i = 0; i < BLOCK_COUNT * BLOCK_SIZE; ++i) {
        ptr[i] = 0;
    }
}

void Ata::wipe() {
    zero_ram_disk();
    asm volatile("" ::: "memory");
}

} // namespace ttos::drivers

extern "C" {

bool c_block_read(uint64_t block_idx, uint8_t* buf_4k) {
    return ttos::drivers::Ata::read_block(block_idx, buf_4k);
}

bool c_block_write(uint64_t block_idx, const uint8_t* buf_4k) {
    return ttos::drivers::Ata::write_block(block_idx, buf_4k);
}

}
