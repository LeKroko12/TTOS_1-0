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

int64_t Wm::launch_ex(const char* app_id, const char* abs_path) {
    if (!app_id || !*app_id) {
        return TTOS_ERR_INVAL;
    }

    const AppInfo* info = ttos::apps::app_find(app_id);
    if (!info) {
        return TTOS_ERR_NOENT;
    }

    // Ring-3 program app (spec rev 9 §6.13, §7.21)
    if (info->program != nullptr) {
        detail::ProgramAppEntry* pe = detail::find_prog_app_by_id(info->id);
        if (pe) {
            if (abs_path && *abs_path) {
                detail::set_open_path_for_pid(pe->pid, abs_path);
            }
            detail::WinSlot* first_win = detail::find_first_uwin_for_pid(pe->pid);
            if (first_win) {
                if (abs_path && *abs_path) {
                    ttos_event_t ev{};
                    ev.type = TTOS_EV_OPEN_PATH;
                    detail::push_user_event(*first_win, ev);
                }
                bool was_min = first_win->minimized;
                if (was_min) {
                    first_win->minimized = false;
                    detail::invalidate_dock();
                }
                int idx = detail::slot_index_of(first_win);
                if (idx >= 0) {
                    detail::focus_slot(idx);
                }
                if (was_min) {
                    ttos_event_t rev{};
                    rev.type = TTOS_EV_REDRAW;
                    detail::push_user_event(*first_win, rev);
                }
            }
            return static_cast<int64_t>(pe->pid);
        }

        int64_t r = ttos::proc::spawn(info->program, nullptr, nullptr, 0);
        if (r < 0) {
            Serial::info("TTOS_APP_FAIL id=%s err=%lld", info->id, static_cast<long long>(r));
            char msg[96];
            const char* title = (info->title && info->title[0]) ? info->title : info->id;
            size_t pos = 0;
            while (title[pos] && pos + 24 < sizeof(msg)) {
                msg[pos] = title[pos];
                ++pos;
            }
            const char* suffix = " konnte nicht starten";
            for (size_t i = 0; suffix[i] && pos + 1 < sizeof(msg); ++i) {
                msg[pos++] = suffix[i];
            }
            msg[pos] = '\0';
            detail::server_notify(NotifyLevel::ERROR, msg);
            return r;
        }

        uint32_t pid = static_cast<uint32_t>(r);
        detail::register_prog_app(info->id, pid);
        if (abs_path && *abs_path) {
            detail::set_open_path_for_pid(pid, abs_path);
        }
        Serial::info("TTOS_APP_OPEN id=%s pid=%u", info->id, static_cast<unsigned int>(pid));
        detail::invalidate_dock();
        return r;
    }

    // Built-in app: single instance per app_id (sec 6.2)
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
        return TTOS_OK;
    }

    int slot_idx = detail::alloc_slot_index();
    if (slot_idx < 0) {
        detail::server_notify(NotifyLevel::WARN, "Maximale Fensteranzahl erreicht");
        return TTOS_ERR_LIMIT;
    }

    if (!info->create) {
        return TTOS_ERR_INVAL;
    }

    ttos::ui::App* app = info->create();
    if (!app) {
        detail::server_notify(NotifyLevel::ERROR, "App konnte nicht gestartet werden");
        return TTOS_ERR_NOMEM;
    }

    uint32_t win_id = detail::alloc_win_id();
    auto* handle = new detail::ServerWindow(win_id);
    if (!handle) {
        delete app;
        return TTOS_ERR_NOMEM;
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

    return TTOS_OK;
}

