#include "mm/vmm.hpp"
#include "mm/pmm.hpp"
#include "arch/x86_64/io.hpp"

namespace ttos::mm {

uint64_t Vmm::kernel_pml4_phys_ = 0;
bool Vmm::nx_enabled_ = false;
bool Vmm::smep_enabled_ = false;
bool Vmm::smap_enabled_ = false;
bool Vmm::ready_ = false;
uint64_t Vmm::mmio_next_ = Vmm::MMIO_BASE;

namespace {

constexpr uint32_t MSR_IA32_EFER = 0xC0000080U;
constexpr uint64_t EFER_NXE      = (1ULL << 11);
constexpr uint32_t CPUID_EXT_NX  = (1U << 20);

inline uint64_t read_cr3() {
    uint64_t val;
    asm volatile("mov %%cr3, %0" : "=r"(val));
    return val;
}

inline uint64_t rdmsr(uint32_t msr) {
    uint32_t lo, hi;
    asm volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(msr));
    return (static_cast<uint64_t>(hi) << 32) | lo;
}

inline void wrmsr(uint32_t msr, uint64_t val) {
    uint32_t lo = static_cast<uint32_t>(val & 0xFFFFFFFFULL);
    uint32_t hi = static_cast<uint32_t>(val >> 32);
    asm volatile("wrmsr" :: "c"(msr), "a"(lo), "d"(hi) : "memory");
}

inline bool cpu_supports_nx() {
    uint32_t eax = 0, ebx = 0, ecx = 0, edx = 0;
    asm volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0x80000000U));
    if (eax < 0x80000001U) {
        return false;
    }
    asm volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0x80000001U));
    return (edx & CPUID_EXT_NX) != 0;
}

constexpr uint64_t CR4_SMEP        = (1ULL << 20);
constexpr uint64_t CR4_SMAP        = (1ULL << 21);
constexpr uint32_t CPUID7_EBX_SMEP = (1U << 7);
constexpr uint32_t CPUID7_EBX_SMAP = (1U << 20);

// CPUID.(EAX=7,ECX=0):EBX, or 0 if leaf 7 is not available.
inline uint32_t cpuid7_ebx() {
    uint32_t eax = 0, ebx = 0, ecx = 0, edx = 0;
    asm volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(0U), "c"(0U));
    if (eax < 7U) {
        return 0;
    }
    asm volatile("cpuid" : "=a"(eax), "=b"(ebx), "=c"(ecx), "=d"(edx) : "a"(7U), "c"(0U));
    return ebx;
}

inline uint64_t read_cr4() {
    uint64_t cr4 = 0;
    asm volatile("mov %%cr4, %0" : "=r"(cr4));
    return cr4;
}

inline void write_cr4(uint64_t cr4) {
    asm volatile("mov %0, %%cr4" :: "r"(cr4) : "memory");
}

inline void invlpg(uint64_t virt) {
    asm volatile("invlpg (%0)" :: "r"(virt) : "memory");
}

} // namespace

bool Vmm::init() {
    if (!Pmm::is_ready()) {
        ready_ = false;
        return false;
    }

    if (cpu_supports_nx()) {
        uint64_t efer = rdmsr(MSR_IA32_EFER);
        if ((efer & EFER_NXE) == 0) {
            wrmsr(MSR_IA32_EFER, efer | EFER_NXE);
        }
        nx_enabled_ = (rdmsr(MSR_IA32_EFER) & EFER_NXE) != 0;
    }

    const uint32_t ext7 = cpuid7_ebx();

    // SMEP (spec §3.4, §9.5): the kernel never executes user pages.
    if ((ext7 & CPUID7_EBX_SMEP) != 0) {
        write_cr4(read_cr4() | CR4_SMEP);
        smep_enabled_ = (read_cr4() & CR4_SMEP) != 0;
    }

    // SMAP (spec rev 7 §4.3 E15): the kernel touches user virtual addresses
    // only inside arch_user_access_begin()/arch_user_access_end() windows.
    // Make sure AC is clear before the protection becomes active.
    if ((ext7 & CPUID7_EBX_SMAP) != 0) {
        arch_user_access_end();
        write_cr4(read_cr4() | CR4_SMAP);
        smap_enabled_ = (read_cr4() & CR4_SMAP) != 0;
    }

    kernel_pml4_phys_ = read_cr3() & ADDR_MASK;
    ready_ = (kernel_pml4_phys_ != 0);
    return ready_;
}

