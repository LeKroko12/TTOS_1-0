#pragma once

#include <stddef.h>
#include <stdint.h>

namespace ttos::mm {

/**
 * @brief 4-Level x86_64 Virtual Memory Manager (PML4 -> PDPT -> PD -> PT) with NX-Bit support.
 */
class Vmm {
public:
    static constexpr uint64_t PAGE_PRESENT  = (1ULL << 0);
    static constexpr uint64_t PAGE_WRITABLE = (1ULL << 1);
    static constexpr uint64_t PAGE_USER     = (1ULL << 2);
    static constexpr uint64_t PAGE_PWT      = (1ULL << 3);
    static constexpr uint64_t PAGE_PCD      = (1ULL << 4);
    static constexpr uint64_t PAGE_PS       = (1ULL << 7);
    static constexpr uint64_t PAGE_NX       = (1ULL << 63);
    static constexpr uint64_t ADDR_MASK     = 0x000FFFFFFFFFF000ULL;

    static bool init();
    static bool is_ready();
    static bool nx_enabled();
    // CR4.SMEP / CR4.SMAP active (spec rev 7 §4.3 E15, §5.1; line TTOS_CPU).
    static bool smep_enabled();
    static bool smap_enabled();

    static uint64_t kernel_pml4();

    static bool map_page(uint64_t virt, uint64_t phys, uint64_t flags);
    static bool unmap_page(uint64_t virt);
    static uint64_t virt_to_phys(uint64_t virt);

    // Kernel MMIO window (spec rev 6 §5.1): PML4 index 384, at most 16 MiB.
    static constexpr uint64_t MMIO_BASE = 0xFFFFC00000000000ULL;
    static constexpr uint64_t MMIO_SIZE = 16ULL * 1024ULL * 1024ULL;

    // Maps [phys, phys+size) contiguously into the MMIO window with
    // PRESENT|WRITABLE|PCD|PWT|NX (kernel only). Returns the virtual address
    // that corresponds to `phys` (page offset preserved) or 0 on error
    // (size 0, window exhausted, page-table allocation failed).
    static uint64_t map_mmio(uint64_t phys, size_t size);

private:
    static uint64_t* get_next_table(uint64_t* table, size_t index, bool create, bool user_access);

    static uint64_t kernel_pml4_phys_;
    static uint64_t mmio_next_;
    static bool nx_enabled_;
    static bool smep_enabled_;
    static bool smap_enabled_;
    static bool ready_;
};

} // namespace ttos::mm