bool Wm::launch(const char* app_id, const char* abs_path) {
    return launch_ex(app_id, abs_path) >= 0;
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
// Clipboard focus & Power / Performance (spec rev 7 §4.7, §5.12, §6.7, §6.11)
// ---------------------------------------------------------------------------

uint32_t Wm::focused_pid() {
    return detail::server_focused_pid();
}

void Wm::show_power_dialog(bool reboot) {
    detail::server_show_power_dialog(reboot);
}

void Wm::shutdown_begin(bool reboot) {
    detail::server_shutdown_begin(reboot);
}

void Wm::shutdown_final() {
    detail::server_shutdown_final();
}

void Wm::perf(WmPerf* out) {
    detail::server_perf(out);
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
    if ((desc.flags & ~TTOS_WIN_F_RESIZABLE) != 0) {
        return TTOS_ERR_INVAL;
    }
    if (detail::count_uwin_for_pid(pid) >= TTOS_WIN_MAX_PER_PROC) {
        return TTOS_ERR_LIMIT;
    }

    int slot_idx = detail::alloc_slot_index();
    if (slot_idx < 0) {
        return TTOS_ERR_LIMIT;
    }

    bool resizable = (desc.flags & TTOS_WIN_F_RESIZABLE) != 0;
    int cw = clamp_i(static_cast<int>(desc.width), TTOS_WIN_MIN_W, TTOS_WIN_MAX_W);
    int ch = clamp_i(static_cast<int>(desc.height), TTOS_WIN_MIN_H, TTOS_WIN_MAX_H);
    int stride_px = resizable ? TTOS_WIN_MAX_W : cw;
    int alloc_h = resizable ? TTOS_WIN_MAX_H : ch;

    size_t bytes = static_cast<size_t>(stride_px) * static_cast<size_t>(alloc_h) * 4ULL;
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
    detail::ProgramAppEntry* pe = detail::find_prog_app_by_pid(pid);
    if (pe) {
        detail::copy_ascii_cstr(s->app_id, sizeof(s->app_id), pe->app_id);
        if (!pe->window_logged) {
            pe->window_logged = true;
            Serial::info("TTOS_APP_WINDOW id=%s pid=%u win=%u",
                         pe->app_id,
                         static_cast<unsigned int>(pid),
                         static_cast<unsigned int>(win_id));
        }
    } else {
        detail::copy_ascii_cstr(s->app_id, sizeof(s->app_id), "user");
    }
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
    s->u_stride_px     = stride_px;
    s->u_resizable     = resizable;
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
    info->flags     = desc.flags;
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

int64_t Wm::queue_launch(uint32_t from_pid, const char* app_id, const char* abs_path_or_null) {
    return detail::server_queue_launch(from_pid, app_id, abs_path_or_null);
}

int64_t Wm::queue_open_path(uint32_t from_pid, const char* abs_path) {
    return detail::server_queue_open_path(from_pid, abs_path);
}

int64_t Wm::queue_close_window(uint32_t win_id) {
    return detail::server_queue_close_window(win_id);
}

size_t Wm::take_open_path(uint32_t pid, char* out, size_t cap) {
    return detail::server_take_open_path(pid, out, cap);
}

int64_t Wm::uwin_pending(uint32_t pid, int64_t handle) {
    detail::WinSlot* s = detail::find_uwin(pid, handle);
    if (!s) {
        return TTOS_ERR_BADF;
    }
    return (s->ev_count > 0) ? 1 : 0;
}

int32_t Wm::vault_prompt_open(uint32_t pid, const char* app_name, uint32_t mode) {
    return detail::server_vault_prompt_open(pid, app_name, mode);
}

static bool handoff_pair_valid(const char* app_id, uint32_t kind) {
    if (!app_id) return false;
    if (detail::str_eq(app_id, "term")     && kind == TTOS_HANDOFF_TERM_LINE)    return true;
    if (detail::str_eq(app_id, "sec")      && kind == TTOS_HANDOFF_SEC_SCAN)     return true;
    if (detail::str_eq(app_id, "settings") && kind == TTOS_HANDOFF_SETTINGS_TAB) return true;
    if (detail::str_eq(app_id, "ai")       && (kind == TTOS_HANDOFF_AI_QUERY ||
                                               kind == TTOS_HANDOFF_AI_ANSWER))  return true;
    return false;
}

int64_t Wm::handoff(uint32_t from_pid, const ttos_desk_handoff_t& h) {
    // Verify app_id is NUL-terminated within 16 bytes
    bool nul_ok = false;
    for (size_t i = 0; i < sizeof(h.app_id); ++i) {
        if (h.app_id[i] == '\0') {
            nul_ok = true;
            break;
        }
    }
    if (!nul_ok || h.app_id[0] == '\0') {
        return TTOS_ERR_INVAL;
    }

    const AppInfo* info = ttos::apps::app_find(h.app_id);
    if (!info) {
        return TTOS_ERR_NOENT;
    }
    if (!handoff_pair_valid(info->id, h.kind)) {
        return TTOS_ERR_INVAL;
    }

    Serial::info("TTOS_HANDOFF app=%s kind=%u from=%u",
                 info->id,
                 static_cast<unsigned int>(h.kind),
                 static_cast<unsigned int>(from_pid));

    // Built-in target
    if (info->create != nullptr) {
        size_t tlen = (h.text_len <= TTOS_HANDOFF_TEXT_MAX) ? h.text_len : TTOS_HANDOFF_TEXT_MAX;
        return static_cast<int64_t>(ttos::apps::app_handoff(info->id, h.kind, h.text, tlen));
    }

    // Ring-3 program-app target
    if (info->program != nullptr) {
        uint32_t pid = app_pid(info->id);
        if (pid != 0) {
            int64_t sr = detail::server_set_handoff_for_pid(pid, from_pid, h);
            if (sr < 0) {
                return sr;
            }
            detail::WinSlot* first_win = detail::find_first_uwin_for_pid(pid);
            if (first_win) {
                ttos_event_t ev{};
                ev.type = TTOS_EV_HANDOFF;
                detail::push_user_event(*first_win, ev);

                bool was_min = first_win->minimized;
                if (was_min) {
                    first_win->minimized = false;
                    detail::invalidate_dock();
                }
                int idx = detail::slot_index_of(first_win);
                if (idx >= 0) {
                    detail::focus_slot(idx);
                }
                if (was_min) {
                    ttos_event_t rev{};
                    rev.type = TTOS_EV_REDRAW;
                    detail::push_user_event(*first_win, rev);
                }
            }
            return TTOS_OK;
        }

        int64_t r = launch_ex(info->id, nullptr);
        if (r < 0) {
            return r;
        }
        return detail::server_set_handoff_for_pid(static_cast<uint32_t>(r), from_pid, h);
    }

    return TTOS_ERR_INVAL;
}

int64_t Wm::queue_handoff(uint32_t from_pid, const ttos_desk_handoff_t& h) {
    return detail::server_queue_handoff(from_pid, h);
}

int64_t Wm::take_handoff(uint32_t pid, ttos_desk_handoff_t* out) {
    return detail::server_take_handoff(pid, out);
}

int64_t Wm::queue_session(uint32_t action, int64_t arg) {
    return detail::server_queue_session(action, arg);
}

uint32_t Wm::app_pid(const char* app_id) {
    detail::ProgramAppEntry* pe = detail::find_prog_app_by_id(app_id);
    return pe ? pe->pid : 0U;
}

void Wm::proc_exited(uint32_t pid) {
    detail::server_proc_exited(pid);
}

} // namespace ttos::gui
