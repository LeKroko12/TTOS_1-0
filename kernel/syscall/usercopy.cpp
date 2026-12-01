#include "syscall/syscall.hpp"
#include "arch/x86_64/io.hpp"
#include "fs/vfs.hpp"
#include "mm/address_space.hpp"

/*
 * TTOS 1.0 - Checked kernel <-> user memory copy helpers (spec §4.5).
 *
 * SMAP (spec rev 7 §4.3 E15, §4.5): this file is the only place in the kernel
 * that dereferences user virtual addresses. Every such access happens inside a
 * window arch_user_access_begin() ... arch_user_access_end() (RFLAGS.AC = 1)
 * that runs completely with IF = 0 and contains nothing but a byte copy loop
 * (no calls). Range validation (as_is_user_range) happens before the window
 * and only walks page tables through the HHDM.
 */

namespace ttos::sys::detail {

namespace {

constexpr uint64_t RFLAGS_IF = 1ULL << 9;

inline __attribute__((always_inline)) uint64_t irq_save_disable() {
    uint64_t flags;
    asm volatile("pushfq\n\tpop %0\n\tcli" : "=r"(flags) : : "memory");
    return flags;
}

inline __attribute__((always_inline)) void irq_restore(uint64_t flags) {
    if ((flags & RFLAGS_IF) != 0) {
        asm volatile("sti" : : : "memory");
    }
}

// Copies `n` bytes inside one user access window. Volatile accesses keep the
// compiler from turning the loop into a memcpy call inside the window.
inline __attribute__((always_inline)) void user_window_copy(void* dst, const void* src, size_t n) {
    auto* d = static_cast<volatile uint8_t*>(dst);
    const auto* s = static_cast<const volatile uint8_t*>(src);
    const uint64_t flags = irq_save_disable();
    ::arch_user_access_begin();
    for (size_t i = 0; i < n; ++i) {
        d[i] = s[i];
    }
    ::arch_user_access_end();
    irq_restore(flags);
}

} // namespace

bool user_range_ok(uint64_t uptr, size_t len, bool write) {
    if (len == 0) {
        return true;
    }
    return mm::as_is_user_range(mm::as_current(), uptr, len, write);
}

int64_t copy_from_user(void* dst, uint64_t usrc, size_t len) {
    if (len == 0) {
        return TTOS_OK;
    }
    if (!dst || !user_range_ok(usrc, len, false)) {
        return TTOS_ERR_FAULT;
    }
    user_window_copy(dst, reinterpret_cast<const void*>(usrc), len);
    return TTOS_OK;
}

int64_t copy_to_user(uint64_t udst, const void* src, size_t len) {
    if (len == 0) {
        return TTOS_OK;
    }
    if (!src || !user_range_ok(udst, len, true)) {
        return TTOS_ERR_FAULT;
    }
    user_window_copy(reinterpret_cast<void*>(udst), src, len);
    return TTOS_OK;
}

int64_t user_path(uint64_t uptr, uint64_t len, char* out) {
    if (!out) {
        return TTOS_ERR_INVAL;
    }
    if (len == 0) {
        return TTOS_ERR_INVAL;
    }
    if (len > TTOS_PATH_MAX - 1) {
        return TTOS_ERR_NAMETOOLONG;
    }

    char raw[TTOS_PATH_MAX];
    int64_t rc = copy_from_user(raw, uptr, static_cast<size_t>(len));
    if (rc != TTOS_OK) {
        return rc;
    }
    for (size_t i = 0; i < static_cast<size_t>(len); ++i) {
        if (raw[i] == '\0') {
            return TTOS_ERR_INVAL;
        }
    }
    raw[len] = '\0';

    return fs::Vfs::normalize("/home", raw, out, TTOS_PATH_MAX);
}

} // namespace ttos::sys::detail
