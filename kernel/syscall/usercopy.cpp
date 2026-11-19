#include "syscall/syscall.hpp"
#include "fs/vfs.hpp"
#include "mm/address_space.hpp"

/*
 * TTOS 1.0 - Checked kernel <-> user memory copy helpers (spec §4.5).
 */

namespace ttos::sys::detail {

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
    proc::detail::mem_copy(dst, reinterpret_cast<const void*>(usrc), len);
    return TTOS_OK;
}

int64_t copy_to_user(uint64_t udst, const void* src, size_t len) {
    if (len == 0) {
        return TTOS_OK;
    }
    if (!src || !user_range_ok(udst, len, true)) {
        return TTOS_ERR_FAULT;
    }
    proc::detail::mem_copy(reinterpret_cast<void*>(udst), src, len);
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
