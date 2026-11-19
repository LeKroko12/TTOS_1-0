#include "mm/address_space.hpp"
#include "mm/pmm.hpp"
#include "mm/vmm.hpp"

/*
 * TTOS 1.0 - User address spaces (spec §5.1, §9.5)
 *
 * Every space owns a private PML4. Entries 0..255 (lower half) describe the
 * user part and are built on demand; entries 256..511 mirror the kernel PML4
 * and are re-synchronised on every as_activate().
 *
 * Ownership of leaf frames is recorded in the PTE itself (available bit 9):
 * frames from as_map_anon carry PTE_OWNED and are zeroed + freed on unmap and
 * destroy, frames from as_map_phys never do.
 *
 * Concurrency: only called from pid 0 or from syscalls (spec §4.3 E5), never
 * from IRQ handlers, so no locking is required.
 */

namespace ttos::mm {

struct AddressSpace {
    uint64_t pml4_phys;     // physical address of the private PML4
    uint64_t owned_pages;   // frames mapped with as_map_anon and still mapped
};

namespace {

constexpr uint64_t PAGE_SIZE   = Pmm::PAGE_SIZE;
constexpr uint64_t PAGE_MASK   = PAGE_SIZE - 1ULL;
constexpr uint64_t PTE_OWNED   = (1ULL << 9);   // available-to-software bit
constexpr uint64_t TABLE_FLAGS = Vmm::PAGE_PRESENT | Vmm::PAGE_WRITABLE | Vmm::PAGE_USER;
constexpr size_t   KERNEL_PML4_FIRST = 256;
constexpr size_t   ENTRIES = 512;

AddressSpace* g_current = nullptr;

inline uint64_t* table_at(uint64_t phys) {
    return static_cast<uint64_t*>(Pmm::phys_to_virt(phys & Vmm::ADDR_MASK));
}

inline uint64_t read_cr3() {
    uint64_t val;
    asm volatile("mov %%cr3, %0" : "=r"(val));
    return val;
}

inline void write_cr3(uint64_t val) {
    asm volatile("mov %0, %%cr3" :: "r"(val) : "memory");
}

inline void invlpg(uint64_t va) {
    asm volatile("invlpg (%0)" :: "r"(va) : "memory");
}

inline size_t idx_pml4(uint64_t va) { return (va >> 39) & 0x1FFULL; }
inline size_t idx_pdpt(uint64_t va) { return (va >> 30) & 0x1FFULL; }
inline size_t idx_pd(uint64_t va)   { return (va >> 21) & 0x1FFULL; }
inline size_t idx_pt(uint64_t va)   { return (va >> 12) & 0x1FFULL; }

// True if [va, va + pages * 4 KiB) is a page-aligned, non-empty range inside
// the user half that does not touch the null page. Overflow-safe.
bool valid_user_pages(uint64_t va, size_t pages) {
    if (pages == 0 || (va & PAGE_MASK) != 0 || va < PAGE_SIZE || va >= USER_SPACE_END) {
        return false;
    }
    const uint64_t max_pages = (USER_SPACE_END - va) / PAGE_SIZE;
    return static_cast<uint64_t>(pages) <= max_pages;
}

bool valid_flags(uint32_t flags) {
    if ((flags & ~static_cast<uint32_t>(AS_WRITE | AS_EXEC)) != 0) {
        return false;
    }
    // W^X: writable and executable at the same time is never allowed.
    return (flags & (AS_WRITE | AS_EXEC)) != (AS_WRITE | AS_EXEC);
}

uint64_t leaf_flags(uint32_t flags) {
    uint64_t pte = Vmm::PAGE_PRESENT | Vmm::PAGE_USER;
    if (flags & AS_WRITE) {
        pte |= Vmm::PAGE_WRITABLE;
    }
    if ((flags & AS_EXEC) == 0 && Vmm::nx_enabled()) {
        pte |= Vmm::PAGE_NX;
    }
    return pte;
}

// Returns the next-level table for `entry`, creating it if requested.
// Large pages never exist in the user half; they are treated as "no table".
uint64_t* next_table(uint64_t* table, size_t index, bool create) {
    uint64_t entry = table[index];
    if (entry & Vmm::PAGE_PRESENT) {
        if (entry & Vmm::PAGE_PS) {
            return nullptr;
        }
        if ((entry & TABLE_FLAGS) != TABLE_FLAGS) {
            table[index] = entry | TABLE_FLAGS;
        }
        return table_at(entry);
    }
    if (!create) {
        return nullptr;
    }
    uint64_t phys = Pmm::alloc_page();   // returned zero-filled by the PMM
    if (phys == 0) {
        return nullptr;
    }
    table[index] = (phys & Vmm::ADDR_MASK) | TABLE_FLAGS;
    return table_at(phys);
}

// Pointer to the PTE for `va` (nullptr if a table is missing and !create).
uint64_t* walk(const AddressSpace* as, uint64_t va, bool create) {
    uint64_t* pml4 = table_at(as->pml4_phys);
    uint64_t* pdpt = next_table(pml4, idx_pml4(va), create);
    if (!pdpt) return nullptr;
    uint64_t* pd = next_table(pdpt, idx_pdpt(va), create);
    if (!pd) return nullptr;
    uint64_t* pt = next_table(pd, idx_pd(va), create);
    if (!pt) return nullptr;
    return &pt[idx_pt(va)];
}

bool any_mapped(const AddressSpace* as, uint64_t va, size_t pages) {
    for (size_t i = 0; i < pages; ++i) {
        const uint64_t* pte = walk(as, va + i * PAGE_SIZE, false);
        if (pte && (*pte & Vmm::PAGE_PRESENT)) {
            return true;
        }
    }
    return false;
}

// Removes one leaf mapping. Owned frames are zeroed and returned to the PMM.
void unmap_one(AddressSpace* as, uint64_t va) {
    uint64_t* pte = walk(as, va, false);
    if (!pte || (*pte & Vmm::PAGE_PRESENT) == 0) {
        return;
    }
    const uint64_t entry = *pte;
    *pte = 0;
    if (as == g_current) {
        invlpg(va);
    }
    if (entry & PTE_OWNED) {
        // Pmm::free_page zeroes the frame (volatile writes) before release.
        Pmm::free_page(entry & Vmm::ADDR_MASK);
        if (as->owned_pages > 0) {
            --as->owned_pages;
        }
    }
}

// Copies the kernel half (PML4 256..511) into `pml4`. Returns true if any
// entry changed.
bool sync_kernel_half(uint64_t* pml4) {
    const uint64_t* kpml4 = table_at(Vmm::kernel_pml4());
    bool changed = false;
    for (size_t i = KERNEL_PML4_FIRST; i < ENTRIES; ++i) {
        if (pml4[i] != kpml4[i]) {
            pml4[i] = kpml4[i];
            changed = true;
        }
    }
    return changed;
}

void free_table_tree(uint64_t* table, int level) {
    // level 3 = PDPT, 2 = PD, 1 = PT
    for (size_t i = 0; i < ENTRIES; ++i) {
        const uint64_t entry = table[i];
        if ((entry & Vmm::PAGE_PRESENT) == 0) {
            continue;
        }
        const uint64_t phys = entry & Vmm::ADDR_MASK;
        if (level == 1) {
            if (entry & PTE_OWNED) {
                Pmm::free_page(phys);   // the PMM zeroes frames on free
            }
        } else if ((entry & Vmm::PAGE_PS) == 0) {
            free_table_tree(table_at(phys), level - 1);
            Pmm::free_page(phys);
        }
        table[i] = 0;
    }
}

} // namespace

AddressSpace* as_create() {
    if (!Pmm::is_ready() || !Vmm::is_ready()) {
        return nullptr;
    }
    AddressSpace* as = new AddressSpace;
    if (!as) {
        return nullptr;
    }
    const uint64_t pml4_phys = Pmm::alloc_page();   // zero-filled: lower half empty
    if (pml4_phys == 0) {
        delete as;
        return nullptr;
    }
    as->pml4_phys = pml4_phys;
    as->owned_pages = 0;
    sync_kernel_half(table_at(pml4_phys));
    return as;
}

void as_destroy(AddressSpace* as) {
    if (!as) {
        return;
    }
    if (as == g_current) {
        as_activate(nullptr);
    }
    uint64_t* pml4 = table_at(as->pml4_phys);
    for (size_t i = 0; i < KERNEL_PML4_FIRST; ++i) {
        const uint64_t entry = pml4[i];
        if ((entry & Vmm::PAGE_PRESENT) == 0) {
            continue;
        }
        const uint64_t phys = entry & Vmm::ADDR_MASK;
        free_table_tree(table_at(phys), 3);
        Pmm::free_page(phys);
        pml4[i] = 0;
    }
    // Drop the kernel-half copies before the PML4 frame is released.
    for (size_t i = KERNEL_PML4_FIRST; i < ENTRIES; ++i) {
        pml4[i] = 0;
    }
    Pmm::free_page(as->pml4_phys);
    as->pml4_phys = 0;
    as->owned_pages = 0;
    delete as;
}

bool as_map_anon(AddressSpace* as, uint64_t va, size_t pages, uint32_t flags) {
    if (!as || !valid_flags(flags) || !valid_user_pages(va, pages)) {
        return false;
    }
    if (any_mapped(as, va, pages)) {
        return false;
    }
    const uint64_t pte_flags = leaf_flags(flags) | PTE_OWNED;
    for (size_t i = 0; i < pages; ++i) {
        const uint64_t page_va = va + i * PAGE_SIZE;
        uint64_t* pte = walk(as, page_va, true);
        const uint64_t phys = pte ? Pmm::alloc_page() : 0;   // zero-filled frame
        if (phys == 0) {
            for (size_t k = 0; k < i; ++k) {
                unmap_one(as, va + k * PAGE_SIZE);
            }
            return false;
        }
        *pte = (phys & Vmm::ADDR_MASK) | pte_flags;
        ++as->owned_pages;
    }
    return true;
}

bool as_map_phys(AddressSpace* as, uint64_t va, uint64_t phys, size_t pages, uint32_t flags) {
    if (!as || phys == 0 || (phys & PAGE_MASK) != 0 || !valid_flags(flags) ||
        !valid_user_pages(va, pages)) {
        return false;
    }
    if ((phys & ~Vmm::ADDR_MASK) != 0 ||
        static_cast<uint64_t>(pages) > (Vmm::ADDR_MASK - phys) / PAGE_SIZE + 1ULL) {
        return false;
    }
    if (any_mapped(as, va, pages)) {
        return false;
    }
    const uint64_t pte_flags = leaf_flags(flags);
    for (size_t i = 0; i < pages; ++i) {
        const uint64_t page_va = va + i * PAGE_SIZE;
        uint64_t* pte = walk(as, page_va, true);
        if (!pte) {
            for (size_t k = 0; k < i; ++k) {
                unmap_one(as, va + k * PAGE_SIZE);
            }
            return false;
        }
        *pte = ((phys + i * PAGE_SIZE) & Vmm::ADDR_MASK) | pte_flags;
    }
    return true;
}

bool as_unmap(AddressSpace* as, uint64_t va, size_t pages) {
    if (!as || !valid_user_pages(va, pages)) {
        return false;
    }
    // Holes inside the range are skipped; every mapped page is removed.
    for (size_t i = 0; i < pages; ++i) {
        unmap_one(as, va + i * PAGE_SIZE);
    }
    return true;
}

bool as_write(AddressSpace* as, uint64_t va, const void* src, size_t len) {
    if (!as) {
        return false;
    }
    if (len == 0) {
        return true;
    }
    if (!src || va >= USER_SPACE_END || len > USER_SPACE_END - va) {
        return false;
    }
    const uint64_t first = va & ~PAGE_MASK;
    const uint64_t last = (va + len - 1) & ~PAGE_MASK;
    for (uint64_t page = first;; page += PAGE_SIZE) {
        const uint64_t* pte = walk(as, page, false);
        if (!pte || (*pte & Vmm::PAGE_PRESENT) == 0) {
            return false;
        }
        if (page == last) {
            break;
        }
    }

    const auto* in = static_cast<const uint8_t*>(src);
    uint64_t cur = va;
    size_t remaining = len;
    while (remaining > 0) {
        const uint64_t* pte = walk(as, cur, false);
        const uint64_t offset = cur & PAGE_MASK;
        size_t chunk = static_cast<size_t>(PAGE_SIZE - offset);
        if (chunk > remaining) {
            chunk = remaining;
        }
        auto* dst = static_cast<uint8_t*>(Pmm::phys_to_virt((*pte & Vmm::ADDR_MASK) + offset));
        for (size_t i = 0; i < chunk; ++i) {
            dst[i] = in[i];
        }
        in += chunk;
        cur += chunk;
        remaining -= chunk;
    }
    return true;
}

bool as_is_user_range(const AddressSpace* as, uint64_t va, size_t len, bool write) {
    if (len == 0) {
        return true;
    }
    if (!as || va >= USER_SPACE_END || len > USER_SPACE_END - va) {
        return false;
    }
    uint64_t required = Vmm::PAGE_PRESENT | Vmm::PAGE_USER;
    if (write) {
        required |= Vmm::PAGE_WRITABLE;
    }
    const uint64_t first = va & ~PAGE_MASK;
    const uint64_t last = (va + len - 1) & ~PAGE_MASK;
    for (uint64_t page = first;; page += PAGE_SIZE) {
        // Every level must grant the access (the CPU ANDs U/S and R/W).
        const uint64_t* tbl = table_at(as->pml4_phys);
        const size_t idx[4] = {idx_pml4(page), idx_pdpt(page), idx_pd(page), idx_pt(page)};
        for (int level = 0; level < 4; ++level) {
            const uint64_t entry = tbl[idx[level]];
            if ((entry & required) != required) {
                return false;
            }
            if (level < 3) {
                if (entry & Vmm::PAGE_PS) {
                    return false;   // never created in the user half
                }
                tbl = table_at(entry);
            }
        }
        if (page == last) {
            break;
        }
    }
    return true;
}

void as_activate(AddressSpace* as) {
    uint64_t target = 0;
    bool force_reload = false;
    if (as) {
        force_reload = sync_kernel_half(table_at(as->pml4_phys));
        target = as->pml4_phys;
    } else {
        target = Vmm::kernel_pml4();
    }
    if (force_reload || (read_cr3() & Vmm::ADDR_MASK) != target) {
        write_cr3(target);
    }
    g_current = as;
}

AddressSpace* as_current() {
    return g_current;
}

uint64_t as_cr3(const AddressSpace* as) {
    return as ? as->pml4_phys : Vmm::kernel_pml4();
}

uint64_t as_owned_bytes(const AddressSpace* as) {
    return as ? as->owned_pages * PAGE_SIZE : 0;
}

} // namespace ttos::mm