bool Vmm::is_ready() { return ready_; }
bool Vmm::nx_enabled() { return nx_enabled_; }
bool Vmm::smep_enabled() { return smep_enabled_; }
bool Vmm::smap_enabled() { return smap_enabled_; }
uint64_t Vmm::kernel_pml4() { return kernel_pml4_phys_; }

uint64_t* Vmm::get_next_table(uint64_t* table, size_t index, bool create, bool user_access) {
    uint64_t entry = table[index];
    if (entry & PAGE_PRESENT) {
        if (entry & PAGE_PS) {
            return nullptr;
        }
        if (user_access && (entry & PAGE_USER) == 0) {
            table[index] = entry | PAGE_USER;
        }
        return reinterpret_cast<uint64_t*>(Pmm::phys_to_virt(entry & ADDR_MASK));
    }

    if (!create) {
        return nullptr;
    }

    uint64_t new_table_phys = Pmm::alloc_page();
    if (new_table_phys == 0) {
        return nullptr;
    }

    uint64_t flags = PAGE_PRESENT | PAGE_WRITABLE | (user_access ? PAGE_USER : 0);
    table[index] = (new_table_phys & ADDR_MASK) | flags;
    return reinterpret_cast<uint64_t*>(Pmm::phys_to_virt(new_table_phys));
}

bool Vmm::map_page(uint64_t virt, uint64_t phys, uint64_t flags) {
    if (!ready_) {
        return false;
    }

    virt &= ~0xFFFULL;
    phys &= ADDR_MASK;

    bool user_access = (flags & PAGE_USER) != 0;
    uint64_t eff_flags = flags;
    if (!nx_enabled_) {
        eff_flags &= ~PAGE_NX;
    }

    uint64_t* pml4 = reinterpret_cast<uint64_t*>(Pmm::phys_to_virt(kernel_pml4_phys_));
    size_t pml4_idx = (virt >> 39) & 0x1FFULL;
    size_t pdpt_idx = (virt >> 30) & 0x1FFULL;
    size_t pd_idx   = (virt >> 21) & 0x1FFULL;
    size_t pt_idx   = (virt >> 12) & 0x1FFULL;

    uint64_t* pdpt = get_next_table(pml4, pml4_idx, true, user_access);
    if (!pdpt) return false;
    uint64_t* pd = get_next_table(pdpt, pdpt_idx, true, user_access);
    if (!pd) return false;
    uint64_t* pt = get_next_table(pd, pd_idx, true, user_access);
    if (!pt) return false;

    pt[pt_idx] = phys | eff_flags | PAGE_PRESENT;
    invlpg(virt);
    return true;
}

bool Vmm::unmap_page(uint64_t virt) {
    if (!ready_) {
        return false;
    }

    virt &= ~0xFFFULL;
    uint64_t* pml4 = reinterpret_cast<uint64_t*>(Pmm::phys_to_virt(kernel_pml4_phys_));
    size_t pml4_idx = (virt >> 39) & 0x1FFULL;
    size_t pdpt_idx = (virt >> 30) & 0x1FFULL;
    size_t pd_idx   = (virt >> 21) & 0x1FFULL;
    size_t pt_idx   = (virt >> 12) & 0x1FFULL;

    uint64_t* pdpt = get_next_table(pml4, pml4_idx, false, false);
    if (!pdpt) return false;
    uint64_t* pd = get_next_table(pdpt, pdpt_idx, false, false);
    if (!pd) return false;
    uint64_t* pt = get_next_table(pd, pd_idx, false, false);
    if (!pt) return false;

    if ((pt[pt_idx] & PAGE_PRESENT) == 0) {
        return false;
    }

    pt[pt_idx] = 0;
    invlpg(virt);
    return true;
}

