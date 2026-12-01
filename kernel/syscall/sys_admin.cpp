#include "syscall/syscall.hpp"
#include "apps/registry.hpp"
#include "drivers/serial.hpp"
#include "drivers/timer.hpp"
#include "fs/vfs.hpp"
#include "gui/wm.hpp"
#include "mm/heap.hpp"
#include "power/power.hpp"
#include "ttos/abi/caps.h"
#include "ttos/abi/kernel_rust.h"
#include "ttos/abi/net.h"
#include "ttos/abi/sys.h"

/*
 * TTOS 1.0 - Administration, desktop integration & file system control,
 * syscalls 55..63 (spec rev 9 §4.12, §4.13, §4.14; DESKTOP ops 9..11 rev 10 §4.13, §7.27).
 *
 *   55 NET_FW_LIST      firewall rules / events              (SYSINFO)
 *   56 NET_FW_ADD       add a rule                           (SYS_ADMIN)
 *   57 NET_FW_REMOVE    remove a rule                        (SYS_ADMIN)
 *   58 SB_DB_LIST       permanent decisions of sandbox.db    (SYS_ADMIN)
 *   59 SB_DB_SET        insert / replace an entry            (SYS_ADMIN)
 *   60 SB_DB_REMOVE     remove one entry or clear all        (SYS_ADMIN)
 *   61 POWER            latch power off / reboot for pid 0   (SYS_ADMIN)
 *   62 DESKTOP          toasts, launching, windows, perf     (per operation)
 *   63 FS_CTL           TTFS statistics and the vault        (per operation)
 *
 * SYS_ADMIN is ASK, never stored and never pre-granted (§9.5); the prompt flow
 * is the restartable one of rev 7 §9.4. Desktop actions never touch ui::App
 * objects: LAUNCH, OPEN_PATH, CLOSE_WINDOW and HANDOFF only queue a request that
 * pid 0 executes (E17, E20). Handoff structs (4448 bytes) only live in kmalloc
 * buffers that are zeroed before kfree (rev 10 §4.5). Vault passwords are typed into a kernel popup that pid 0
 * checks (E18); this file only opens it and waits for its result.
 */

static_assert(TTOS_SYS_NET_FW_LIST == 55 && TTOS_SYS_NET_FW_ADD == 56 && TTOS_SYS_NET_FW_REMOVE == 57 &&
                  TTOS_SYS_SB_DB_LIST == 58 && TTOS_SYS_SB_DB_SET == 59 && TTOS_SYS_SB_DB_REMOVE == 60 &&
                  TTOS_SYS_POWER == 61 && TTOS_SYS_DESKTOP == 62 && TTOS_SYS_FS_CTL == 63 &&
                  TTOS_SYS_COUNT == 66,
              "syscall numbering (spec rev 9 4.4, rev 10 4.4)");
static_assert(TTOS_DESK_LIST_APPS == 9 && TTOS_DESK_HANDOFF == 10 && TTOS_DESK_TAKE_HANDOFF == 11,
              "DESKTOP operations (spec rev 10 4.13)");
static_assert(sizeof(ttos_app_entry_t) == 64 && sizeof(ttos_desk_handoff_t) == 4448,
              "DESKTOP structures (spec rev 10 10.12)");
static_assert(TTOS_HANDOFF_TEXT_MAX == sizeof(ttos_desk_handoff_t::text) &&
                  sizeof(ttos_desk_handoff_t::app_id) == sizeof(ttos_desk_launch_t::app_id),
              "handoff layout (spec rev 10 10.12)");

