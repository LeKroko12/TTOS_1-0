#pragma once

#include <stddef.h>
#include <stdint.h>
#include "include/limine.h"

namespace ttos::mm {

/**
 * @brief Bitmap-based Physical Memory Manager (4 KiB page frames) with Secure Page Zeroing.
 */
class Pmm {
public:
    static constexpr uint64_t PAGE_SIZE = 4096ULL;

    static bool init(const limine_memmap_response* memmap, uint64_t hhdm_offset);
    static bool is_ready();

    static uint64_t alloc_page();
    static uint64_t alloc_pages(size_t count);
    static void free_page(uint64_t phys);
    static void free_pages(uint64_t phys, size_t count);

    static uint64_t hhdm_offset();
    static void* phys_to_virt(uint64_t phys);
    static uint64_t virt_to_phys(const void* virt);

    static uint64_t total_bytes();
    static uint64_t used_bytes();
    static uint64_t free_bytes();
    static uint64_t zeroed_pages_count();
    // Zero-trace shutdown (spec rev 7 §5.1): zero-fills every frame that is
    // free in the bitmap (HHDM, rep stosq) and returns their number. Frames
    // that were never USABLE (bootloader-reclaimable, kernel, modules, ACPI)
    // are never free and stay untouched.
    static uint64_t wipe_free();

private:
    static void set_frame(uint64_t frame);
    static void clear_frame(uint64_t frame);
    static bool test_frame(uint64_t frame);
    static void zero_page_phys(uint64_t phys);

    static uint8_t* bitmap_;
    static uint64_t hhdm_offset_;
    static uint64_t total_frames_;
    static uint64_t usable_frames_;
    static uint64_t free_frames_;
    static uint64_t zeroed_pages_;
    static bool ready_;
};

} // namespace ttos::mm
