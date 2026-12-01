#include "mm/pmm.hpp"

namespace ttos::mm {

uint8_t* Pmm::bitmap_ = nullptr;
uint64_t Pmm::hhdm_offset_ = 0;
uint64_t Pmm::total_frames_ = 0;
uint64_t Pmm::usable_frames_ = 0;
uint64_t Pmm::free_frames_ = 0;
uint64_t Pmm::zeroed_pages_ = 0;
bool Pmm::ready_ = false;

namespace {

inline uint64_t align_up(uint64_t val, uint64_t align) {
    return (val + align - 1ULL) & ~(align - 1ULL);
}

inline uint64_t align_down(uint64_t val, uint64_t align) {
    return val & ~(align - 1ULL);
}

class IrqGuard {
public:
    IrqGuard() {
        asm volatile("pushfq; pop %0; cli" : "=r"(rflags_) :: "memory");
    }
    ~IrqGuard() {
        if (rflags_ & (1ULL << 9)) {
            asm volatile("sti" ::: "memory");
        }
    }
private:
    uint64_t rflags_ = 0;
};

} // namespace

void Pmm::set_frame(uint64_t frame) {
    bitmap_[frame >> 3] |= static_cast<uint8_t>(1U << (frame & 7ULL));
}

void Pmm::clear_frame(uint64_t frame) {
    bitmap_[frame >> 3] &= static_cast<uint8_t>(~(1U << (frame & 7ULL)));
}

bool Pmm::test_frame(uint64_t frame) {
    return (bitmap_[frame >> 3] & static_cast<uint8_t>(1U << (frame & 7ULL))) != 0;
}

void Pmm::zero_page_phys(uint64_t phys) {
    volatile uint64_t* ptr = reinterpret_cast<volatile uint64_t*>(phys + hhdm_offset_);
    for (size_t i = 0; i < PAGE_SIZE / sizeof(uint64_t); ++i) {
        ptr[i] = 0;
    }
    ++zeroed_pages_;
}

bool Pmm::init(const limine_memmap_response* memmap, uint64_t hhdm_offset) {
    if (!memmap || memmap->entry_count == 0 || hhdm_offset == 0) {
        ready_ = false;
        return false;
    }

    hhdm_offset_ = hhdm_offset;
    uint64_t highest_usable_addr = 0;

    for (uint64_t i = 0; i < memmap->entry_count; ++i) {
        const limine_memmap_entry* entry = memmap->entries[i];
        if (!entry || entry->type != LIMINE_MEMMAP_USABLE) {
            continue;
        }
        uint64_t end = entry->base + entry->length;
        if (end > highest_usable_addr) {
            highest_usable_addr = end;
        }
    }

    if (highest_usable_addr == 0) {
        ready_ = false;
        return false;
    }

    total_frames_ = align_up(highest_usable_addr, PAGE_SIZE) / PAGE_SIZE;
    uint64_t bitmap_bytes = (total_frames_ + 7ULL) / 8ULL;
    uint64_t bitmap_pages = align_up(bitmap_bytes, PAGE_SIZE) / PAGE_SIZE;
    uint64_t bitmap_alloc_size = bitmap_pages * PAGE_SIZE;

    uint64_t bitmap_phys = 0;
    for (uint64_t i = 0; i < memmap->entry_count; ++i) {
        const limine_memmap_entry* entry = memmap->entries[i];
        if (!entry || entry->type != LIMINE_MEMMAP_USABLE) {
            continue;
        }
        uint64_t start = align_up(entry->base, PAGE_SIZE);
        uint64_t end = align_down(entry->base + entry->length, PAGE_SIZE);
        if (start == 0 && end > PAGE_SIZE) {
            start = PAGE_SIZE; // Keep physical frame 0 reserved
        }
        if (end > start && (end - start) >= bitmap_alloc_size) {
            bitmap_phys = start;
            break;
        }
    }

    if (bitmap_phys == 0) {
        ready_ = false;
        return false;
    }

    bitmap_ = reinterpret_cast<uint8_t*>(bitmap_phys + hhdm_offset_);

    // Mark all frames reserved by default
    for (uint64_t i = 0; i < bitmap_bytes; ++i) {
        bitmap_[i] = 0xFF;
    }

    usable_frames_ = 0;
    free_frames_ = 0;

    for (uint64_t i = 0; i < memmap->entry_count; ++i) {
        const limine_memmap_entry* entry = memmap->entries[i];
        if (!entry || entry->type != LIMINE_MEMMAP_USABLE) {
            continue;
        }
        uint64_t start = align_up(entry->base, PAGE_SIZE);
        uint64_t end = align_down(entry->base + entry->length, PAGE_SIZE);
        for (uint64_t addr = start; addr < end; addr += PAGE_SIZE) {
            uint64_t frame = addr / PAGE_SIZE;
            if (frame == 0 || frame >= total_frames_) {
                continue;
            }
            clear_frame(frame);
            ++usable_frames_;
            ++free_frames_;
        }
    }

    // Reserve the frames occupied by the bitmap itself
    uint64_t bm_start_frame = bitmap_phys / PAGE_SIZE;
    for (uint64_t f = 0; f < bitmap_pages; ++f) {
        uint64_t frame = bm_start_frame + f;
        if (frame < total_frames_ && !test_frame(frame)) {
            set_frame(frame);
            --free_frames_;
        }
    }

    zeroed_pages_ = 0;
    ready_ = true;
    return true;
}

bool Pmm::is_ready() { return ready_; }
uint64_t Pmm::hhdm_offset() { return hhdm_offset_; }

void* Pmm::phys_to_virt(uint64_t phys) {
    return reinterpret_cast<void*>(phys + hhdm_offset_);
}

uint64_t Pmm::virt_to_phys(const void* virt) {
    uint64_t v = reinterpret_cast<uint64_t>(virt);
    return (v >= hhdm_offset_) ? (v - hhdm_offset_) : 0;
}

uint64_t Pmm::alloc_page() {
    if (!ready_) {
        return 0;
    }
    IrqGuard guard;

    uint64_t byte_count = (total_frames_ + 7ULL) / 8ULL;
    for (uint64_t b = 0; b < byte_count; ++b) {
        if (bitmap_[b] == 0xFF) {
            continue;
        }
        for (uint64_t bit = 0; bit < 8; ++bit) {
            uint64_t frame = (b << 3) + bit;
            if (frame >= total_frames_) {
                return 0;
            }
            if (!test_frame(frame)) {
                set_frame(frame);
                --free_frames_;
                uint64_t phys = frame * PAGE_SIZE;
                zero_page_phys(phys);
                return phys;
            }
        }
    }
    return 0;
}

uint64_t Pmm::alloc_pages(size_t count) {
    if (!ready_ || count == 0) {
        return 0;
    }
    if (count == 1) {
        return alloc_page();
    }

    IrqGuard guard;

    uint64_t run_start = 0;
    size_t run_len = 0;

    for (uint64_t frame = 1; frame < total_frames_; ++frame) {
        if (!test_frame(frame)) {
            if (run_len == 0) {
                run_start = frame;
            }
            ++run_len;
            if (run_len == count) {
                for (size_t k = 0; k < count; ++k) {
                    set_frame(run_start + k);
                    zero_page_phys((run_start + k) * PAGE_SIZE);
                }
                free_frames_ -= count;
                return run_start * PAGE_SIZE;
            }
        } else {
            run_len = 0;
        }
    }
    return 0;
}

void Pmm::free_page(uint64_t phys) {
    if (!ready_ || phys == 0 || (phys % PAGE_SIZE) != 0) {
        return;
    }
    uint64_t frame = phys / PAGE_SIZE;
    if (frame == 0 || frame >= total_frames_) {
        return;
    }

    IrqGuard guard;
    if (test_frame(frame)) {
        zero_page_phys(phys);
        clear_frame(frame);
        ++free_frames_;
    }
}

void Pmm::free_pages(uint64_t phys, size_t count) {
    for (size_t i = 0; i < count; ++i) {
        free_page(phys + i * PAGE_SIZE);
    }
}

uint64_t Pmm::total_bytes() {
    return usable_frames_ * PAGE_SIZE;
}

uint64_t Pmm::free_bytes() {
    return free_frames_ * PAGE_SIZE;
}

uint64_t Pmm::used_bytes() {
    return (usable_frames_ - free_frames_) * PAGE_SIZE;
}

uint64_t Pmm::zeroed_pages_count() {
    return zeroed_pages_;
}

uint64_t Pmm::wipe_free() {
    if (!ready_) {
        return 0;
    }
    IrqGuard guard;
    uint64_t wiped = 0;
    for (uint64_t frame = 1; frame < total_frames_; ++frame) {
        if (test_frame(frame)) {
            continue;
        }
        void* dst = phys_to_virt(frame * PAGE_SIZE);
        uint64_t qwords = PAGE_SIZE / sizeof(uint64_t);
        asm volatile("rep stosq"
                     : "+D"(dst), "+c"(qwords)
                     : "a"(0ULL)
                     : "memory");
        ++wiped;
    }
    return wiped;
}

} // namespace ttos::mm