// ---- layout identity of the copied structures (spec rev 9 §10.11) -------------
#define TTOS_SAME_FIELD(a, b, f)                                                    \
    static_assert(offsetof(a, f) == offsetof(b, f) && sizeof(a::f) == sizeof(b::f), \
                  #a "." #f " == " #b "." #f)

static_assert(sizeof(ttos_fw_rule_t) == sizeof(ttnet_fw_rule_t), "firewall rule size");
TTOS_SAME_FIELD(ttos_fw_rule_t, ttnet_fw_rule_t, id);
TTOS_SAME_FIELD(ttos_fw_rule_t, ttnet_fw_rule_t, dir);
TTOS_SAME_FIELD(ttos_fw_rule_t, ttnet_fw_rule_t, action);
TTOS_SAME_FIELD(ttos_fw_rule_t, ttnet_fw_rule_t, proto);
TTOS_SAME_FIELD(ttos_fw_rule_t, ttnet_fw_rule_t, flags);
TTOS_SAME_FIELD(ttos_fw_rule_t, ttnet_fw_rule_t, port);
TTOS_SAME_FIELD(ttos_fw_rule_t, ttnet_fw_rule_t, pid);
TTOS_SAME_FIELD(ttos_fw_rule_t, ttnet_fw_rule_t, app);
TTOS_SAME_FIELD(ttos_fw_rule_t, ttnet_fw_rule_t, hits);

static_assert(sizeof(ttos_fw_event_t) == sizeof(ttnet_fw_event_t), "firewall event size");
TTOS_SAME_FIELD(ttos_fw_event_t, ttnet_fw_event_t, time_ms);
TTOS_SAME_FIELD(ttos_fw_event_t, ttnet_fw_event_t, dir);
TTOS_SAME_FIELD(ttos_fw_event_t, ttnet_fw_event_t, proto);
TTOS_SAME_FIELD(ttos_fw_event_t, ttnet_fw_event_t, reason);
TTOS_SAME_FIELD(ttos_fw_event_t, ttnet_fw_event_t, remote_addr);
TTOS_SAME_FIELD(ttos_fw_event_t, ttnet_fw_event_t, remote_port);
TTOS_SAME_FIELD(ttos_fw_event_t, ttnet_fw_event_t, local_port);
TTOS_SAME_FIELD(ttos_fw_event_t, ttnet_fw_event_t, pid);
TTOS_SAME_FIELD(ttos_fw_event_t, ttnet_fw_event_t, app);

static_assert(sizeof(ttos_sb_entry_t) == sizeof(ttsb_db_entry_t), "sandbox.db entry size");
TTOS_SAME_FIELD(ttos_sb_entry_t, ttsb_db_entry_t, app);
TTOS_SAME_FIELD(ttos_sb_entry_t, ttsb_db_entry_t, path);
TTOS_SAME_FIELD(ttos_sb_entry_t, ttsb_db_entry_t, elf_sha256);
TTOS_SAME_FIELD(ttos_sb_entry_t, ttsb_db_entry_t, allow);
TTOS_SAME_FIELD(ttos_sb_entry_t, ttsb_db_entry_t, deny);
TTOS_SAME_FIELD(ttos_sb_entry_t, ttsb_db_entry_t, updated);

static_assert(sizeof(ttos_fs_stats_t) == sizeof(ttfs_stats_t), "fs stats size");
TTOS_SAME_FIELD(ttos_fs_stats_t, ttfs_stats_t, total_blocks);
TTOS_SAME_FIELD(ttos_fs_stats_t, ttfs_stats_t, encrypted_writes);
TTOS_SAME_FIELD(ttos_fs_stats_t, ttfs_stats_t, stealth_mode);
TTOS_SAME_FIELD(ttos_fs_stats_t, ttfs_stats_t, unlocked);

static_assert(sizeof(ttos_wm_perf_t) == sizeof(ttos::gui::WmPerf), "wm perf size");
TTOS_SAME_FIELD(ttos_wm_perf_t, ttos::gui::WmPerf, frames);
TTOS_SAME_FIELD(ttos_wm_perf_t, ttos::gui::WmPerf, fps);
TTOS_SAME_FIELD(ttos_wm_perf_t, ttos::gui::WmPerf, frame_us_avg);
TTOS_SAME_FIELD(ttos_wm_perf_t, ttos::gui::WmPerf, frame_us_max);
TTOS_SAME_FIELD(ttos_wm_perf_t, ttos::gui::WmPerf, idle_ticks);

static_assert(sizeof(ttos_win_list_entry_t) == sizeof(ttos::gui::WinListEntry), "window list size");
TTOS_SAME_FIELD(ttos_win_list_entry_t, ttos::gui::WinListEntry, id);
TTOS_SAME_FIELD(ttos_win_list_entry_t, ttos::gui::WinListEntry, owner_pid);
TTOS_SAME_FIELD(ttos_win_list_entry_t, ttos::gui::WinListEntry, title);
TTOS_SAME_FIELD(ttos_win_list_entry_t, ttos::gui::WinListEntry, app_id);

static_assert(TTOS_FW_ALLOW == TTNET_FW_ALLOW && TTOS_FW_BLOCK == TTNET_FW_BLOCK &&
                  TTOS_FW_F_PERSIST == TTNET_FW_F_PERSIST,
              "firewall constants (spec rev 9 10.11)");
static_assert(TTOS_VAULT_NONE == TTFS_VAULT_NONE && TTOS_VAULT_LOCKED == TTFS_VAULT_LOCKED &&
                  TTOS_VAULT_UNLOCKED == TTFS_VAULT_UNLOCKED,
              "vault states (spec rev 9 10.11)");
static_assert(TTOS_NOTIFY_INFO == static_cast<unsigned>(ttos::gui::NotifyLevel::INFO) &&
                  TTOS_NOTIFY_ERROR == static_cast<unsigned>(ttos::gui::NotifyLevel::ERROR),
              "notify levels (spec rev 9 4.13)");
static_assert(TTOS_POWER_OFF == static_cast<unsigned>(ttos::power::Action::POWEROFF) &&
                  TTOS_POWER_REBOOT == static_cast<unsigned>(ttos::power::Action::REBOOT),
              "power actions (spec rev 9 4.12)");

namespace ttos::sys::detail {

namespace {

using ttos::drivers::Serial;
using ttos::drivers::Timer;
using ttos::fs::Vfs;
using ttos::gui::Wm;
using ttos::proc::detail::Task;

constexpr size_t   FW_LIST_MAX       = 32;    // NET_FW_LIST max (§4.12)
constexpr size_t   SB_LIST_MAX       = 32;    // SB_DB_LIST max (§4.12)
constexpr size_t   NOTIFY_TEXT_MAX   = 120;   // DESKTOP NOTIFY (§4.13)
constexpr uint32_t NOTIFY_PER_SECOND = 4;
constexpr uint64_t NOTIFY_WINDOW_MS  = 1000;
constexpr size_t   TAKE_PATH_MIN     = 256;   // DESKTOP TAKE_PATH (§4.13)
constexpr size_t   WIN_LIST_MAX      = ttos::gui::Wm::MAX_WINDOWS;   // 16
constexpr size_t   APP_ID_MAX        = sizeof(ttos_desk_launch_t::app_id);

static_assert(FW_LIST_MAX == TTNET_FW_RULES_MAX && FW_LIST_MAX == TTNET_FW_EVENTS_MAX,
              "firewall list limits");
static_assert(SB_LIST_MAX == TTSB_DB_ENTRIES_MAX, "sandbox.db limit");

void secure_free(void* p, size_t len) {
    if (!p) {
        return;
    }
    proc::detail::mem_zero(p, len);
    kfree(p);
}

// Copies `src` (bounded) to `dst` and replaces non-printable bytes by '?'
// (log hygiene; app names come from user memory).
void log_name(char* dst, size_t cap, const char* src, size_t src_max) {
    size_t i = 0;
    for (; i + 1 < cap && i < src_max && src[i] != '\0'; ++i) {
        const uint8_t c = static_cast<uint8_t>(src[i]);
        dst[i] = (c >= 0x20 && c <= 0x7E) ? static_cast<char>(c) : '?';
    }
    dst[i] = '\0';
}

// Well-formed UTF-8 (no overlongs, no surrogates, <= U+10FFFF) without bytes
// below `min_byte` (0x20: no control characters, 0x01: no NUL).
bool utf8_text_ok(const uint8_t* s, size_t len, uint8_t min_byte) {
    size_t i = 0;
    while (i < len) {
        const uint8_t c = s[i];
        if (c < min_byte) {
            return false;
        }
        if (c < 0x80) {
            ++i;
            continue;
        }
        size_t need = 0;
        uint32_t cp = 0;
        uint32_t min = 0;
        if (c >= 0xC2 && c <= 0xDF) {
            need = 1; cp = c & 0x1Fu; min = 0x80;
        } else if (c >= 0xE0 && c <= 0xEF) {
            need = 2; cp = c & 0x0Fu; min = 0x800;
        } else if (c >= 0xF0 && c <= 0xF4) {
            need = 3; cp = c & 0x07u; min = 0x10000;
        } else {
            return false;
        }
        if (need > len - i - 1) {
            return false;
        }
        for (size_t k = 1; k <= need; ++k) {
            const uint8_t cc = s[i + k];
            if ((cc & 0xC0u) != 0x80u) {
                return false;
            }
            cp = (cp << 6) | (cc & 0x3Fu);
        }
        if (cp < min || cp > 0x10FFFFu || (cp >= 0xD800u && cp <= 0xDFFFu)) {
            return false;
        }
        i += need + 1;
    }
    return true;
}

// Without control characters (DESKTOP NOTIFY, §4.13).
bool notify_text_ok(const uint8_t* s, size_t len) {
    return utf8_text_ok(s, len, 0x20);
}

bool ends_with_elf(const char* s) {
    const size_t n = proc::detail::str_len(s, TTOS_PATH_MAX);
    return n >= 4 && s[n - 4] == '.' && s[n - 3] == 'e' && s[n - 2] == 'l' && s[n - 1] == 'f';
}

// SYS_ADMIN through the prompt flow (popup "System verwalten ...", §4.12).
int64_t require_admin(Task* t) {
    return require_cap(t, TTOS_CAP_SYS_ADMIN);
}

bool vault_declared(const Task* t) {
    return (ttsb_declared(t->pid) & TTOS_CAP_VAULT) != 0;
}

// ---- DESKTOP operations (§4.13) ------------------------------------------------

int64_t desk_notify(Task* t, uint64_t arg, uint64_t buf_u, uint64_t len) {
    if (arg > TTOS_NOTIFY_ERROR) {
        return TTOS_ERR_INVAL;
    }
    if (len < 1 || len > NOTIFY_TEXT_MAX) {
        return TTOS_ERR_INVAL;
    }
    int64_t rc = require_cap(t, TTOS_CAP_GUI);
    if (rc != TTOS_OK) {
        return rc;
    }
    uint8_t text[NOTIFY_TEXT_MAX];
    rc = copy_from_user(text, buf_u, static_cast<size_t>(len));
    if (rc != TTOS_OK) {
        return rc;
    }
    if (!notify_text_ok(text, static_cast<size_t>(len))) {
        return TTOS_ERR_INVAL;
    }

    const uint64_t now = Timer::uptime_ms();
    if (t->notify_window_ms == 0 || now - t->notify_window_ms >= NOTIFY_WINDOW_MS) {
        t->notify_window_ms = (now == 0) ? 1 : now;
        t->notify_count = 0;
    }
    if (t->notify_count >= NOTIFY_PER_SECOND) {
        return TTOS_ERR_AGAIN;
    }
    ++t->notify_count;

    // "<manifest-name>: <text>"
    char msg[sizeof(t->name) + 2 + NOTIFY_TEXT_MAX + 1];
    size_t pos = 0;
    const size_t nlen = proc::detail::str_len(t->name, sizeof(t->name));
    proc::detail::mem_copy(msg, t->name, nlen);
    pos = nlen;
    msg[pos++] = ':';
    msg[pos++] = ' ';
    proc::detail::mem_copy(msg + pos, text, static_cast<size_t>(len));
    pos += static_cast<size_t>(len);
    msg[pos] = '\0';
    Wm::notify(static_cast<gui::NotifyLevel>(arg), msg);
    return TTOS_OK;
}

int64_t desk_launch(Task* t, uint64_t buf_u, uint64_t len) {
    if (len != sizeof(ttos_desk_launch_t)) {
        return TTOS_ERR_INVAL;
    }
    int64_t rc = require_cap(t, TTOS_CAP_GUI);
    if (rc != TTOS_OK) {
        return rc;
    }
    ttos_desk_launch_t req;
    rc = copy_from_user(&req, buf_u, sizeof(req));
    if (rc != TTOS_OK) {
        return rc;
    }
    if (proc::detail::str_len(req.app_id, APP_ID_MAX) >= APP_ID_MAX || req.app_id[0] == '\0') {
        return TTOS_ERR_INVAL;
    }
    const size_t plen = proc::detail::str_len(req.path, sizeof(req.path));
    if (plen >= sizeof(req.path)) {
        return TTOS_ERR_INVAL;   // not NUL-terminated
    }
    char norm[TTOS_PATH_MAX];
    norm[0] = '\0';
    if (plen > 0) {
        if (req.path[0] != '/') {
            return TTOS_ERR_INVAL;   // empty or absolute
        }
        const int nrc = Vfs::normalize("/", req.path, norm, sizeof(norm));
        if (nrc != TTOS_OK) {
            return nrc;
        }
        // Read capability of the path (incl. the vault flow, §4.14).
        rc = require_path_cap(t, norm, false);
        if (rc != TTOS_OK) {
            return rc;
        }
    }
    return Wm::queue_launch(t->pid, req.app_id, (plen > 0) ? norm : nullptr);
}

int64_t desk_open_path(Task* t, uint64_t buf_u, uint64_t len) {
    char norm[TTOS_PATH_MAX];
    int64_t rc = user_path(buf_u, len, norm);
    if (rc != TTOS_OK) {
        return rc;
    }
    rc = require_path_cap(t, norm, false);
    if (rc != TTOS_OK) {
        return rc;
    }
    if (ends_with_elf(norm)) {
        rc = require_cap(t, TTOS_CAP_PROC);
        if (rc != TTOS_OK) {
            return rc;
        }
    }
    fs::VfsStat st{};
    const int src = Vfs::stat(norm, &st);
    if (src != TTOS_OK) {
        return src;
    }
    return Wm::queue_open_path(t->pid, norm);
}

int64_t desk_take_path(Task* t, uint64_t buf_u, uint64_t len) {
    if (len < TAKE_PATH_MIN) {
        return TTOS_ERR_INVAL;
    }
    if (buf_u == 0 || !user_range_ok(buf_u, TAKE_PATH_MIN, true)) {
        return TTOS_ERR_FAULT;
    }
    char tmp[TAKE_PATH_MIN];
    proc::detail::mem_zero(tmp, sizeof(tmp));
    size_t n = Wm::take_open_path(t->pid, tmp, sizeof(tmp));
    if (n == 0) {
        return 0;
    }
    if (n > sizeof(tmp) - 1) {
        n = sizeof(tmp) - 1;
    }
    tmp[n] = '\0';
    const int64_t rc = copy_to_user(buf_u, tmp, n + 1);
    return (rc == TTOS_OK) ? static_cast<int64_t>(n) : rc;
}

int64_t desk_list_windows(Task* t, uint64_t buf_u, uint64_t len) {
    const size_t esz = sizeof(ttos_win_list_entry_t);
    if (len < esz || (len % esz) != 0) {
        return TTOS_ERR_INVAL;
    }
    int64_t rc = require_cap(t, TTOS_CAP_SYSINFO);
    if (rc != TTOS_OK) {
        return rc;
    }
    size_t max = static_cast<size_t>(len / esz);
    if (max > WIN_LIST_MAX) {
        max = WIN_LIST_MAX;
    }
    if (buf_u == 0 || !user_range_ok(buf_u, max * esz, true)) {
        return TTOS_ERR_FAULT;
    }
    auto* wins = static_cast<gui::WinListEntry*>(kzalloc(WIN_LIST_MAX * sizeof(gui::WinListEntry)));
    auto* out = static_cast<ttos_win_list_entry_t*>(kzalloc(WIN_LIST_MAX * esz));
    if (!wins || !out) {
        if (wins) {
            kfree(wins);
        }
        if (out) {
            kfree(out);
        }
        return TTOS_ERR_NOMEM;
    }
    size_t n = Wm::list_windows(wins, max);
    if (n > max) {
        n = max;
    }
    for (size_t i = 0; i < n; ++i) {
        out[i].id = wins[i].id;
        out[i].owner_pid = wins[i].owner_pid;
        proc::detail::str_copy(out[i].title, sizeof(out[i].title), wins[i].title);
        proc::detail::str_copy(out[i].app_id, sizeof(out[i].app_id), wins[i].app_id);
        out[i].focused = wins[i].focused ? 1 : 0;
        out[i].minimized = wins[i].minimized ? 1 : 0;
    }
    rc = TTOS_OK;
    if (n > 0) {
        rc = copy_to_user(buf_u, out, n * esz);
    }
    secure_free(out, WIN_LIST_MAX * esz);
    secure_free(wins, WIN_LIST_MAX * sizeof(gui::WinListEntry));
    return (rc == TTOS_OK) ? static_cast<int64_t>(n) : rc;
}

int64_t desk_close_window(Task* t, uint64_t arg) {
    const int64_t rc = require_admin(t);
    if (rc != TTOS_OK) {
        return rc;
    }
    const int64_t id = static_cast<int64_t>(arg);
    if (id <= 0 || id > static_cast<int64_t>(UINT32_MAX)) {
        return TTOS_ERR_NOENT;
    }
    return Wm::queue_close_window(static_cast<uint32_t>(id));
}

int64_t desk_perf(Task* t, uint64_t buf_u, uint64_t len) {
    if (len != sizeof(ttos_wm_perf_t)) {
        return TTOS_ERR_INVAL;
    }
    int64_t rc = require_cap(t, TTOS_CAP_SYSINFO);
    if (rc != TTOS_OK) {
        return rc;
    }
    if (buf_u == 0 || !user_range_ok(buf_u, sizeof(ttos_wm_perf_t), true)) {
        return TTOS_ERR_FAULT;
    }
    gui::WmPerf p{};
    proc::detail::mem_zero(&p, sizeof(p));
    Wm::perf(&p);
    ttos_wm_perf_t out;
    proc::detail::mem_zero(&out, sizeof(out));
    out.frames = p.frames;
    out.fps = p.fps;
    out.frame_us_avg = p.frame_us_avg;
    out.frame_us_max = p.frame_us_max;
    out.idle_ticks = p.idle_ticks;
    return copy_to_user(buf_u, &out, sizeof(out));
}

int64_t desk_unlock_dialog(Task* t) {
    const int64_t rc = require_cap(t, TTOS_CAP_GUI);
    if (rc != TTOS_OK) {
        return rc;
    }
    if (!Vfs::is_unlocked()) {
        Wm::show_unlock_dialog();
    }
    return TTOS_OK;
}

// ---- DESKTOP operations 9..11 (spec rev 10 §4.13, §7.27) -----------------------------

int64_t desk_list_apps(Task* t, uint64_t buf_u, uint64_t len) {
    const size_t esz = sizeof(ttos_app_entry_t);
    if (len < esz || (len % esz) != 0) {
        return TTOS_ERR_INVAL;
    }
    int64_t rc = require_cap(t, TTOS_CAP_SYSINFO);
    if (rc != TTOS_OK) {
        return rc;
    }
    const size_t apps_n = apps::app_count();
    size_t max = static_cast<size_t>(len / esz);
    if (max > apps_n) {
        max = apps_n;
    }
    if (max == 0) {
        return 0;
    }
    if (buf_u == 0 || !user_range_ok(buf_u, max * esz, true)) {
        return TTOS_ERR_FAULT;
    }
    auto* wins = static_cast<gui::WinListEntry*>(kzalloc(WIN_LIST_MAX * sizeof(gui::WinListEntry)));
    auto* out = static_cast<ttos_app_entry_t*>(kzalloc(max * esz));
    if (!wins || !out) {
        if (wins) {
            kfree(wins);
        }
        if (out) {
            kfree(out);
        }
        return TTOS_ERR_NOMEM;
    }
    size_t nwin = Wm::list_windows(wins, WIN_LIST_MAX);
    if (nwin > WIN_LIST_MAX) {
        nwin = WIN_LIST_MAX;
    }
    size_t n = 0;
    for (size_t i = 0; i < apps_n && n < max; ++i) {   // dock order = registry order
        const apps::AppInfo* a = apps::app_at(i);
        if (!a || !a->id) {
            continue;
        }
        ttos_app_entry_t& e = out[n++];
        proc::detail::str_copy(e.id, sizeof(e.id), a->id);
        proc::detail::str_copy(e.title, sizeof(e.title), a->title ? a->title : a->id);
        e.color = a->dock_color;
        e.pid = 0;
        e.flags = 0;
        if (a->program != nullptr) {
            e.flags |= TTOS_APP_F_PROGRAM;
            e.pid = Wm::app_pid(a->id);
            if (e.pid != 0) {
                e.flags |= TTOS_APP_F_RUNNING;
            }
        } else {
            // Built-in: running if one of its windows is open.
            for (size_t w = 0; w < nwin; ++w) {
                if (wins[w].owner_pid == 0 &&
                    proc::detail::str_len(wins[w].app_id, sizeof(wins[w].app_id)) < sizeof(wins[w].app_id) &&
                    proc::detail::str_eq(wins[w].app_id, a->id)) {
                    e.flags |= TTOS_APP_F_RUNNING;
                    break;
                }
            }
        }
    }
    rc = TTOS_OK;
    if (n > 0) {
        rc = copy_to_user(buf_u, out, n * esz);
    }
    secure_free(out, max * esz);
    secure_free(wins, WIN_LIST_MAX * sizeof(gui::WinListEntry));
    return (rc == TTOS_OK) ? static_cast<int64_t>(n) : rc;
}

// Static handoff table (spec rev 10 §7.27, FROZEN semantics).
struct HandoffRule {
    uint32_t    kind;
    const char* app_id;
    uint32_t    allowed_flags;
    uint32_t    min_len;
    uint32_t    max_len;
};

constexpr HandoffRule HANDOFF_RULES[] = {
    {TTOS_HANDOFF_TERM_LINE,    "term",     0u,                                         1u, 255u},
    {TTOS_HANDOFF_SEC_SCAN,     "sec",      0u,                                         1u, 191u},
    {TTOS_HANDOFF_SETTINGS_TAB, "settings", 0u,                                         1u, 32u},
    {TTOS_HANDOFF_AI_QUERY,     "ai",       TTOS_HANDOFF_F_PARAMS | TTOS_HANDOFF_F_LOG, 1u, TTOS_AI_PROMPT_MAX},
    {TTOS_HANDOFF_AI_ANSWER,    "ai",       TTOS_HANDOFF_F_COMPLETE,                    2u, TTOS_HANDOFF_TEXT_MAX},
};
static_assert(TTOS_AI_PROMPT_MAX == 4096 && TTOS_AI_PROMPT_MAX <= TTOS_HANDOFF_TEXT_MAX,
              "AI_QUERY text limit (spec rev 10 7.27)");

constexpr const char* SETTINGS_TABS[] = {
    "Darstellung", "Tastatur", "TTFS", "Sicherheit", "Netzwerk", "KI", "System", "Ueber",
};
constexpr uint32_t AI_ANSWER_SPLIT_MAX = 255;

const HandoffRule* handoff_rule(const char* app_id, uint32_t kind) {
    for (const HandoffRule& r : HANDOFF_RULES) {
        if (r.kind == kind && proc::detail::str_eq(r.app_id, app_id)) {
            return &r;
        }
    }
    return nullptr;
}

// "<ziel>[ <ports>]": printable ASCII, non-empty target, at most one separating
// space followed by a non-empty port list, no further spaces.
bool sec_scan_text_ok(const char* s, size_t len) {
    size_t spaces = 0;
    for (size_t i = 0; i < len; ++i) {
        const uint8_t c = static_cast<uint8_t>(s[i]);
        if (c < 0x20 || c > 0x7E) {
            return false;
        }
        if (c == ' ') {
            if (i == 0 || i + 1 == len || ++spaces > 1) {
                return false;
            }
        }
    }
    return true;
}

bool settings_tab_ok(const char* s, size_t len) {
    for (const char* name : SETTINGS_TABS) {
        const size_t n = proc::detail::str_len(name, 32);
        if (n != len) {
            continue;
        }
        bool same = true;
        for (size_t i = 0; i < n; ++i) {
            if (s[i] != name[i]) {
                same = false;
                break;
            }
        }
        if (same) {
            return true;
        }
    }
    return false;
}

// Checks h (already in kernel memory) in the order of §4.13 and normalises it.
int64_t handoff_check(ttos_desk_handoff_t* h) {
    if (proc::detail::str_len(h->app_id, sizeof(h->app_id)) >= sizeof(h->app_id)) {
        return TTOS_ERR_INVAL;   // not NUL-terminated within 16 bytes
    }
    if (h->app_id[0] == '\0' || apps::app_find(h->app_id) == nullptr) {
        return TTOS_ERR_NOENT;
    }
    const HandoffRule* rule = handoff_rule(h->app_id, h->kind);
    if (!rule) {
        return TTOS_ERR_INVAL;
    }
    if ((h->flags & ~rule->allowed_flags) != 0) {
        return TTOS_ERR_INVAL;
    }
    const uint32_t len = h->text_len;
    if (len < rule->min_len || len > rule->max_len || len > TTOS_HANDOFF_TEXT_MAX) {
        return TTOS_ERR_INVAL;
    }
    const auto* text = reinterpret_cast<const uint8_t*>(h->text);
    switch (h->kind) {
        case TTOS_HANDOFF_TERM_LINE:
            if (!utf8_text_ok(text, len, 0x20)) {   // no bytes < 0x20
                return TTOS_ERR_INVAL;
            }
            break;
        case TTOS_HANDOFF_SEC_SCAN:
            if (!sec_scan_text_ok(h->text, len)) {
                return TTOS_ERR_INVAL;
            }
            break;
        case TTOS_HANDOFF_SETTINGS_TAB:
            if (!settings_tab_ok(h->text, len)) {
                return TTOS_ERR_INVAL;
            }
            break;
        case TTOS_HANDOFF_AI_QUERY:
            if (!utf8_text_ok(text, len, 0x01)) {   // valid UTF-8 without NUL
                return TTOS_ERR_INVAL;
            }
            break;
        case TTOS_HANDOFF_AI_ANSWER:
            if (!utf8_text_ok(text, len, 0x01)) {
                return TTOS_ERR_INVAL;
            }
            // split 1..255 and < text_len, on a code point boundary.
            if (h->split < 1 || h->split > AI_ANSWER_SPLIT_MAX || h->split >= len ||
                (text[h->split] & 0xC0u) == 0x80u) {
                return TTOS_ERR_INVAL;
            }
            break;
        default:
            return TTOS_ERR_INVAL;
    }
    // Normalise: zero the unused text, params without F_PARAMS, split except AI_ANSWER.
    proc::detail::mem_zero(h->text + len, TTOS_HANDOFF_TEXT_MAX - len);
    if ((h->flags & TTOS_HANDOFF_F_PARAMS) == 0) {
        proc::detail::mem_zero(&h->params, sizeof(h->params));
    }
    if (h->kind != TTOS_HANDOFF_AI_ANSWER) {
        h->split = 0;
    }
    proc::detail::mem_zero(h->_pad, sizeof(h->_pad));
    const size_t idlen = proc::detail::str_len(h->app_id, sizeof(h->app_id));
    proc::detail::mem_zero(h->app_id + idlen, sizeof(h->app_id) - idlen);
    return TTOS_OK;
}

int64_t desk_handoff(Task* t, uint64_t buf_u, uint64_t len) {
    if (len != sizeof(ttos_desk_handoff_t)) {
        return TTOS_ERR_INVAL;
    }
    auto* h = static_cast<ttos_desk_handoff_t*>(kmalloc(sizeof(ttos_desk_handoff_t)));
    if (!h) {
        return TTOS_ERR_NOMEM;
    }
    int64_t rc = copy_from_user(h, buf_u, sizeof(*h));   // FAULT
    if (rc == TTOS_OK) {
        rc = handoff_check(h);                             // NOENT / INVAL
    }
    if (rc == TTOS_OK) {
        rc = require_cap(t, TTOS_CAP_GUI);                 // after op and arguments (§0.4.11)
    }
    if (rc == TTOS_OK) {
        h->from_pid = t->pid;
        rc = Wm::queue_handoff(t->pid, *h);                // 0 or LIMIT (E20)
    }
    secure_free(h, sizeof(*h));
    return rc;
}

int64_t desk_take_handoff(Task* t, uint64_t buf_u, uint64_t len) {
    if (len < sizeof(ttos_desk_handoff_t)) {
        return TTOS_ERR_INVAL;
    }
    if (buf_u == 0 || !user_range_ok(buf_u, sizeof(ttos_desk_handoff_t), true)) {
        return TTOS_ERR_FAULT;   // checked before the slot is emptied
    }
    auto* h = static_cast<ttos_desk_handoff_t*>(kzalloc(sizeof(ttos_desk_handoff_t)));
    if (!h) {
        return TTOS_ERR_NOMEM;
    }
    int64_t rc = Wm::take_handoff(t->pid, h);   // 1 = copied, 0 = none
    if (rc == 1) {
        const int64_t crc = copy_to_user(buf_u, h, sizeof(*h));
        if (crc != TTOS_OK) {
            rc = crc;
        }
    } else if (rc > 1) {
        rc = 0;
    }
    secure_free(h, sizeof(*h));
    return rc;
}

// ---- FS_CTL operations (§4.14) ---------------------------------------------------

int64_t fsctl_stats(Task* t, uint64_t buf_u, uint64_t len) {
    if (len != sizeof(ttos_fs_stats_t)) {
        return TTOS_ERR_INVAL;
    }
    int64_t rc = require_cap(t, TTOS_CAP_SYSINFO);
    if (rc != TTOS_OK) {
        return rc;
    }
    if (buf_u == 0 || !user_range_ok(buf_u, sizeof(ttos_fs_stats_t), true)) {
        return TTOS_ERR_FAULT;
    }
    const fs::TtfsStats s = Vfs::stats();
    ttos_fs_stats_t out;
    proc::detail::mem_zero(&out, sizeof(out));
    out.total_blocks = s.total_blocks;
    out.used_blocks = s.used_blocks;
    out.free_blocks = s.free_blocks;
    out.inode_count = s.inode_count;
    out.used_inodes = s.used_inodes;
    out.verified_reads = s.verified_reads;
    out.encrypted_writes = s.encrypted_writes;
    out.stealth_mode = s.stealth_mode ? 1 : 0;
    out.unlocked = s.unlocked ? 1 : 0;
    return copy_to_user(buf_u, &out, sizeof(out));
}

int64_t fsctl_vault_state(Task* t) {
    const int64_t rc = require_cap(t, TTOS_CAP_SYSINFO);
    if (rc != TTOS_OK) {
        return rc;
    }
    if (!Vfs::is_unlocked()) {
        return TTOS_ERR_LOCKED;
    }
    return static_cast<int64_t>(Vfs::vault_state());
}

int64_t fsctl_vault_unlock(Task* t) {
    // A popup of this syscall that is still open (or just finished) decides.
    if (t->restart.valid && t->restart.prompt_id > 0 && t->restart.vault_mode != 0) {
        return vault_popup(t, t->restart.vault_mode);
    }
    const int32_t d = ttsb_check(t->pid, TTOS_CAP_VAULT);
    if (d == TTSB_DENY) {
        return TTOS_ERR_PERM;
    }
    if (!Vfs::is_unlocked()) {
        return TTOS_ERR_LOCKED;
    }
    if (Vfs::vault_state() == Vfs::VAULT_NONE) {
        return TTOS_ERR_NOENT;
    }
    // Always a popup, also when the vault is open (conscious confirmation).
    return vault_popup(t, (d == TTSB_ALLOW) ? VAULT_MODE_UNLOCK : VAULT_MODE_ACCESS);
}

int64_t fsctl_vault_lock(Task* t) {
    if (!vault_declared(t)) {
        return TTOS_ERR_PERM;
    }
    if (!Vfs::is_unlocked()) {
        return TTOS_ERR_LOCKED;
    }
    if (Vfs::vault_state() == Vfs::VAULT_NONE) {
        return TTOS_ERR_NOENT;
    }
    Vfs::vault_lock();
    Serial::info("TTOS_VAULT_LOCK by=%u", t->pid);
    return TTOS_OK;
}

int64_t fsctl_vault_setup(Task* t) {
    if (t->restart.valid && t->restart.prompt_id > 0 && t->restart.vault_mode != 0) {
        return vault_popup(t, t->restart.vault_mode);
    }
    if (!vault_declared(t)) {
        return TTOS_ERR_PERM;
    }
    if (!Vfs::is_unlocked()) {
        return TTOS_ERR_LOCKED;
    }
    if (Vfs::stats().stealth_mode) {
        return TTOS_ERR_PERM;
    }
    if (Vfs::vault_state() != Vfs::VAULT_NONE) {
        return TTOS_ERR_EXIST;
    }
    return vault_popup(t, VAULT_MODE_SETUP);
}

} // namespace

// 55: NET_FW_LIST(what, out, max) -- spec rev 9 §4.12.
int64_t sys_net_fw_list(Task* t, uint64_t what, uint64_t out_u, uint64_t max_u) {
    if (what != TTOS_FW_LIST_RULES && what != TTOS_FW_LIST_EVENTS) {
        return TTOS_ERR_INVAL;
    }
    if (max_u < 1 || max_u > FW_LIST_MAX) {
        return TTOS_ERR_INVAL;
    }
    int64_t rc = require_cap(t, TTOS_CAP_SYSINFO);
    if (rc != TTOS_OK) {
        return rc;
    }
    const size_t max = static_cast<size_t>(max_u);
    static_assert(sizeof(ttnet_fw_rule_t) == sizeof(ttnet_fw_event_t), "56-byte entries");
    const size_t bytes = max * sizeof(ttnet_fw_rule_t);
    if (out_u == 0 || !user_range_ok(out_u, bytes, true)) {
        return TTOS_ERR_FAULT;
    }
    void* buf = kzalloc(bytes);
    if (!buf) {
        return TTOS_ERR_NOMEM;
    }
    size_t n = (what == TTOS_FW_LIST_RULES)
                   ? ttnet_fw_list(static_cast<ttnet_fw_rule_t*>(buf), max)
                   : ttnet_fw_events(static_cast<ttnet_fw_event_t*>(buf), max);   // newest first
    if (n > max) {
        n = max;
    }
    rc = TTOS_OK;
    if (n > 0) {
        rc = copy_to_user(out_u, buf, n * sizeof(ttnet_fw_rule_t));
    }
    secure_free(buf, bytes);
    return (rc == TTOS_OK) ? static_cast<int64_t>(n) : rc;
}

// 56: NET_FW_ADD(rule) -- spec rev 9 §4.12.
int64_t sys_net_fw_add(Task* t, uint64_t rule_u) {
    if (rule_u == 0) {
        return TTOS_ERR_FAULT;
    }
    int64_t rc = require_admin(t);
    if (rc != TTOS_OK) {
        return rc;
    }
    ttnet_fw_rule_t rule;
    rc = copy_from_user(&rule, rule_u, sizeof(rule));
    if (rc != TTOS_OK) {
        return rc;
    }
    rule.id = 0;     // assigned by net_sec
    rule.hits = 0;   // output only
    const int32_t id = ttnet_fw_add(&rule);   // PERSIST rules mark sandbox.db dirty
    if (id < 0) {
        return id;   // INVAL, LIMIT, EXIST
    }
    Serial::info("TTOS_FW_ADD id=%d by=%u", id, t->pid);
    return id;
}

// 57: NET_FW_REMOVE(rule_id) -- spec rev 9 §4.12.
int64_t sys_net_fw_remove(Task* t, uint64_t id_u) {
    int64_t rc = require_admin(t);
    if (rc != TTOS_OK) {
        return rc;
    }
    if (id_u == 0 || id_u > UINT32_MAX) {
        return TTOS_ERR_NOENT;
    }
    const uint32_t id = static_cast<uint32_t>(id_u);
    rc = ttnet_fw_remove(id);
    if (rc != TTOS_OK) {
        return rc;   // NOENT
    }
    Serial::info("TTOS_FW_REMOVE id=%u by=%u", id, t->pid);
    return TTOS_OK;
}

// 58: SB_DB_LIST(out, max) -- spec rev 9 §4.12.
int64_t sys_sb_db_list(Task* t, uint64_t out_u, uint64_t max_u) {
    int64_t rc = require_admin(t);
    if (rc != TTOS_OK) {
        return rc;
    }
    if (!Vfs::is_unlocked()) {
        return TTOS_ERR_LOCKED;
    }
    if (max_u < 1 || max_u > SB_LIST_MAX) {
        return TTOS_ERR_INVAL;
    }
    const size_t max = static_cast<size_t>(max_u);
    const size_t bytes = max * sizeof(ttsb_db_entry_t);
    if (out_u == 0 || !user_range_ok(out_u, bytes, true)) {
        return TTOS_ERR_FAULT;
    }
    auto* buf = static_cast<ttsb_db_entry_t*>(kzalloc(bytes));
    if (!buf) {
        return TTOS_ERR_NOMEM;
    }
    size_t n = ttsb_db_list(buf, max);
    if (n > max) {
        n = max;
    }
    rc = TTOS_OK;
    if (n > 0) {
        rc = copy_to_user(out_u, buf, n * sizeof(ttsb_db_entry_t));
    }
    secure_free(buf, bytes);
    return (rc == TTOS_OK) ? static_cast<int64_t>(n) : rc;
}

// 59: SB_DB_SET(entry) -- spec rev 9 §4.12.
int64_t sys_sb_db_set(Task* t, uint64_t entry_u) {
    int64_t rc = require_admin(t);
    if (rc != TTOS_OK) {
        return rc;
    }
    if (!Vfs::is_unlocked()) {
        return TTOS_ERR_LOCKED;
    }
    if (entry_u == 0) {
        return TTOS_ERR_FAULT;
    }
    auto* e = static_cast<ttsb_db_entry_t*>(kzalloc(sizeof(ttsb_db_entry_t)));
    if (!e) {
        return TTOS_ERR_NOMEM;
    }
    rc = copy_from_user(e, entry_u, sizeof(*e));
    if (rc == TTOS_OK) {
        // Rust checks NUL termination, normalized absolute path,
        // allow within TTSB_PERSISTABLE, deny within ALL_DEFINED, allow & deny == 0.
        rc = ttsb_db_set(e);
    }
    if (rc == TTOS_OK) {
        char app[sizeof(e->app)];
        log_name(app, sizeof(app), e->app, sizeof(e->app));
        Serial::info("TTOS_SBDB_SET app=%s by=%u", app, t->pid);
    }
    secure_free(e, sizeof(*e));
    return rc;
}

// 60: SB_DB_REMOVE(path, len) -- spec rev 9 §4.12.
int64_t sys_sb_db_remove(Task* t, uint64_t path_u, uint64_t len) {
    int64_t rc = require_admin(t);
    if (rc != TTOS_OK) {
        return rc;
    }
    if (!Vfs::is_unlocked()) {
        return TTOS_ERR_LOCKED;
    }
    if (len == 0) {
        ttsb_db_clear();
        Serial::info("TTOS_SBDB_CLEAR by=%u", t->pid);
        return TTOS_OK;
    }
    if (len >= TTOS_PATH_MAX) {
        return TTOS_ERR_NAMETOOLONG;
    }
    char path[TTOS_PATH_MAX];
    rc = copy_from_user(path, path_u, static_cast<size_t>(len));
    if (rc != TTOS_OK) {
        return rc;
    }
    path[len] = '\0';
    return ttsb_db_remove(reinterpret_cast<const uint8_t*>(path), static_cast<size_t>(len));
}

// 61: POWER(action) -- spec rev 9 §4.12.
int64_t sys_power(Task* t, uint64_t action) {
    if (action != TTOS_POWER_OFF && action != TTOS_POWER_REBOOT) {
        return TTOS_ERR_INVAL;
    }
    const int64_t rc = require_admin(t);
    if (rc != TTOS_OK) {
        return rc;
    }
    const bool reboot = (action == TTOS_POWER_REBOOT);
    // Only latches the request; pid 0 executes it (rev 7 §5.12, power.hpp).
    power::request(reboot ? power::Action::REBOOT : power::Action::POWEROFF, power::Reason::USER);
    Serial::info("TTOS_POWER_REQUEST action=%s by=%u", reboot ? "reboot" : "poweroff", t->pid);
    return TTOS_OK;
}

// 62: DESKTOP(op, arg, buf, len) -- spec rev 9 §4.13, rev 10 §4.13 (ops 9..11).
int64_t sys_desktop(Task* t, uint64_t op, uint64_t arg, uint64_t buf_u, uint64_t len) {
    switch (op) {
        case TTOS_DESK_NOTIFY:        return desk_notify(t, arg, buf_u, len);
        case TTOS_DESK_LAUNCH:        return desk_launch(t, buf_u, len);
        case TTOS_DESK_OPEN_PATH:     return desk_open_path(t, buf_u, len);
        case TTOS_DESK_TAKE_PATH:     return desk_take_path(t, buf_u, len);
        case TTOS_DESK_LIST_WINDOWS:  return desk_list_windows(t, buf_u, len);
        case TTOS_DESK_CLOSE_WINDOW:  return desk_close_window(t, arg);
        case TTOS_DESK_PERF:          return desk_perf(t, buf_u, len);
        case TTOS_DESK_UNLOCK_DIALOG: return desk_unlock_dialog(t);
        case TTOS_DESK_LIST_APPS:     return desk_list_apps(t, buf_u, len);
        case TTOS_DESK_HANDOFF:       return desk_handoff(t, buf_u, len);
        case TTOS_DESK_TAKE_HANDOFF:  return desk_take_handoff(t, buf_u, len);
        default:                      return TTOS_ERR_INVAL;
    }
}

// 63: FS_CTL(op, buf, len) -- spec rev 9 §4.14.
int64_t sys_fs_ctl(Task* t, uint64_t op, uint64_t buf_u, uint64_t len) {
    switch (op) {
        case TTOS_FSCTL_STATS:        return fsctl_stats(t, buf_u, len);
        case TTOS_FSCTL_VAULT_STATE:  return fsctl_vault_state(t);
        case TTOS_FSCTL_VAULT_UNLOCK: return fsctl_vault_unlock(t);
        case TTOS_FSCTL_VAULT_LOCK:   return fsctl_vault_lock(t);
        case TTOS_FSCTL_VAULT_SETUP:  return fsctl_vault_setup(t);
        default:                      return TTOS_ERR_INVAL;
    }
}

} // namespace ttos::sys::detail
