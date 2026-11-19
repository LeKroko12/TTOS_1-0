#pragma once

/*
 * TTOS 1.0 - User address spaces (ring 3)
 *
 * FROZEN INTERFACE (owner of the implementation: kernel_core, kernel/mm/address_space.cpp).
 * Consumers: sched_abi (ELF loader, syscalls, scheduler), wm (indirectly via syscalls).
 *
 * Layout of every user address space (lower half, 4-level paging):
 *   0x0000000000400000  USER_IMAGE_BASE    ELF PT_LOAD segments (ET_EXEC, static)
 *   0x0000100000000000  USER_MMAP_BASE     TTOS_SYS_MMAP_ANON bump region
 *   0x0000200000000000  USER_SURFACE_BASE  window surfaces, slot i at + i * USER_SURFACE_SLOT
 *   0x00007FFFFFFF0000  USER_STACK_TOP     downwards, USER_STACK_SIZE
 * The upper half (PML4 entries 256..511) is shared with the kernel and is
 * re-synchronised from the kernel PML4 on every as_activate().
 */

#include <stddef.h>
#include <stdint.h>

namespace ttos::mm {

struct AddressSpace;   // opaque, defined in address_space.cpp

constexpr uint64_t USER_IMAGE_BASE   = 0x0000000000400000ULL;
constexpr uint64_t USER_MMAP_BASE    = 0x0000100000000000ULL;
constexpr uint64_t USER_MMAP_LIMIT   = 0x0000000010000000ULL;   // 256 MiB per process
constexpr uint64_t USER_SURFACE_BASE = 0x0000200000000000ULL;
constexpr uint64_t USER_SURFACE_SLOT = 0x0000000001000000ULL;   // 16 MiB per window slot
constexpr uint64_t USER_STACK_TOP    = 0x00007FFFFFFF0000ULL;
constexpr uint64_t USER_STACK_SIZE   = 64ULL * 1024ULL;
constexpr uint64_t USER_SPACE_END    = 0x0000800000000000ULL;   // exclusive

enum AsFlags : uint32_t {
    AS_WRITE = 1u << 0,   // page writable
    AS_EXEC  = 1u << 1,   // executable (otherwise NX); AS_WRITE|AS_EXEC is rejected (W^X)
};

// Creates an empty user address space (fresh PML4, kernel half copied).
AddressSpace* as_create();

// Frees every frame the space OWNS (as_map_anon) plus all paging structures.
// Frames mapped with as_map_phys are NOT freed. Must not be the active space.
void as_destroy(AddressSpace* as);

// Maps `pages` zero-filled frames at page-aligned `va` (owned by the space).
bool as_map_anon(AddressSpace* as, uint64_t va, size_t pages, uint32_t flags);

// Maps existing physical frames (not owned, e.g. window surfaces).
bool as_map_phys(AddressSpace* as, uint64_t va, uint64_t phys, size_t pages, uint32_t flags);

// Unmaps; owned frames are zeroed and returned to the PMM.
bool as_unmap(AddressSpace* as, uint64_t va, size_t pages);

// Copies kernel data into the space through the HHDM (space need not be active).
// Fails if any target page is not mapped.
bool as_write(AddressSpace* as, uint64_t va, const void* src, size_t len);

// True if [va, va+len) lies below USER_SPACE_END and every page is present and
// user-accessible (and writable if `write`).
bool as_is_user_range(const AddressSpace* as, uint64_t va, size_t len, bool write);

// Loads CR3. nullptr activates the kernel PML4 (Vmm::kernel_pml4()).
void as_activate(AddressSpace* as);

// Currently active space (nullptr = kernel).
AddressSpace* as_current();

uint64_t as_cr3(const AddressSpace* as);
uint64_t as_owned_bytes(const AddressSpace* as);

} // namespace ttos::mm
