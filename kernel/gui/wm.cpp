#include "gui/wm.hpp"

#include "apps/registry.hpp"
#include "drivers/framebuffer.hpp"
#include "drivers/serial.hpp"
#include "fs/vfs.hpp"
#include "gui/compositor.hpp"
#include "gui/server_internal.hpp"
#include "mm/pmm.hpp"
#include "proc/proc.hpp"
#include "ttos/abi/types.h"

namespace ttos::gui {

using ttos::apps::AppInfo;
using ttos::drivers::Framebuffer;
using ttos::drivers::Serial;
using ttos::fs::VFS_TYPE_DIR;
using ttos::fs::Vfs;
using ttos::fs::VfsStat;
using ttos::mm::Pmm;

namespace {

inline char to_lower_ascii(char c) {
    if (c >= 'A' && c <= 'Z') {
        return static_cast<char>(c - 'A' + 'a');
    }
    return c;
}

bool ends_with_ci(const char* s, const char* suffix) {
    if (!s || !suffix) return false;
    size_t sl = detail::str_len(s);
    size_t fl = detail::str_len(suffix);
    if (fl > sl) return false;
    for (size_t i = 0; i < fl; ++i) {
        if (to_lower_ascii(s[sl - fl + i]) != to_lower_ascii(suffix[i])) {
            return false;
        }
    }
    return true;
}

bool starts_with(const char* s, const char* prefix) {
    if (!s || !prefix) return false;
    while (*prefix) {
        if (*s++ != *prefix++) {
            return false;
        }
    }
    return true;
}

inline int clamp_i(int v, int lo, int hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

} // namespace

// ---------------------------------------------------------------------------
// Built-in apps
// ---------------------------------------------------------------------------

bool Wm::launch(const char* app_id, const char* abs_path) {
    if (!app_id || !*app_id) {
        return false;
    }

    const AppInfo* info = ttos::apps::app_find(app_id);
    if (!info) {
        return false;
    }

    // Single instance per app_id: focus existing window if already open (sec 6.2)
    detail::WinSlot* existing = detail::find_builtin_by_app_id(info->id);
    if (existing) {
        uint32_t id = existing->id;
        if (existing->minimized) {
            existing->minimized = false;
            detail::invalidate_dock();
        }
        int idx = detail::slot_index_of(existing);
        if (idx >= 0) {
            detail::focus_slot(idx);
        }
        Serial::info("TTOS_APP_OPEN id=%s", info->id);

        detail::WinSlot* cur = detail::find_slot_by_id(id);
        if (cur && cur->app && abs_path) {
            cur->app->on_open_path(abs_path);
            detail::flush_pending_closes();
        }
        return true;
    }

    int slot_idx = detail::alloc_slot_index();
    if (slot_idx < 0) {
        detail::server_notify(NotifyLevel::WARN, "Maximale Fensteranzahl erreicht");
        return false;
    }

    if (!info->create) {
        return false;
    }

    ttos::ui::App* app = info->create();
    if (!app) {
        detail::server_notify(NotifyLevel::ERROR, "App konnte nicht gestartet werden");
        return false;
    }

    uint32_t win_id = detail::alloc_win_id();
    auto* handle = new detail::ServerWindow(win_id);
    if (!handle) {
        delete app;
        return false;
    }

    int sw = Framebuffer::width();
    int sh = Framebuffer::height();
    int max_cw = sw - 24;
    int max_ch = sh - Compositor::TOPBAR_HEIGHT - Compositor::DOCK_HEIGHT -
                 Compositor::DOCK_MARGIN * 2 - Compositor::TITLEBAR_H - 16;
    if (max_cw < detail::MIN_BUILTIN_CW) max_cw = detail::MIN_BUILTIN_CW;
    if (max_ch < detail::MIN_BUILTIN_CH) max_ch = detail::MIN_BUILTIN_CH;

    int cw = clamp_i(info->default_w, detail::MIN_BUILTIN_CW, max_cw);
    int ch = clamp_i(info->default_h, detail::MIN_BUILTIN_CH, max_ch);
    int ow = cw + 2;
    int oh = ch + Compositor::TITLEBAR_H + 2;

    int wx = detail::CASCADE_START_X;
    int wy = detail::CASCADE_START_Y;
    detail::next_cascade_pos(ow, oh, &wx, &wy);

    detail::WinSlot* s = detail::slot_at(slot_idx);
    s->active        = true;
    s->id            = win_id;
    s->owner_pid     = 0;
    detail::copy_ascii_cstr(s->app_id, sizeof(s->app_id), info->id);
    detail::copy_ascii_cstr(s->title, sizeof(s->title), info->title ? info->title : info->id);
    s->x             = wx;
    s->y             = wy;
    s->w             = ow;
    s->h             = oh;
    s->saved_x       = wx;
    s->saved_y       = wy;
    s->saved_w       = ow;
    s->saved_h       = oh;
    s->minimized     = false;
    s->maximized     = false;
    s->pending_close = false;
    s->app           = app;
    s->win_handle    = handle;

    detail::z_push_front(slot_idx);
    Serial::info("TTOS_APP_OPEN id=%s", info->id);

    // Lifecycle: create -> Window created -> on_create -> focus -> on_open_path (sec 6.2)
    app->on_create(*handle);
    detail::flush_pending_closes();

    detail::WinSlot* after = detail::find_slot_by_id(win_id);
    if (after && after->active) {
        detail::focus_slot(detail::slot_index_of(after));
        detail::invalidate_dock();
        detail::invalidate_topbar();

        after = detail::find_slot_by_id(win_id);
        if (after && after->app && abs_path) {
            after->app->on_open_path(abs_path);
            detail::flush_pending_closes();
        }
    }

    return true;
}

bool Wm::open_path(const char* abs_path) {
    if (!abs_path || !*abs_path) {
        return false;
    }

    VfsStat st{};
    if (Vfs::stat(abs_path, &st) == TTOS_OK && st.file_type == VFS_TYPE_DIR) {
        return launch("files", abs_path);
    }

    if (ends_with_ci(abs_path, ".elf")) {
        int64_t r = ttos::proc::spawn(abs_path, nullptr, nullptr, 0);
        if (r < 0) {
            notify(NotifyLevel::ERROR, "Programm konnte nicht gestartet werden");
            return false;
        }
        return true;
    }

    if (starts_with(abs_path, "/apps/") && ends_with_ci(abs_path, ".ttapp")) {
        const char* base = abs_path + 6;
        const char* slash = base;
        for (const char* p = base; *p; ++p) {
            if (*p == '/') slash = p + 1;
        }
        size_t len = detail::str_len(slash);
        if (len > 6) {
            char app_id[16];
            size_t id_len = len - 6; // strip ".ttapp"
            if (id_len >= sizeof(app_id)) id_len = sizeof(app_id) - 1;
            for (size_t i = 0; i < id_len; ++i) {
                app_id[i] = to_lower_ascii(slash[i]);
            }
            app_id[id_len] = '\0';
            if (launch(app_id, nullptr)) {
                return true;
            }
        }
    }

    const AppInfo* info = ttos::apps::app_for_path(abs_path);
    if (info) {
        return launch(info->id, abs_path);
    }

    return launch("code", abs_path);
}

void Wm::notify(NotifyLevel level, const char* text) {
    detail::server_notify(level, text);
}

// ---------------------------------------------------------------------------
// Appearance / session
// ---------------------------------------------------------------------------

bool Wm::is_dark() {
    return detail::server_is_dark();
}

void Wm::set_dark(bool dark) {
    detail::server_set_dark(dark);
}

void Wm::show_unlock_dialog() {
    detail::server_show_unlock_dialog();
}

void Wm::open_spotlight(const char* initial_query) {
    detail::server_open_spotlight(initial_query);
}

// ---------------------------------------------------------------------------
// Introspection
// ---------------------------------------------------------------------------

size_t Wm::list_windows(WinListEntry* out, size_t max) {
    return detail::server_list_windows(out, max);
}

bool Wm::close_window(uint32_t win_id) {
    detail::WinSlot* s = detail::find_slot_by_id(win_id);
    if (!s) {
        return false;
    }
    int idx = detail::slot_index_of(s);
    if (idx < 0) {
        return false;
    }
    detail::request_close_slot(idx);
    return true;
}

// ---------------------------------------------------------------------------
// Sandbox permission prompts (sec 6.6)
// ---------------------------------------------------------------------------

int32_t Wm::prompt_open(uint32_t pid, const char* app_name, uint64_t cap) {
    return detail::server_prompt_open(pid, app_name, cap);
}

int32_t Wm::prompt_state(int32_t prompt_id) {
    return detail::server_prompt_state(prompt_id);
}

// ---------------------------------------------------------------------------
// User (ring-3) windows (sec 6.5)
// ---------------------------------------------------------------------------

int64_t Wm::uwin_create(uint32_t pid, const ttos_win_desc_t& desc,
                        uint64_t* surface_phys, size_t* surface_pages,
                        ttos_win_info_t* info) {
    if (pid == 0 || !surface_phys || !surface_pages || !info) {
        return TTOS_ERR_INVAL;
    }
    if (detail::count_uwin_for_pid(pid) >= TTOS_WIN_MAX_PER_PROC) {
        return TTOS_ERR_LIMIT;
    }

    int slot_idx = detail::alloc_slot_index();
    if (slot_idx < 0) {
        return TTOS_ERR_LIMIT;
    }

    int cw = clamp_i(static_cast<int>(desc.width), TTOS_WIN_MIN_W, TTOS_WIN_MAX_W);
    int ch = clamp_i(static_cast<int>(desc.height), TTOS_WIN_MIN_H, TTOS_WIN_MAX_H);
    int stride_px = cw;

    size_t bytes = static_cast<size_t>(cw) * static_cast<size_t>(ch) * 4ULL;
    size_t pages = (bytes + Pmm::PAGE_SIZE - 1ULL) / Pmm::PAGE_SIZE;
    if (pages == 0) {
        pages = 1;
    }

    uint64_t phys = Pmm::alloc_pages(pages);
    if (phys == 0) {
        return TTOS_ERR_NOMEM;
    }

    // Guarantee surface memory is zeroed before mapping into Ring 3 (sec 6.5, sec 9.5)
    void* virt = Pmm::phys_to_virt(phys);
    detail::secure_zero(virt, pages * Pmm::PAGE_SIZE);

    int ow = cw + 2;
    int oh = ch + Compositor::TITLEBAR_H + 2;
    int wx = detail::CASCADE_START_X;
    int wy = detail::CASCADE_START_Y;
    detail::next_cascade_pos(ow, oh, &wx, &wy);

    uint32_t win_id = detail::alloc_win_id();
    detail::WinSlot* s = detail::slot_at(slot_idx);
    s->active          = true;
    s->id              = win_id;
    s->owner_pid       = pid;
    detail::copy_ascii_cstr(s->app_id, sizeof(s->app_id), "user");
    if (desc.title[0] != '\0') {
        detail::copy_ascii(s->title, sizeof(s->title), desc.title, 55);
    } else {
        detail::copy_ascii_cstr(s->title, sizeof(s->title), "App");
    }
    s->x               = wx;
    s->y               = wy;
    s->w               = ow;
    s->h               = oh;
    s->saved_x         = wx;
    s->saved_y         = wy;
    s->saved_w         = ow;
    s->saved_h         = oh;
    s->minimized       = false;
    s->maximized       = false;
    s->pending_close   = false;
    s->app             = nullptr;
    s->win_handle      = nullptr;
    s->u_content_w     = cw;
    s->u_content_h     = ch;
    s->surface_phys    = phys;
    s->surface_pages   = pages;
    s->ev_head         = 0;
    s->ev_count        = 0;
    s->close_requested = false;
    s->close_req_ms    = 0;

    detail::focus_slot(slot_idx);
    detail::invalidate_dock();
    detail::invalidate_topbar();

    *surface_phys  = phys;
    *surface_pages = pages;

    *info = ttos_win_info_t{};
    info->surface   = 0;
    info->width     = cw;
    info->height    = ch;
    info->stride_px = stride_px;
    info->flags     = 0;
    info->_reserved = 0;

    return static_cast<int64_t>(win_id);
}

int64_t Wm::uwin_present(uint32_t pid, int64_t handle, const ttos_rect_t* dirty) {
    detail::WinSlot* s = detail::find_uwin(pid, handle);
    if (!s) {
        return TTOS_ERR_BADF;
    }

    if (!s->minimized) {
        if (!dirty) {
            detail::invalidate_slot_content_rect(*s, 0, 0, s->u_content_w, s->u_content_h);
        } else {
            int x0 = clamp_i(static_cast<int>(dirty->x), 0, s->u_content_w);
            int y0 = clamp_i(static_cast<int>(dirty->y), 0, s->u_content_h);
            int x1 = clamp_i(static_cast<int>(dirty->x + dirty->w), 0, s->u_content_w);
            int y1 = clamp_i(static_cast<int>(dirty->y + dirty->h), 0, s->u_content_h);
            if (x1 > x0 && y1 > y0) {
                detail::invalidate_slot_content_rect(*s, x0, y0, x1 - x0, y1 - y0);
            }
        }
    }

    return TTOS_OK;
}

int64_t Wm::uwin_poll(uint32_t pid, int64_t handle, ttos_event_t* out) {
    detail::WinSlot* s = detail::find_uwin(pid, handle);
    if (!s) {
        return TTOS_ERR_BADF;
    }
    if (!out) {
        return TTOS_ERR_INVAL;
    }
    if (s->ev_count == 0) {
        return 0;
    }

    *out = s->ev_queue[s->ev_head];
    s->ev_head = (s->ev_head + 1) % TTOS_WIN_EVENT_QUEUE;
    --s->ev_count;
    return 1;
}

int64_t Wm::uwin_set_title(uint32_t pid, int64_t handle, const char* title, size_t len) {
    detail::WinSlot* s = detail::find_uwin(pid, handle);
    if (!s) {
        return TTOS_ERR_BADF;
    }
    if (!title && len > 0) {
        return TTOS_ERR_INVAL;
    }
    size_t max_chars = (len > 55) ? 55 : len;
    detail::set_slot_title(*s, title, max_chars);
    return TTOS_OK;
}

int64_t Wm::uwin_destroy(uint32_t pid, int64_t handle) {
    detail::WinSlot* s = detail::find_uwin(pid, handle);
    if (!s) {
        return TTOS_ERR_BADF;
    }
    int idx = detail::slot_index_of(s);
    if (idx >= 0) {
        detail::destroy_slot_now(idx);
    }
    return TTOS_OK;
}

bool Wm::uwin_surface(uint32_t pid, int64_t handle, uint64_t* phys, size_t* pages) {
    detail::WinSlot* s = detail::find_uwin(pid, handle);
    if (!s) {
        return false;
    }
    if (phys)  *phys  = s->surface_phys;
    if (pages) *pages = s->surface_pages;
    return true;
}

void Wm::proc_exited(uint32_t pid) {
    detail::server_proc_exited(pid);
}

} // namespace ttos::gui
