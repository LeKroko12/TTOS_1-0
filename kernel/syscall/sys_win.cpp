#include "syscall/syscall.hpp"
#include "drivers/timer.hpp"
#include "gui/wm.hpp"
#include "mm/address_space.hpp"
#include "ttos/abi/caps.h"
#include "ttos/abi/win.h"

/*
 * TTOS 1.0 - Ring-3 user window syscalls (spec §4.4, §6.5).
 */

namespace ttos::sys {

namespace {

using ttos::drivers::Timer;
using ttos::gui::Wm;
using ttos::proc::detail::SurfaceSlot;
using ttos::proc::detail::Task;

int find_surface_slot(const Task* t, int64_t handle) {
    if (!t || handle <= 0) {
        return -1;
    }
    for (size_t i = 0; i < proc::detail::MAX_SURFACES; ++i) {
        if (t->surfaces[i].handle == handle) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

} // namespace

void drop_surface_slots(Task* t) {
    if (!t) {
        return;
    }
    for (size_t i = 0; i < proc::detail::MAX_SURFACES; ++i) {
        if (t->surfaces[i].handle > 0) {
            if (t->as && t->surfaces[i].va != 0 && t->surfaces[i].pages > 0) {
                (void)mm::as_unmap(t->as, t->surfaces[i].va, t->surfaces[i].pages);
            }
            t->surfaces[i] = SurfaceSlot{0, 0, 0};
        }
    }
}

namespace detail {

int64_t sys_win_create(Task* t, uint64_t desc_u, uint64_t info_u) {
    int64_t cap_rc = require_cap(t, TTOS_CAP_GUI);
    if (cap_rc != TTOS_OK) {
        return cap_rc;
    }

    ttos_win_desc_t desc{};
    int64_t drc = copy_from_user(&desc, desc_u, sizeof(desc));
    if (drc != TTOS_OK) {
        return drc;
    }
    if ((desc.flags & ~TTOS_WIN_F_RESIZABLE) != 0) {  // spec rev 9 §6.13 Nr. 6
        return TTOS_ERR_INVAL;
    }
    desc.title[sizeof(desc.title) - 1] = '\0';

    if (!user_range_ok(info_u, sizeof(ttos_win_info_t), true)) {
        return TTOS_ERR_FAULT;
    }

    size_t slot = proc::detail::MAX_SURFACES;
    for (size_t i = 0; i < proc::detail::MAX_SURFACES; ++i) {
        if (t->surfaces[i].handle == 0) {
            slot = i;
            break;
        }
    }
    if (slot == proc::detail::MAX_SURFACES) {
        return TTOS_ERR_LIMIT;
    }

    uint64_t phys = 0;
    size_t pages = 0;
    ttos_win_info_t info{};
    proc::detail::mem_zero(&info, sizeof(info));

    const int64_t handle = Wm::uwin_create(t->pid, desc, &phys, &pages, &info);
    if (handle < 0) {
        return handle;
    }

    const uint64_t va = mm::USER_SURFACE_BASE + static_cast<uint64_t>(slot) * mm::USER_SURFACE_SLOT;
    if (!mm::as_map_phys(t->as, va, phys, pages, mm::AS_WRITE)) {
        (void)Wm::uwin_destroy(t->pid, handle);
        return TTOS_ERR_NOMEM;
    }

    info.surface = va;
    t->surfaces[slot].handle = handle;
    t->surfaces[slot].va = va;
    t->surfaces[slot].pages = pages;

    int64_t crc = copy_to_user(info_u, &info, sizeof(info));
    if (crc != TTOS_OK) {
        (void)mm::as_unmap(t->as, va, pages);
        t->surfaces[slot] = SurfaceSlot{0, 0, 0};
        (void)Wm::uwin_destroy(t->pid, handle);
        return crc;
    }

    return handle;
}

int64_t sys_win_present(Task* t, uint64_t handle_u, uint64_t dirty_u) {
    int64_t cap_rc = require_cap(t, TTOS_CAP_GUI);
    if (cap_rc != TTOS_OK) {
        return cap_rc;
    }

    const int64_t handle = static_cast<int64_t>(handle_u);
    if (find_surface_slot(t, handle) < 0) {
        return TTOS_ERR_BADF;
    }

    ttos_rect_t dirty{};
    const ttos_rect_t* dp = nullptr;
    if (dirty_u != 0) {
        int64_t crc = copy_from_user(&dirty, dirty_u, sizeof(dirty));
        if (crc != TTOS_OK) {
            return crc;
        }
        dp = &dirty;
    }

    return Wm::uwin_present(t->pid, handle, dp);
}

int64_t sys_win_poll(Task* t, uint64_t handle_u, uint64_t ev_u, uint64_t timeout_u) {
    int64_t cap_rc = require_cap(t, TTOS_CAP_GUI);
    if (cap_rc != TTOS_OK) {
        return cap_rc;
    }
    if (!user_range_ok(ev_u, sizeof(ttos_event_t), true)) {
        return TTOS_ERR_FAULT;
    }

    const int64_t handle = static_cast<int64_t>(handle_u);
    if (find_surface_slot(t, handle) < 0) {
        return TTOS_ERR_BADF;
    }

    const int64_t timeout = static_cast<int64_t>(timeout_u);
    if (timeout < TTOS_POLL_INFINITE) {
        return TTOS_ERR_INVAL;
    }

    ttos_event_t ev{};
    proc::detail::mem_zero(&ev, sizeof(ev));
    const int64_t r = Wm::uwin_poll(t->pid, handle, &ev);
    if (r < 0) {
        return r;
    }
    if (r == 1) {
        int64_t crc = copy_to_user(ev_u, &ev, sizeof(ev));
        return (crc == TTOS_OK) ? 1 : crc;
    }

    // No event available right now.
    if (timeout == TTOS_POLL_NONBLOCK) {
        return 0;
    }
    if (timeout == TTOS_POLL_INFINITE) {
        return block_until(t, 0);
    }

    const uint64_t now = Timer::uptime_ms();
    if (!t->restart.valid) {
        t->restart.valid = true;
        t->restart.start_ms = now;
        t->restart.deadline_ms = now + static_cast<uint64_t>(timeout);
    }
    if (now >= t->restart.deadline_ms) {
        return 0;
    }
    return block_until(t, t->restart.deadline_ms);
}

int64_t sys_win_destroy(Task* t, uint64_t handle_u) {
    int64_t cap_rc = require_cap(t, TTOS_CAP_GUI);
    if (cap_rc != TTOS_OK) {
        return cap_rc;
    }

    const int64_t handle = static_cast<int64_t>(handle_u);
    const int slot = find_surface_slot(t, handle);
    if (slot < 0) {
        return TTOS_ERR_BADF;
    }

    // Unmap the surface before Wm frees its physical pages (wm.hpp contract).
    (void)mm::as_unmap(t->as, t->surfaces[slot].va, t->surfaces[slot].pages);
    t->surfaces[slot] = SurfaceSlot{0, 0, 0};

    return Wm::uwin_destroy(t->pid, handle);
}

int64_t sys_win_set_title(Task* t, uint64_t handle_u, uint64_t title_u, uint64_t len) {
    int64_t cap_rc = require_cap(t, TTOS_CAP_GUI);
    if (cap_rc != TTOS_OK) {
        return cap_rc;
    }

    const int64_t handle = static_cast<int64_t>(handle_u);
    if (find_surface_slot(t, handle) < 0) {
        return TTOS_ERR_BADF;
    }
    if (len > 0 && !user_range_ok(title_u, static_cast<size_t>(len), false)) {
        return TTOS_ERR_FAULT;
    }

    constexpr size_t MAX_TITLE = 55;
    const size_t n = (len > MAX_TITLE) ? MAX_TITLE : static_cast<size_t>(len);
    char buf[MAX_TITLE + 1];
    if (n > 0) {
        int64_t crc = copy_from_user(buf, title_u, n);
        if (crc != TTOS_OK) {
            return crc;
        }
        for (size_t i = 0; i < n; ++i) {
            if (buf[i] == '\0') {
                return TTOS_ERR_INVAL;
            }
        }
    }
    buf[n] = '\0';

    return Wm::uwin_set_title(t->pid, handle, buf, n);
}

} // namespace detail

} // namespace ttos::sys