uint64_t Vmm::map_mmio(uint64_t phys, size_t size) {
    if (!ready_ || size == 0) {
        return 0;
    }
    const uint64_t offset = phys & 0xFFFULL;
    const uint64_t phys_base = phys & ~0xFFFULL;
    if (size > MMIO_SIZE) {
        return 0;
    }
    const uint64_t span = (offset + static_cast<uint64_t>(size) + 0xFFFULL) & ~0xFFFULL;
    const uint64_t window_end = MMIO_BASE + MMIO_SIZE;
    if (span > window_end - mmio_next_) {
        return 0;
    }
    if ((phys_base & ~ADDR_MASK) != 0 || phys_base + span < phys_base) {
        return 0;   // beyond the 52-bit physical address space
    }

    // Kernel-only (no PAGE_USER), uncached device memory, never executable.
    const uint64_t flags = PAGE_PRESENT | PAGE_WRITABLE | PAGE_PCD | PAGE_PWT | PAGE_NX;
    const uint64_t virt_base = mmio_next_;
    for (uint64_t off = 0; off < span; off += Pmm::PAGE_SIZE) {
        if (!map_page(virt_base + off, phys_base + off, flags)) {
            // Roll back the pages mapped so far; the window range is not reused.
            for (uint64_t undo = 0; undo < off; undo += Pmm::PAGE_SIZE) {
                unmap_page(virt_base + undo);
            }
            return 0;
        }
    }
    mmio_next_ = virt_base + span;
    return virt_base + offset;
}

uint64_t Vmm::virt_to_phys(uint64_t virt) {
    if (!ready_) {
        return 0;
    }

    uint64_t* pml4 = reinterpret_cast<uint64_t*>(Pmm::phys_to_virt(kernel_pml4_phys_));
    size_t pml4_idx = (virt >> 39) & 0x1FFULL;
    size_t pdpt_idx = (virt >> 30) & 0x1FFULL;
    size_t pd_idx   = (virt >> 21) & 0x1FFULL;
    size_t pt_idx   = (virt >> 12) & 0x1FFULL;

    if ((pml4[pml4_idx] & PAGE_PRESENT) == 0) return 0;
    uint64_t* pdpt = reinterpret_cast<uint64_t*>(Pmm::phys_to_virt(pml4[pml4_idx] & ADDR_MASK));

    uint64_t pdpt_entry = pdpt[pdpt_idx];
    if ((pdpt_entry & PAGE_PRESENT) == 0) return 0;
    if (pdpt_entry & PAGE_PS) {
        return (pdpt_entry & 0x000FFFFFC0000000ULL) | (virt & 0x3FFFFFFFULL);
    }

    uint64_t* pd = reinterpret_cast<uint64_t*>(Pmm::phys_to_virt(pdpt_entry & ADDR_MASK));
    uint64_t pd_entry = pd[pd_idx];
    if ((pd_entry & PAGE_PRESENT) == 0) return 0;
    if (pd_entry & PAGE_PS) {
        return (pd_entry & 0x000FFFFFFFE00000ULL) | (virt & 0x1FFFFFULL);
    }

    uint64_t* pt = reinterpret_cast<uint64_t*>(Pmm::phys_to_virt(pd_entry & ADDR_MASK));
    uint64_t pt_entry = pt[pt_idx];
    if ((pt_entry & PAGE_PRESENT) == 0) return 0;
    return (pt_entry & ADDR_MASK) | (virt & 0xFFFULL);
}

} // namespace ttos::mm
