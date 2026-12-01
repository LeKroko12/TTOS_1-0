#include "gui/compositor.hpp"

#include "apps/registry.hpp"
#include "drivers/framebuffer.hpp"
#include "drivers/keyboard.hpp"
#include "drivers/rtc.hpp"
#include "drivers/serial.hpp"
#include "drivers/timer.hpp"
#include "fs/vfs.hpp"
#include "gui/cursor.hpp"
#include "gui/font.hpp"
#include "gui/server_internal.hpp"
#include "gui/ui.hpp"
#include "gui/utf8.hpp"
#include "gui/wm.hpp"
#include "mm/heap.hpp"
#include "mm/pmm.hpp"
#include "power/power.hpp"
#include "proc/proc.hpp"
#include "ttos/abi/ai.h"
#include "ttos/abi/caps.h"
#include "ttos/abi/kernel_rust.h"
#include "ttos/abi/net.h"
#include "ttos/abi/sys.h"
#include "ttos/abi/types.h"
#include "ttos/abi/win.h"

namespace ttos::gui {

using ttos::apps::AnswerState;
using ttos::apps::AppInfo;
using ttos::apps::LaunchKind;
using ttos::apps::LaunchResult;
using ttos::drivers::DateTime;
using ttos::drivers::Framebuffer;
using ttos::drivers::KeyEvent;
using ttos::drivers::KeySpecial;
using ttos::drivers::Rtc;
using ttos::drivers::Serial;
using ttos::drivers::Timer;
using ttos::fs::Vfs;
using ttos::mm::Pmm;
using ttos::ui::ButtonKind;
using ttos::ui::LineEdit;
using ttos::ui::MouseEvent;
using ttos::ui::MouseKind;
using ttos::ui::Rect;
using ttos::ui::rect_contains;

namespace {

enum DragMode : uint8_t {
    DRAG_NONE    = 0,
    DRAG_MOVE    = 1,
    DRAG_RESIZE  = 2,
    DRAG_CONTENT = 3,
};

// All server state is trivially constructible (no .init_array entries).
detail::WinSlot      g_slots[Wm::MAX_WINDOWS]{};
int                  g_z_order[Wm::MAX_WINDOWS]{};
size_t               g_z_count = 0;
uint32_t             g_next_win_id = 1;
int                  g_cascade_idx = 0;
uint32_t             g_focused_id = 0;

constexpr uint32_t COLOR_STATUS_DANGER = 0xFFFF3B30U;

ThemeMode            g_theme = ThemeMode::LIGHT;
bool                 g_stealth = false;

bool                 g_sysmenu_open = false;
bool                 g_netmenu_open = false;
ttos_net_info_t      g_net_info{};
bool                 g_last_killswitch = false;
ttos_ai_info_t       g_ai_info{};

bool                 g_spotlight_open = false;
LineEdit*            g_spotlight_edit = nullptr;
LaunchResult         g_spotlight_results[8]{};
size_t               g_spotlight_count = 0;
int                  g_spotlight_sel = 0;
bool                 g_spotlight_answer_mode = false;
AnswerState          g_spotlight_answer_state = AnswerState::IDLE;
char                 g_spotlight_answer_buf[4096]{};
size_t               g_spotlight_answer_len = 0;

bool                 g_unlock_open = false;
bool                 g_unlock_error = false;
LineEdit*            g_unlock_edit = nullptr;

bool                 g_power_dialog_open = false;
bool                 g_power_dialog_reboot = false;
bool                 g_shutdown_active = false;

detail::ToastEntry   g_toasts[detail::MAX_TOASTS]{};
detail::PromptEntry  g_prompts[detail::PROMPT_SLOTS]{};
int32_t              g_next_prompt_id = 1;

// Vault / password-change prompt modal state (spec rev 9 §6.14, rev 10 §6.15)
LineEdit*            g_vault_pw1 = nullptr;
LineEdit*            g_vault_pw2 = nullptr;
LineEdit*            g_vault_pw3 = nullptr;
int32_t              g_vault_active_id = 0;
int                  g_vault_focus = 0;
char                 g_vault_err[96]{};

// Ring-3 program apps & pending open-path / handoff storage (spec rev 9 §6.13, rev 10 §6.16)
constexpr size_t     MAX_PROG_APPS = 16;
detail::ProgramAppEntry g_prog_apps[MAX_PROG_APPS]{};

struct OpenPathEntry {
    bool     active;
    uint32_t pid;
    char     path[256];
};
OpenPathEntry        g_open_paths[MAX_PROG_APPS]{};

struct HandoffSlot {
    bool                 active;
    uint32_t             pid;
    ttos_desk_handoff_t* data;
};
HandoffSlot          g_handoff_slots[MAX_PROG_APPS]{};

struct QueuedHandoff {
    uint32_t             from_pid;
    ttos_desk_handoff_t* data;
};
constexpr size_t     HANDOFF_QUEUE_MAX = 4;
QueuedHandoff        g_handoff_queue[HANDOFF_QUEUE_MAX]{};
size_t               g_handoff_q_head = 0;
size_t               g_handoff_q_count = 0;

// Desktop request queue executed by pid 0 (spec rev 9 §4.13, §6.13, E17; rev 10 E20)
enum class DeskOp : uint8_t {
    NONE              = 0,
    LAUNCH            = 1,
    OPEN_PATH         = 2,
    CLOSE_WIN         = 3,
    SESSION_THEME     = 4,
    SESSION_TTFS_LOCK = 5,
};
struct DeskReq {
    DeskOp   op;
    uint32_t from_pid;
    uint32_t win_id;
    int64_t  session_arg;
    char     app_id[16];
    char     path[256];
};
constexpr size_t     DESK_QUEUE_MAX = 8;
DeskReq              g_desk_queue[DESK_QUEUE_MAX]{};
size_t               g_desk_q_head = 0;
size_t               g_desk_q_count = 0;

int                  g_hovered_dock = -1;

DragMode             g_drag_mode = DRAG_NONE;
uint32_t             g_drag_win_id = 0;
int                  g_drag_off_x = 0;
int                  g_drag_off_y = 0;
int                  g_resize_mx0 = 0;
int                  g_resize_my0 = 0;
int                  g_resize_w0 = 0;
int                  g_resize_h0 = 0;

uint8_t              g_prev_btns = 0;
int                  g_prev_mx = -1;
int                  g_prev_my = -1;
bool                 g_mod_shift = false;
bool                 g_mod_ctrl = false;
bool                 g_mod_alt = false;

uint64_t             g_last_app_tick_ms = 0;
uint64_t             g_last_sec = 0;
bool                 g_last_vfs_unlocked = false;
char                 g_last_clock_str[16]{};
bool                 g_last_net_prompt = false;

// R-FPS2: Damage list up to 32 rectangles with merging / bounding-box overflow
constexpr size_t     MAX_DAMAGE_RECTS = 32;
Rect                 g_damage[MAX_DAMAGE_RECTS]{};
size_t               g_damage_count = 0;

// R-FPS1, R-FPS7, R-FPS8: Frame pacing & performance counters
uint64_t             g_last_frame_ms = 0;
bool                 g_has_rendered_once = false;
bool                 g_desktop_ready_logged = false;
uint64_t             g_perf_frames = 0;
uint32_t             g_perf_fps = 0;
uint32_t             g_perf_max_us = 0;
uint32_t             g_perf_idle_ticks = 0;
uint64_t             g_perf_sec_start_ms = 0;
uint32_t             g_perf_sec_frames = 0;
uint32_t             g_perf_sec_idle = 0;
uint32_t             g_frame_us_ring[64]{};
size_t               g_frame_us_idx = 0;
size_t               g_frame_us_count = 0;

// ---------------------------------------------------------------------------
// Small pure helpers
// ---------------------------------------------------------------------------

inline int clamp_i(int v, int lo, int hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

inline bool pt_in_circle(int px, int py, int cx, int cy, int r) {
    int dx = px - cx;
    int dy = py - cy;
    return (dx * dx + dy * dy) <= (r * r);
}

inline bool rects_intersect(int ax, int ay, int aw, int ah, int bx, int by, int bw, int bh) {
    return ax < (bx + bw) && (ax + aw) > bx && ay < (by + bh) && (ay + ah) > by;
}

size_t append_str(char* dst, size_t pos, size_t cap, const char* src) {
    if (!dst || cap == 0) return 0;
    if (!src) src = "";
    while (*src && pos + 1 < cap) {
        uint8_t u = static_cast<uint8_t>(*src++);
        dst[pos++] = (u >= 0x20U && u <= 0x7EU) ? static_cast<char>(u) : ' ';
    }
    dst[pos] = '\0';
    return pos;
}

size_t append_uint(char* dst, size_t pos, size_t cap, uint64_t val) {
    char tmp[24];
    int len = 0;
    if (val == 0) {
        tmp[len++] = '0';
    } else {
        while (val > 0 && len < 23) {
            tmp[len++] = static_cast<char>('0' + (val % 10ULL));
            val /= 10ULL;
        }
    }
    for (int i = len - 1; i >= 0 && pos + 1 < cap; --i) {
        dst[pos++] = tmp[i];
    }
    if (pos < cap) {
        dst[pos] = '\0';
    }
    return pos;
}

size_t append_rate(char* dst, size_t pos, size_t cap, uint32_t rate) {
    if (rate < 1000U) {
        pos = append_uint(dst, pos, cap, rate);
        return append_str(dst, pos, cap, "B");
    }
    if (rate < 10000U) {
        uint32_t whole = rate / 1000U;
        uint32_t frac = (rate % 1000U) / 100U;
        pos = append_uint(dst, pos, cap, whole);
        pos = append_str(dst, pos, cap, ".");
        pos = append_uint(dst, pos, cap, frac);
        return append_str(dst, pos, cap, "K");
    }
    if (rate < 1000000U) {
        pos = append_uint(dst, pos, cap, rate / 1000U);
        return append_str(dst, pos, cap, "K");
    }
    uint32_t whole = rate / 1000000U;
    uint32_t frac = (rate % 1000000U) / 100000U;
    pos = append_uint(dst, pos, cap, whole);
    pos = append_str(dst, pos, cap, ".");
    pos = append_uint(dst, pos, cap, frac);
    return append_str(dst, pos, cap, "M");
}

void format_net_rates(char* dst, size_t cap, uint32_t tx_rate, uint32_t rx_rate) {
    size_t pos = append_str(dst, 0, cap, "^");
    pos = append_rate(dst, pos, cap, tx_rate);
    pos = append_str(dst, pos, cap, " v");
    append_rate(dst, pos, cap, rx_rate);
}

size_t append_ipv4(char* dst, size_t pos, size_t cap, const uint8_t ip[4]) {
    for (int i = 0; i < 4; ++i) {
        if (i > 0) {
            pos = append_str(dst, pos, cap, ".");
        }
        pos = append_uint(dst, pos, cap, ip[i]);
    }
    return pos;
}

void draw_pill(int x, int y, int w, int h, int radius, uint32_t bg, uint32_t border, uint32_t fg, const char* text, bool bold) {
    if (w <= 0 || h <= 0) return;
    if ((bg >> 24) > 0) {
        Framebuffer::draw_rounded_rect(x, y, w, h, radius, bg);
    }
    if ((border >> 24) > 0) {
        Framebuffer::draw_rounded_rect_outline(x, y, w, h, radius, 1, border);
    }
    if (text && *text) {
        int tw = Font::measure_string(text, 1, bold);
        int tx = x + (w - tw) / 2;
        if (tx < x + 4) tx = x + 4;
        int ty = y + (h - Font::line_height(1)) / 2 + 1;
        Font::draw_string(tx, ty, text, fg, 1, bold);
    }
}

uint16_t current_mods_mask() {
    uint16_t m = 0;
    if (g_mod_shift) m |= TTOS_MOD_SHIFT;
    if (g_mod_ctrl)  m |= TTOS_MOD_CTRL;
    if (g_mod_alt)   m |= TTOS_MOD_ALT;
    return m;
}

// ---------------------------------------------------------------------------
// Layout rectangles
// ---------------------------------------------------------------------------

struct TopbarLayout {
    Rect tt_btn;
    Rect ttfs_badge;
    Rect net_widget;
    Rect ai_btn;
    Rect clock_rect;
};

TopbarLayout compute_topbar_layout() {
    int sw = Framebuffer::width();
    TopbarLayout l{};
    l.tt_btn = Rect{10, 4, 28, 20};

    int rx = sw - 8;

    int clock_w = 64;
    rx -= clock_w;
    l.clock_rect = Rect{rx, 4, clock_w, 20};
    rx -= 8;

    int ai_w = 34;
    rx -= ai_w;
    l.ai_btn = Rect{rx, 4, ai_w, 20};
    rx -= 8;

    int net_w = 150;
    rx -= net_w;
    l.net_widget = Rect{rx, 4, net_w, 20};
    rx -= 8;

    int ttfs_w = g_stealth ? 164 : (Vfs::is_unlocked() ? 114 : 136);
    rx -= ttfs_w;
    l.ttfs_badge = Rect{rx, 4, ttfs_w, 20};

    return l;
}

bool sysmenu_has_vault_lock() {
    return Vfs::vault_state() == Vfs::VAULT_UNLOCKED;
}

Rect sysmenu_rect() {
    int extra = sysmenu_has_vault_lock() ? 3 : 2;
    // 4 base items (28 px each) + 8 px separator + extra items (28 px each) + 16 px padding
    int h = 16 + (4 + extra) * 28 + 8;
    return Rect{8, Compositor::TOPBAR_HEIGHT + 4, 224, h};
}

Rect netmenu_rect() {
    TopbarLayout l = compute_topbar_layout();
    constexpr int w = 304;
    constexpr int h = 156;
    int x = l.net_widget.x + l.net_widget.w - w;
    if (x < 8) x = 8;
    return Rect{x, Compositor::TOPBAR_HEIGHT + 4, w, h};
}

Rect unlock_modal_rect() {
    int sw = Framebuffer::width();
    int sh = Framebuffer::height();
    int w = 460;
    int h = 220;
    return Rect{(sw - w) / 2, (sh - h) / 2, w, h};
}

Rect prompt_modal_rect() {
    int sw = Framebuffer::width();
    int sh = Framebuffer::height();
    int w = 560;
    int h = 244;
    return Rect{(sw - w) / 2, (sh - h) / 2, w, h};
}

Rect vault_modal_rect(uint32_t mode) {
    int sw = Framebuffer::width();
    int sh = Framebuffer::height();
    int w = 520;
    int h = 244;
    if (mode == 3U) {
        h = 296;
    } else if (mode == 4U || mode == 5U) {
        h = 356;
    }
    return Rect{(sw - w) / 2, (sh - h) / 2, w, h};
}

Rect power_modal_rect() {
    int sw = Framebuffer::width();
    int sh = Framebuffer::height();
    int w = 480;
    int h = g_stealth ? 204 : 180;
    return Rect{(sw - w) / 2, (sh - h) / 2, w, h};
}

void format_clock_str(char out[16]) {
    DateTime dt{};
    if (Rtc::now(&dt)) {
        out[0] = static_cast<char>('0' + (dt.hour / 10));
        out[1] = static_cast<char>('0' + (dt.hour % 10));
        out[2] = ':';
        out[3] = static_cast<char>('0' + (dt.minute / 10));
        out[4] = static_cast<char>('0' + (dt.minute % 10));
        out[5] = '\0';
    } else {
        uint64_t sec = Timer::uptime_seconds();
        uint64_t hh = (sec / 3600ULL) % 24ULL;
        uint64_t mm = (sec / 60ULL) % 60ULL;
        out[0] = static_cast<char>('0' + (hh / 10ULL));
        out[1] = static_cast<char>('0' + (hh % 10ULL));
        out[2] = ':';
        out[3] = static_cast<char>('0' + (mm / 10ULL));
        out[4] = static_cast<char>('0' + (mm % 10ULL));
        out[5] = '\0';
    }
}

bool net_info_topbar_differs(const ttos_net_info_t& a, const ttos_net_info_t& b) {
    return a.present != b.present ||
           a.link_up != b.link_up ||
           a.configured != b.configured ||
           a.dhcp_state != b.dhcp_state ||
           a.killswitch != b.killswitch ||
           a.tx_rate != b.tx_rate ||
           a.rx_rate != b.rx_rate ||
           a.last_block_ms != b.last_block_ms ||
           a.in_blocked != b.in_blocked ||
           a.active_conns != b.active_conns;
}

constexpr size_t SPOTLIGHT_ANSWER_MAX_LINES = 8;
constexpr int    SPOTLIGHT_ANSWER_LINE_H    = 18;
constexpr int    SPOTLIGHT_ANSWER_STATUS_Y  = 64;
constexpr int    SPOTLIGHT_ANSWER_TEXT_Y    = 88;
constexpr int    SPOTLIGHT_ANSWER_SEP_Y     = 238;
constexpr int    SPOTLIGHT_ANSWER_FOOTER_Y  = 246;
constexpr int    SPOTLIGHT_ANSWER_H         = 274;

Rect spotlight_max_rect() {
    int sw = Framebuffer::width();
    int sh = Framebuffer::height();
    int w = (sw >= 600) ? 540 : (sw - 40);
    int y = sh / 5;
    if (y < Compositor::TOPBAR_HEIGHT + 24) {
        y = Compositor::TOPBAR_HEIGHT + 24;
    }
    int max_h = 62 + 8 * 40 + 14;
    return Rect{(sw - w) / 2, y, w, max_h};
}

Rect spotlight_rect() {
    Rect mr = spotlight_max_rect();
    if (g_spotlight_answer_mode) {
        return Rect{mr.x, mr.y, mr.w, SPOTLIGHT_ANSWER_H};
    }
    int rows_h = (g_spotlight_count > 0) ? (static_cast<int>(g_spotlight_count) * 40 + 12) : 40;
    return Rect{mr.x, mr.y, mr.w, 62 + rows_h};
}

Rect spotlight_answer_rect() {
    Rect sr = spotlight_rect();
    return Rect{sr.x + 10, sr.y + 60, sr.w - 20, sr.h - 68};
}

Rect toast_region_rect() {
    int sw = Framebuffer::width();
    int w = 312;
    int h = static_cast<int>(detail::MAX_TOASTS) * 46 + 16;
    return Rect{sw - w - 12, Compositor::TOPBAR_HEIGHT + 8, w + 12, h};
}

struct DockItem {
    bool        is_user;
    size_t      registry_idx;
    uint32_t    win_id;
    const char* title;
    char        glyph[4];
    uint32_t    color;
    bool        running;
    bool        minimized;
    Rect        icon_rect;
};

constexpr size_t MAX_DOCK_ITEMS = 24;

size_t build_dock_items(DockItem out[MAX_DOCK_ITEMS], Rect* out_dock_rect, int* out_sep_x) {
    size_t reg_n = ttos::apps::app_count();
    size_t count = 0;

    for (size_t i = 0; i < reg_n && count < MAX_DOCK_ITEMS; ++i) {
        const AppInfo* info = ttos::apps::app_at(i);
        if (!info) continue;
        DockItem& item = out[count++];
        item.is_user = false;
        item.registry_idx = i;
        item.win_id = 0;
        item.title = info->title ? info->title : info->id;
        detail::copy_ascii_cstr(item.glyph, sizeof(item.glyph), info->dock_glyph ? info->dock_glyph : "?");
        item.color = info->dock_color;
        if (info->program != nullptr) {
            detail::ProgramAppEntry* pe = detail::find_prog_app_by_id(info->id);
            item.running = (pe != nullptr);
            if (pe) {
                detail::WinSlot* uw = detail::find_first_uwin_for_pid(pe->pid);
                item.minimized = (uw != nullptr && uw->minimized);
                if (uw) {
                    item.win_id = uw->id;
                }
            } else {
                item.minimized = false;
            }
        } else {
            detail::WinSlot* running = detail::find_builtin_by_app_id(info->id);
            item.running = (running != nullptr);
            item.minimized = (running != nullptr && running->minimized);
            if (running) {
                item.win_id = running->id;
            }
        }
    }

    size_t builtin_end = count;

    // Append open user windows after a divider so minimized user windows can be restored from the dock.
    for (size_t i = 0; i < Wm::MAX_WINDOWS && count < MAX_DOCK_ITEMS; ++i) {
        const detail::WinSlot& s = g_slots[i];
        if (!s.active || s.owner_pid == 0) continue;
        if (detail::find_prog_app_by_pid(s.owner_pid) != nullptr) continue;
        DockItem& item = out[count++];
        item.is_user = true;
        item.registry_idx = 0;
        item.win_id = s.id;
        item.title = s.title[0] ? s.title : "App";
        item.glyph[0] = s.title[0] ? s.title[0] : 'U';
        item.glyph[1] = s.title[1] ? s.title[1] : '\0';
        item.glyph[2] = '\0';
        item.color = COLOR_INDIGO_ACCENT;
        item.running = true;
        item.minimized = s.minimized;
    }

    constexpr int icon_size = 38;
    constexpr int icon_gap  = 12;
    constexpr int pad_x     = 16;
    constexpr int sep_extra = 16;

    bool has_sep = (builtin_end > 0 && count > builtin_end);
    int dock_w = pad_x * 2;
    if (count > 0) {
        dock_w += static_cast<int>(count) * icon_size + static_cast<int>(count - 1) * icon_gap;
        if (has_sep) {
            dock_w += sep_extra;
        }
    } else {
        dock_w = 80;
    }

    int dock_x = (Framebuffer::width() - dock_w) / 2;
    int dock_y = Framebuffer::height() - Compositor::DOCK_HEIGHT - Compositor::DOCK_MARGIN;

    if (out_dock_rect) {
        *out_dock_rect = Rect{dock_x, dock_y, dock_w, Compositor::DOCK_HEIGHT};
    }
    if (out_sep_x) {
        *out_sep_x = -1;
    }

    int cur_x = dock_x + pad_x;
    for (size_t i = 0; i < count; ++i) {
        if (has_sep && i == builtin_end) {
            if (out_sep_x) {
                *out_sep_x = cur_x + 1;
            }
            cur_x += sep_extra;
        }
        out[i].icon_rect = Rect{cur_x, dock_y + 7, icon_size, icon_size};
        cur_x += icon_size + icon_gap;
    }

    return count;
}

// ---------------------------------------------------------------------------
// Active prompt helpers
// ---------------------------------------------------------------------------

detail::PromptEntry* active_prompt() {
    detail::PromptEntry* best = nullptr;
    for (size_t i = 0; i < detail::PROMPT_SLOTS; ++i) {
        detail::PromptEntry& p = g_prompts[i];
        if (!p.in_use || p.state != 0) continue;
        if (!best || p.id < best->id) {
            best = &p;
        }
    }
    return best;
}

bool has_pending_net_prompt() {
    for (size_t i = 0; i < detail::PROMPT_SLOTS; ++i) {
        const detail::PromptEntry& p = g_prompts[i];
        if (p.in_use && p.state == 0 && (p.cap & TTOS_CAP_NET) != 0) {
            return true;
        }
    }
    return false;
}

const char* vault_mode_str(uint32_t mode) {
    switch (mode) {
        case 1U: return "access";
        case 2U: return "unlock";
        case 3U: return "setup";
        case 4U: return "vault_change";
        case 5U: return "ttfs_change";
        default: return "unlock";
    }
}

void ensure_vault_edits_for(int32_t prompt_id) {
    if (!g_vault_pw1) {
        g_vault_pw1 = new LineEdit();
        if (g_vault_pw1) g_vault_pw1->set_secret(true);
    }
    if (!g_vault_pw2) {
        g_vault_pw2 = new LineEdit();
        if (g_vault_pw2) g_vault_pw2->set_secret(true);
    }
    if (!g_vault_pw3) {
        g_vault_pw3 = new LineEdit();
        if (g_vault_pw3) g_vault_pw3->set_secret(true);
    }
    if (g_vault_active_id != prompt_id) {
        if (g_vault_pw1) g_vault_pw1->clear();
        if (g_vault_pw2) g_vault_pw2->clear();
        if (g_vault_pw3) g_vault_pw3->clear();
        g_vault_focus = 0;
        g_vault_err[0] = '\0';
        g_vault_active_id = prompt_id;
    }
}

void resolve_vault_prompt(detail::PromptEntry& p, int32_t new_state, const char* result_str) {
    if (!p.in_use || p.state != 0) {
        return;
    }
    if (g_vault_pw1) g_vault_pw1->clear();
    if (g_vault_pw2) g_vault_pw2->clear();
    if (g_vault_pw3) g_vault_pw3->clear();
    g_vault_err[0] = '\0';
    g_vault_focus = 0;
    if (g_vault_active_id == p.id) {
        g_vault_active_id = 0;
    }
    p.state = new_state;

    Serial::info("TTOS_VAULT_PROMPT pid=%u app=%s mode=%s result=%s tries=%u",
                 static_cast<unsigned int>(p.pid),
                 p.app_name[0] ? p.app_name : "Unbekannt",
                 vault_mode_str(p.vault_mode),
                 result_str ? result_str : "deny",
                 static_cast<unsigned int>(p.vault_tries));

    Compositor::invalidate_all();
}

void submit_vault_prompt(detail::PromptEntry& p) {
    ensure_vault_edits_for(p.id);
    if (!g_vault_pw1) {
        return;
    }
    if (p.vault_mode == 1U || p.vault_mode == 2U) {
        if (g_vault_pw1->length() == 0) {
            return;
        }
        ++p.vault_tries;
        int rc = Vfs::vault_unlock(g_vault_pw1->text());
        g_vault_pw1->clear(); // Zero password buffer immediately after check
        if (rc == TTOS_OK) {
            resolve_vault_prompt(p, 1, "allow");
            return;
        }
        if (rc == TTOS_ERR_PERM) {
            if (p.vault_tries >= 3U) {
                resolve_vault_prompt(p, 2, "deny");
                return;
            }
            uint32_t rem = 3U - p.vault_tries;
            size_t pos = append_str(g_vault_err, 0, sizeof(g_vault_err), "Falsches Passwort (noch ");
            pos = append_uint(g_vault_err, pos, sizeof(g_vault_err), rem);
            append_str(g_vault_err, pos, sizeof(g_vault_err), (rem == 1U) ? " Versuch)" : " Versuche)");
            Rect vr = vault_modal_rect(p.vault_mode);
            Compositor::invalidate_rect(vr.x, vr.y, vr.w, vr.h);
            return;
        }
        detail::server_notify(NotifyLevel::ERROR, "Tresor beschaedigt");
        resolve_vault_prompt(p, 2, "deny");
        return;
    }

    if (p.vault_mode == 4U || p.vault_mode == 5U) {
        // Modes 4 (VAULT_CHANGE) and 5 (TTFS_CHANGE) (spec rev 10 §6.15, E21)
        if (!g_vault_pw2 || !g_vault_pw3) {
            return;
        }
        if (g_vault_pw1->length() == 0) {
            return;
        }
        size_t new_len = g_vault_pw2->length();
        if (new_len < TTFS_VAULT_PW_MIN) {
            detail::copy_ascii_cstr(g_vault_err, sizeof(g_vault_err), "Mind. 4 Zeichen");
            Rect vr = vault_modal_rect(p.vault_mode);
            Compositor::invalidate_rect(vr.x, vr.y, vr.w, vr.h);
            return;
        }
        if (new_len > TTFS_VAULT_PW_MAX) {
            detail::copy_ascii_cstr(g_vault_err, sizeof(g_vault_err), "Passwort zu lang");
            Rect vr = vault_modal_rect(p.vault_mode);
            Compositor::invalidate_rect(vr.x, vr.y, vr.w, vr.h);
            return;
        }
        if (!detail::str_eq(g_vault_pw2->text(), g_vault_pw3->text())) {
            detail::copy_ascii_cstr(g_vault_err, sizeof(g_vault_err), "Passwoerter stimmen nicht ueberein");
            Rect vr = vault_modal_rect(p.vault_mode);
            Compositor::invalidate_rect(vr.x, vr.y, vr.w, vr.h);
            return;
        }
        ++p.vault_tries;
        int rc = (p.vault_mode == 4U)
                     ? Vfs::vault_change_password(g_vault_pw1->text(), g_vault_pw2->text())
                     : Vfs::change_password(g_vault_pw1->text(), g_vault_pw2->text());
        g_vault_pw1->clear();
        if (rc == TTOS_OK) {
            g_vault_pw2->clear();
            g_vault_pw3->clear();
            detail::server_notify(NotifyLevel::OK,
                                  (p.vault_mode == 4U) ? "Tresor-Passwort geaendert"
                                                       : "TTFS-Passwort geaendert");
            resolve_vault_prompt(p, 1, "allow");
            return;
        }
        if (rc == TTOS_ERR_PERM) {
            if (p.vault_tries >= 3U) {
                g_vault_pw2->clear();
                g_vault_pw3->clear();
                resolve_vault_prompt(p, 2, "deny");
                return;
            }
            g_vault_focus = 0;
            uint32_t rem = 3U - p.vault_tries;
            size_t pos = append_str(g_vault_err, 0, sizeof(g_vault_err), "Falsches altes Passwort (noch ");
            pos = append_uint(g_vault_err, pos, sizeof(g_vault_err), rem);
            append_str(g_vault_err, pos, sizeof(g_vault_err), " Versuche)");
            Rect vr = vault_modal_rect(p.vault_mode);
            Compositor::invalidate_rect(vr.x, vr.y, vr.w, vr.h);
            return;
        }
        g_vault_pw2->clear();
        g_vault_pw3->clear();
        detail::server_notify(NotifyLevel::ERROR, Vfs::strerror(rc));
        resolve_vault_prompt(p, 2, "deny");
        return;
    }

    // Mode 3: SETUP
    if (!g_vault_pw2) {
        return;
    }
    size_t len1 = g_vault_pw1->length();
    if (len1 < TTFS_VAULT_PW_MIN) {
        detail::copy_ascii_cstr(g_vault_err, sizeof(g_vault_err), "Mind. 4 Zeichen");
        Rect vr = vault_modal_rect(p.vault_mode);
        Compositor::invalidate_rect(vr.x, vr.y, vr.w, vr.h);
        return;
    }
    if (len1 > TTFS_VAULT_PW_MAX) {
        detail::copy_ascii_cstr(g_vault_err, sizeof(g_vault_err), "Max. 64 Zeichen");
        Rect vr = vault_modal_rect(p.vault_mode);
        Compositor::invalidate_rect(vr.x, vr.y, vr.w, vr.h);
        return;
    }
    if (!detail::str_eq(g_vault_pw1->text(), g_vault_pw2->text())) {
        detail::copy_ascii_cstr(g_vault_err, sizeof(g_vault_err), "Passwoerter stimmen nicht ueberein");
        Rect vr = vault_modal_rect(p.vault_mode);
        Compositor::invalidate_rect(vr.x, vr.y, vr.w, vr.h);
        return;
    }
    ++p.vault_tries;
    int rc = Vfs::vault_setup(g_vault_pw1->text());
    g_vault_pw1->clear();
    g_vault_pw2->clear();
    if (rc == TTOS_OK) {
        resolve_vault_prompt(p, 1, "allow");
    } else {
        resolve_vault_prompt(p, 2, "deny");
    }
}

void resolve_prompt(detail::PromptEntry& p, int32_t new_state, const char* result_str) {
    if (!p.in_use || p.state != 0) {
        return;
    }
    if (p.is_vault) {
        resolve_vault_prompt(p, new_state, result_str);
        return;
    }
    p.state = new_state;

    char kw[32];
    size_t kw_len = ttsb_cap_keyword(p.cap, reinterpret_cast<uint8_t*>(kw), sizeof(kw) - 1);
    if (kw_len >= sizeof(kw)) kw_len = sizeof(kw) - 1;
    kw[kw_len] = '\0';
    if (kw_len == 0) {
        detail::copy_ascii_cstr(kw, sizeof(kw), "unknown");
    }

    Serial::info("TTOS_PROMPT pid=%u cap=%s result=%s",
                 static_cast<unsigned int>(p.pid), kw, result_str ? result_str : "deny");

    Compositor::invalidate_all();
}

void check_prompt_timeouts(uint64_t now_ms) {
    for (size_t i = 0; i < detail::PROMPT_SLOTS; ++i) {
        detail::PromptEntry& p = g_prompts[i];
        if (!p.in_use || p.state != 0) continue;
        uint64_t limit = p.is_vault ? static_cast<uint64_t>(TTOS_VAULT_PROMPT_TIMEOUT_MS)
                                    : static_cast<uint64_t>(TTOS_PROMPT_TIMEOUT_MS);
        if (now_ms >= p.created_ms && (now_ms - p.created_ms) >= limit) {
            resolve_prompt(p, 2, "timeout");
        }
    }
}

// ---------------------------------------------------------------------------
// Focus synchronization
// ---------------------------------------------------------------------------

void sync_focus() {
    int top_idx = detail::top_visible_slot();
    uint32_t new_id = (top_idx >= 0) ? g_slots[top_idx].id : 0;
    if (new_id == g_focused_id) {
        return;
    }

    uint32_t old_id = g_focused_id;
    g_focused_id = new_id;

    if (old_id != 0) {
        detail::WinSlot* old_s = detail::find_slot_by_id(old_id);
        if (old_s) {
            detail::invalidate_slot(*old_s);
            if (old_s->owner_pid == 0 && old_s->app) {
                old_s->app->on_focus(false);
            } else if (old_s->owner_pid > 0) {
                ttos_event_t ev{};
                ev.type = TTOS_EV_FOCUS_OUT;
                detail::push_user_event(*old_s, ev);
            }
        }
    }

    if (new_id != 0) {
        detail::WinSlot* new_s = detail::find_slot_by_id(new_id);
        if (new_s && !new_s->pending_close) {
            detail::invalidate_slot(*new_s);
            if (new_s->owner_pid == 0 && new_s->app) {
                new_s->app->on_focus(true);
            } else if (new_s->owner_pid > 0) {
                ttos_event_t ev{};
                ev.type = TTOS_EV_FOCUS_IN;
                detail::push_user_event(*new_s, ev);
            }
        }
    }

    detail::invalidate_topbar();
}

// ---------------------------------------------------------------------------
// Spotlight & Unlock helpers
// ---------------------------------------------------------------------------

bool query_starts_with_qmark(const char* s) {
    if (!s) return false;
    while (*s == ' ' || *s == '\t') {
        ++s;
    }
    return *s == '?';
}

void exit_spotlight_answer_mode(bool cancel_request) {
    if (cancel_request && g_spotlight_answer_mode) {
        ttos::apps::launcher_answer_cancel();
    }
    g_spotlight_answer_mode = false;
    g_spotlight_answer_state = AnswerState::IDLE;
    detail::secure_zero(g_spotlight_answer_buf, sizeof(g_spotlight_answer_buf));
    g_spotlight_answer_len = 0;
}

bool start_spotlight_answer(const char* text) {
    if (!ttos::apps::launcher_answer_start(text)) {
        return false;
    }
    bool was_answer = g_spotlight_answer_mode;
    g_spotlight_answer_mode = true;
    g_spotlight_answer_buf[0] = '\0';
    g_spotlight_answer_state =
        ttos::apps::launcher_answer_poll(g_spotlight_answer_buf, sizeof(g_spotlight_answer_buf));
    g_spotlight_answer_buf[sizeof(g_spotlight_answer_buf) - 1] = '\0';
    g_spotlight_answer_len = detail::str_len(g_spotlight_answer_buf);
    if (was_answer) {
        Rect ar = spotlight_answer_rect();
        Compositor::invalidate_rect(ar.x, ar.y, ar.w, ar.h);
    } else {
        Rect mr = spotlight_max_rect();
        Compositor::invalidate_rect(mr.x - Compositor::SHADOW_MARGIN, mr.y - Compositor::SHADOW_MARGIN,
                                    mr.w + Compositor::SHADOW_MARGIN * 2, mr.h + Compositor::SHADOW_MARGIN * 2 + 8);
    }
    return true;
}

void refresh_spotlight_query() {
    if (!g_spotlight_edit) {
        g_spotlight_count = 0;
        g_spotlight_sel = 0;
        return;
    }
    g_spotlight_count = ttos::apps::launcher_query(g_spotlight_edit->text(), g_spotlight_results, 8);
    if (g_spotlight_count > 8) {
        g_spotlight_count = 8;
    }
    g_spotlight_sel = 0;
    Rect mr = spotlight_max_rect();
    Compositor::invalidate_rect(mr.x - Compositor::SHADOW_MARGIN, mr.y - Compositor::SHADOW_MARGIN,
                                mr.w + Compositor::SHADOW_MARGIN * 2, mr.h + Compositor::SHADOW_MARGIN * 2 + 8);
}

void close_spotlight(bool cancel_answer = true) {
    if (!g_spotlight_open) return;
    exit_spotlight_answer_mode(cancel_answer);
    g_spotlight_open = false;
    Rect mr = spotlight_max_rect();
    Compositor::invalidate_rect(mr.x - Compositor::SHADOW_MARGIN, mr.y - Compositor::SHADOW_MARGIN,
                                mr.w + Compositor::SHADOW_MARGIN * 2, mr.h + Compositor::SHADOW_MARGIN * 2 + 8);
    detail::invalidate_topbar();
}

void close_sysmenu() {
    if (!g_sysmenu_open) return;
    g_sysmenu_open = false;
    Rect mr = sysmenu_rect();
    Compositor::invalidate_rect(mr.x - Compositor::SHADOW_MARGIN, mr.y - Compositor::SHADOW_MARGIN,
                                mr.w + Compositor::SHADOW_MARGIN * 2, mr.h + Compositor::SHADOW_MARGIN * 2);
    detail::invalidate_topbar();
}

void invalidate_netmenu() {
    Rect mr = netmenu_rect();
    Compositor::invalidate_rect(mr.x - Compositor::SHADOW_MARGIN, mr.y - Compositor::SHADOW_MARGIN,
                                mr.w + Compositor::SHADOW_MARGIN * 2, mr.h + Compositor::SHADOW_MARGIN * 2);
}

void close_netmenu() {
    if (!g_netmenu_open) return;
    g_netmenu_open = false;
    invalidate_netmenu();
    detail::invalidate_topbar();
}

void close_unlock_modal() {
    if (g_unlock_edit) {
        g_unlock_edit->clear(); // Zeroes password buffer
    }
    g_unlock_error = false;
    if (!g_unlock_open) return;
    g_unlock_open = false;
    Rect ur = unlock_modal_rect();
    Compositor::invalidate_rect(ur.x - Compositor::SHADOW_MARGIN, ur.y - Compositor::SHADOW_MARGIN,
                                ur.w + Compositor::SHADOW_MARGIN * 2, ur.h + Compositor::SHADOW_MARGIN * 2 + 8);
}

void close_power_dialog() {
    if (!g_power_dialog_open) return;
    g_power_dialog_open = false;
    Compositor::invalidate_all();
}

void confirm_power_dialog() {
    bool reboot = g_power_dialog_reboot;
    close_power_dialog();
    ttos::power::request(reboot ? ttos::power::Action::REBOOT : ttos::power::Action::POWEROFF,
                         ttos::power::Reason::USER);
}

void submit_unlock() {
    if (!g_unlock_edit) {
        return;
    }
    bool ok = Vfs::unlock(g_unlock_edit->text());
    g_unlock_edit->clear(); // Zero password buffer immediately after use

    if (ok) {
        g_unlock_open = false;
        g_unlock_error = false;
        g_last_vfs_unlocked = true;
        detail::server_notify(NotifyLevel::OK, "TTFS Volume entsperrt");
        Compositor::invalidate_all();
    } else {
        g_unlock_error = true;
        Rect ur = unlock_modal_rect();
        Compositor::invalidate_rect(ur.x - Compositor::SHADOW_MARGIN, ur.y - Compositor::SHADOW_MARGIN,
                                    ur.w + Compositor::SHADOW_MARGIN * 2, ur.h + Compositor::SHADOW_MARGIN * 2 + 8);
    }
}

void invalidate_dock_full() {
    DockItem items[MAX_DOCK_ITEMS];
    Rect dr{};
    build_dock_items(items, &dr, nullptr);
    Compositor::invalidate_rect(0, dr.y - 38, Framebuffer::width(), dr.h + 38 + Compositor::DOCK_MARGIN + Compositor::SHADOW_MARGIN);
}

// ---------------------------------------------------------------------------
// Input handlers (Mouse)
// ---------------------------------------------------------------------------

void handle_prompt_mouse(int mx, int my, uint8_t pressed) {
    detail::PromptEntry* p = active_prompt();
    if (!p || (pressed & ui::MOUSE_LEFT) == 0) {
        return;
    }
    if (p->is_vault) {
        ensure_vault_edits_for(p->id);
        Rect vr = vault_modal_rect(p->vault_mode);
        Rect pw1_r{vr.x + 24, vr.y + 104, vr.w - 48, 34};
        Rect pw2_r{vr.x + 24, vr.y + 162, vr.w - 48, 34};
        Rect pw3_r{vr.x + 24, vr.y + 220, vr.w - 48, 34};
        Rect left_btn{vr.x + 24, vr.y + vr.h - 52, 224, 34};
        Rect right_btn{vr.x + vr.w - 248, vr.y + vr.h - 52, 224, 34};

        if (rect_contains(pw1_r, mx, my) && g_vault_pw1) {
            g_vault_focus = 0;
            ui::line_edit_click(*g_vault_pw1, pw1_r, mx);
            Compositor::invalidate_rect(vr.x, vr.y, vr.w, vr.h);
        } else if ((p->vault_mode == 3U || p->vault_mode == 4U || p->vault_mode == 5U) &&
                   rect_contains(pw2_r, mx, my) && g_vault_pw2) {
            g_vault_focus = 1;
            ui::line_edit_click(*g_vault_pw2, pw2_r, mx);
            Compositor::invalidate_rect(vr.x, vr.y, vr.w, vr.h);
        } else if ((p->vault_mode == 4U || p->vault_mode == 5U) &&
                   rect_contains(pw3_r, mx, my) && g_vault_pw3) {
            g_vault_focus = 2;
            ui::line_edit_click(*g_vault_pw3, pw3_r, mx);
            Compositor::invalidate_rect(vr.x, vr.y, vr.w, vr.h);
        } else if (rect_contains(left_btn, mx, my)) {
            resolve_vault_prompt(*p, 2, "deny");
        } else if (rect_contains(right_btn, mx, my)) {
            submit_vault_prompt(*p);
        }
        return;
    }

    Rect pr = prompt_modal_rect();
    int btn_y = pr.y + pr.h - 62;
    if (p->can_persist) {
        int bw = (pr.w - 48 - 20) / 3;
        Rect deny_btn{pr.x + 24, btn_y, bw, 34};
        Rect once_btn{pr.x + 24 + bw + 10, btn_y, bw, 34};
        Rect always_btn{pr.x + 24 + (bw + 10) * 2, btn_y, pr.w - 48 - (bw + 10) * 2, 34};
        if (rect_contains(deny_btn, mx, my)) {
            resolve_prompt(*p, 2, "deny");
        } else if (rect_contains(once_btn, mx, my)) {
            resolve_prompt(*p, 1, "allow");
        } else if (rect_contains(always_btn, mx, my)) {
            resolve_prompt(*p, 3, "allow_always");
        }
    } else {
        Rect deny_btn{pr.x + 24, btn_y, 240, 34};
        Rect allow_btn{pr.x + pr.w - 264, btn_y, 240, 34};
        if (rect_contains(deny_btn, mx, my)) {
            resolve_prompt(*p, 2, "deny");
        } else if (rect_contains(allow_btn, mx, my)) {
            resolve_prompt(*p, 1, "allow");
        }
    }
}

void handle_power_mouse(int mx, int my, uint8_t pressed) {
    if ((pressed & ui::MOUSE_LEFT) == 0) {
        return;
    }
    Rect pr = power_modal_rect();
    Rect cancel_btn{pr.x + 24, pr.y + pr.h - 52, 200, 34};
    Rect ok_btn{pr.x + pr.w - 224, pr.y + pr.h - 52, 200, 34};
    if (rect_contains(cancel_btn, mx, my)) {
        close_power_dialog();
    } else if (rect_contains(ok_btn, mx, my)) {
        confirm_power_dialog();
    }
}

void handle_unlock_mouse(int mx, int my, uint8_t pressed) {
    if ((pressed & ui::MOUSE_LEFT) == 0) {
        return;
    }
    Rect ur = unlock_modal_rect();
    Rect input_r{ur.x + 24, ur.y + 88, ur.w - 48, 34};
    Rect cancel_btn{ur.x + 24, ur.y + ur.h - 52, 196, 34};
    Rect unlock_btn{ur.x + ur.w - 220, ur.y + ur.h - 52, 196, 34};

    if (rect_contains(input_r, mx, my) && g_unlock_edit) {
        if (ui::line_edit_click(*g_unlock_edit, input_r, mx)) {
            Compositor::invalidate_rect(ur.x, ur.y, ur.w, ur.h);
        }
    } else if (rect_contains(cancel_btn, mx, my)) {
        close_unlock_modal();
    } else if (rect_contains(unlock_btn, mx, my)) {
        submit_unlock();
    }
}

void handle_spotlight_mouse(int mx, int my, uint8_t pressed) {
    if ((pressed & ui::MOUSE_LEFT) == 0) {
        return;
    }
    Rect sr = spotlight_rect();
    if (!rect_contains(sr, mx, my)) {
        close_spotlight();
        return;
    }
    Rect input_r{sr.x + 16, sr.y + 14, sr.w - 32, 34};
    if (rect_contains(input_r, mx, my) && g_spotlight_edit) {
        if (ui::line_edit_click(*g_spotlight_edit, input_r, mx)) {
            Compositor::invalidate_rect(sr.x, sr.y, sr.w, 60);
        }
        return;
    }
    if (g_spotlight_answer_mode) {
        return;
    }
    int list_y = sr.y + 62;
    for (size_t i = 0; i < g_spotlight_count; ++i) {
        Rect row{sr.x + 10, list_y + static_cast<int>(i) * 40, sr.w - 20, 38};
        if (rect_contains(row, mx, my)) {
            LaunchResult chosen = g_spotlight_results[i];
            if (chosen.kind == LaunchKind::ASSISTANT && start_spotlight_answer(chosen.target)) {
                return;
            }
            close_spotlight();
            ttos::apps::launcher_activate(chosen);
            return;
        }
    }
}

bool handle_sysmenu_click(int mx, int my) {
    if (!g_sysmenu_open) return false;
    Rect mr = sysmenu_rect();
    if (!rect_contains(mr, mx, my)) {
        close_sysmenu();
        return false;
    }
    bool has_vault = sysmenu_has_vault_lock();
    int rel_y = my - (mr.y + 8);
    int item = -1;
    if (rel_y >= 0 && rel_y < 4 * 28) {
        item = rel_y / 28;
    } else if (rel_y >= 4 * 28 + 8) {
        item = 4 + (rel_y - (4 * 28 + 8)) / 28;
    }
    close_sysmenu();

    switch (item) {
        case 0: // Ueber TTOS
            Wm::launch("settings", nullptr);
            detail::server_notify(NotifyLevel::INFO, "TTOS 1.0 - Klassisch Clean");
            break;
        case 1: // TT-Settings
            Wm::launch("settings", nullptr);
            break;
        case 2: // Theme wechseln
            Compositor::toggle_theme();
            break;
        case 3: // TTFS sperren
            if (g_stealth) {
                detail::server_notify(NotifyLevel::WARN, "Stealth-Modus: RAM-Only aktiv");
            } else {
                Vfs::lock();
                g_last_vfs_unlocked = false;
                detail::server_notify(NotifyLevel::INFO, "TTFS Volume gesperrt");
                detail::invalidate_topbar();
            }
            break;
        default:
            if (item >= 4) {
                int post = item - 4;
                if (has_vault) {
                    if (post == 0) {
                        Vfs::vault_lock();
                        detail::server_notify(NotifyLevel::INFO, "Tresor gesperrt");
                    } else if (post == 1) {
                        Wm::show_power_dialog(true);
                    } else if (post == 2) {
                        Wm::show_power_dialog(false);
                    }
                } else {
                    if (post == 0) {
                        Wm::show_power_dialog(true);
                    } else if (post == 1) {
                        Wm::show_power_dialog(false);
                    }
                }
            }
            break;
    }
    return true;
}

bool handle_netmenu_click(int mx, int my) {
    if (!g_netmenu_open) return false;
    Rect mr = netmenu_rect();
    if (!rect_contains(mr, mx, my)) {
        bool clicked_widget = rect_contains(compute_topbar_layout().net_widget, mx, my);
        close_netmenu();
        return clicked_widget;
    }
    int item = (my - (mr.y + 8)) / 28;
    if (item == 3) {
        bool next_on = !ttnet_killswitch();
        ttnet_set_killswitch(next_on, 0);
        ttnet_get_info(&g_net_info);
        g_last_killswitch = next_on;
        if (next_on) {
            detail::server_notify(NotifyLevel::WARN, "Netzwerk gekappt (Kill-Switch)");
        } else {
            detail::server_notify(NotifyLevel::OK, "Netzwerk wieder freigegeben");
        }
        invalidate_netmenu();
        detail::invalidate_topbar();
    } else if (item == 4) {
        close_netmenu();
        Wm::launch("sec", nullptr);
    }
    return true;
}

bool handle_topbar_click(int mx, int my) {
    if (my >= Compositor::TOPBAR_HEIGHT) {
        return false;
    }
    TopbarLayout l = compute_topbar_layout();

    if (rect_contains(l.tt_btn, mx, my)) {
        close_netmenu();
        if (g_sysmenu_open) {
            close_sysmenu();
        } else {
            g_sysmenu_open = true;
            Rect mr = sysmenu_rect();
            Compositor::invalidate_rect(mr.x - Compositor::SHADOW_MARGIN, mr.y - Compositor::SHADOW_MARGIN,
                                        mr.w + Compositor::SHADOW_MARGIN * 2, mr.h + Compositor::SHADOW_MARGIN * 2);
            detail::invalidate_topbar();
        }
        return true;
    }

    if (rect_contains(l.net_widget, mx, my)) {
        close_sysmenu();
        if (g_netmenu_open) {
            close_netmenu();
        } else {
            ttnet_get_info(&g_net_info);
            g_netmenu_open = true;
            invalidate_netmenu();
            detail::invalidate_topbar();
        }
        return true;
    }

    if (rect_contains(l.ai_btn, mx, my)) {
        close_sysmenu();
        close_netmenu();
        if (g_spotlight_open) {
            close_spotlight();
        } else {
            detail::server_open_spotlight(nullptr);
        }
        return true;
    }

    if (rect_contains(l.ttfs_badge, mx, my) && !g_stealth && !Vfs::is_unlocked()) {
        close_sysmenu();
        close_netmenu();
        detail::server_show_unlock_dialog();
        return true;
    }

    close_sysmenu();
    close_netmenu();
    return true;
}

bool handle_dock_click(int mx, int my) {
    DockItem items[MAX_DOCK_ITEMS];
    Rect dr{};
    size_t count = build_dock_items(items, &dr, nullptr);
    if (!rect_contains(dr, mx, my)) {
        return false;
    }

    for (size_t i = 0; i < count; ++i) {
        Rect hit{items[i].icon_rect.x - 4, dr.y, items[i].icon_rect.w + 8, dr.h};
        if (rect_contains(hit, mx, my)) {
            if (!items[i].is_user) {
                const AppInfo* info = ttos::apps::app_at(items[i].registry_idx);
                if (info) {
                    Wm::launch(info->id, nullptr);
                }
            } else {
                detail::WinSlot* s = detail::find_slot_by_id(items[i].win_id);
                if (s) {
                    bool was_min = s->minimized;
                    s->minimized = false;
                    int idx = detail::slot_index_of(s);
                    if (idx >= 0) {
                        detail::focus_slot(idx);
                    }
                    if (was_min) {
                        ttos_event_t ev{};
                        ev.type = TTOS_EV_REDRAW;
                        detail::push_user_event(*s, ev);
                    }
                    invalidate_dock_full();
                }
            }
            return true;
        }
    }
    return true;
}

void update_dock_hover(int mx, int my) {
    DockItem items[MAX_DOCK_ITEMS];
    Rect dr{};
    size_t count = build_dock_items(items, &dr, nullptr);
    int new_hover = -1;
    if (rect_contains(dr, mx, my)) {
        for (size_t i = 0; i < count; ++i) {
            Rect hit{items[i].icon_rect.x - 4, dr.y, items[i].icon_rect.w + 8, dr.h};
            if (rect_contains(hit, mx, my)) {
                new_hover = static_cast<int>(i);
                break;
            }
        }
    }
    if (new_hover != g_hovered_dock) {
        g_hovered_dock = new_hover;
        invalidate_dock_full();
    }
}

inline bool can_resize_slot(const detail::WinSlot& s) {
    return (s.owner_pid == 0) || s.u_resizable;
}

void dispatch_window_mouse(detail::WinSlot& s, MouseKind kind, uint8_t btns, uint8_t changed_btn,
                           uint8_t clicks, int mx, int my, int wheel) {
    Rect cr = detail::content_screen_rect(s);
    int rx = mx - cr.x;
    int ry = my - cr.y;

    if (s.owner_pid == 0 && s.app) {
        MouseEvent ev{};
        ev.kind    = kind;
        ev.buttons = btns;
        ev.button  = changed_btn;
        ev.clicks  = clicks;
        ev.x       = rx;
        ev.y       = ry;
        ev.wheel   = wheel;
        ev.shift   = g_mod_shift;
        ev.ctrl    = g_mod_ctrl;
        ev.alt     = g_mod_alt;
        s.app->on_mouse(ev);
        detail::flush_pending_closes();
    } else if (s.owner_pid > 0) {
        ttos_event_t ev{};
        if (kind == MouseKind::MOVE) {
            ev.type = TTOS_EV_MOUSE_MOVE;
        } else if (kind == MouseKind::DOWN) {
            ev.type = TTOS_EV_MOUSE_DOWN;
        } else if (kind == MouseKind::UP) {
            ev.type = TTOS_EV_MOUSE_UP;
        } else if (kind == MouseKind::WHEEL) {
            ev.type = TTOS_EV_WHEEL;
            ev.key  = static_cast<uint32_t>(static_cast<int32_t>(wheel));
        } else {
            return;
        }
        ev.buttons = static_cast<uint16_t>(btns & 0x07U);
        ev.mods    = current_mods_mask();
        ev.x       = rx;
        ev.y       = ry;
        detail::push_user_event(s, ev);
    }
}

int hit_window_at(int mx, int my) {
    for (size_t i = g_z_count; i > 0; --i) {
        int idx = g_z_order[i - 1];
        const detail::WinSlot& s = g_slots[idx];
        if (!s.active || s.minimized) continue;
        Rect wr = detail::effective_outer_rect(s);
        if (rect_contains(wr, mx, my)) {
            return idx;
        }
    }
    return -1;
}

void handle_mouse_input() {
    int mx = Cursor::x();
    int my = Cursor::y();
    uint8_t btns = Cursor::buttons();
    int wheel = Cursor::consume_wheel();

    bool moved = (mx != g_prev_mx || my != g_prev_my);
    uint8_t pressed = static_cast<uint8_t>(btns & ~g_prev_btns);
    uint8_t released = static_cast<uint8_t>(~btns & g_prev_btns);
    g_prev_mx = mx;
    g_prev_my = my;
    g_prev_btns = btns;

    if (!moved && pressed == 0 && released == 0 && wheel == 0) {
        return;
    }

    // Priority 1: Permission popup modal
    if (active_prompt() != nullptr) {
        if (pressed != 0) {
            handle_prompt_mouse(mx, my, pressed);
        }
        return;
    }

    // Priority 2: Unlock dialog modal
    if (g_unlock_open) {
        if (pressed != 0) {
            handle_unlock_mouse(mx, my, pressed);
        }
        return;
    }

    // Priority 3: Spotlight overlay
    if (g_spotlight_open) {
        if (pressed != 0) {
            handle_spotlight_mouse(mx, my, pressed);
        }
        return;
    }

    // Power confirmation modal (same priority tier as system menu, spec rev 7 §6.4, §6.7)
    if (g_power_dialog_open) {
        if (pressed != 0) {
            handle_power_mouse(mx, my, pressed);
        }
        return;
    }

    // Active drag handling (move, resize, or captured content drag)
    if (g_drag_mode != DRAG_NONE) {
        detail::WinSlot* ds = detail::find_slot_by_id(g_drag_win_id);
        if (!ds || ds->minimized) {
            g_drag_mode = DRAG_NONE;
            g_drag_win_id = 0;
        } else if (g_drag_mode == DRAG_MOVE) {
            if ((btns & ui::MOUSE_LEFT) != 0) {
                Rect old_r = detail::effective_outer_rect(*ds);
                int nx = clamp_i(mx - g_drag_off_x, -ds->w + 100, Framebuffer::width() - 80);
                int ny = clamp_i(my - g_drag_off_y, Compositor::TOPBAR_HEIGHT + 2, Framebuffer::height() - 60);
                if (nx != ds->x || ny != ds->y) {
                    detail::invalidate_slot(*ds);
                    ds->x = nx;
                    ds->y = ny;
                    ds->saved_x = nx;
                    ds->saved_y = ny;
                    detail::invalidate_slot(*ds);
                    (void)old_r;
                }
                return;
            } else {
                g_drag_mode = DRAG_NONE;
                g_drag_win_id = 0;
            }
        } else if (g_drag_mode == DRAG_RESIZE) {
            if ((btns & ui::MOUSE_LEFT) != 0) {
                int max_w = Framebuffer::width() - ds->x - 4;
                int max_h = Framebuffer::height() - Compositor::DOCK_HEIGHT - Compositor::DOCK_MARGIN - ds->y;
                int min_w = (ds->owner_pid == 0) ? (detail::MIN_BUILTIN_CW + 2) : (TTOS_WIN_MIN_W + 2);
                int min_h = (ds->owner_pid == 0) ? (detail::MIN_BUILTIN_CH + Compositor::TITLEBAR_H + 2)
                                                 : (TTOS_WIN_MIN_H + Compositor::TITLEBAR_H + 2);
                if (ds->owner_pid > 0) {
                    int cap_w = TTOS_WIN_MAX_W + 2;
                    int cap_h = TTOS_WIN_MAX_H + Compositor::TITLEBAR_H + 2;
                    if (max_w > cap_w) max_w = cap_w;
                    if (max_h > cap_h) max_h = cap_h;
                }
                if (max_w < min_w) max_w = min_w;
                if (max_h < min_h) max_h = min_h;

                int nw = clamp_i(g_resize_w0 + (mx - g_resize_mx0), min_w, max_w);
                int nh = clamp_i(g_resize_h0 + (my - g_resize_my0), min_h, max_h);
                if (nw != ds->w || nh != ds->h) {
                    detail::invalidate_slot(*ds);
                    ds->w = nw;
                    ds->h = nh;
                    ds->saved_w = nw;
                    ds->saved_h = nh;
                    detail::invalidate_slot(*ds);
                    Rect cr = detail::content_screen_rect(*ds);
                    if (ds->owner_pid == 0 && ds->app) {
                        ds->app->on_resize(cr.w, cr.h);
                        detail::flush_pending_closes();
                    } else if (ds->owner_pid > 0 && ds->u_resizable) {
                        ds->u_content_w = cr.w;
                        ds->u_content_h = cr.h;
                        ttos_event_t rev{};
                        rev.type = TTOS_EV_RESIZE;
                        rev.x    = cr.w;
                        rev.y    = cr.h;
                        detail::push_user_event(*ds, rev);
                    }
                }
                return;
            } else {
                g_drag_mode = DRAG_NONE;
                g_drag_win_id = 0;
            }
        } else if (g_drag_mode == DRAG_CONTENT) {
            if (moved) {
                dispatch_window_mouse(*ds, MouseKind::MOVE, btns, 0, 0, mx, my, 0);
            }
            if (pressed != 0) {
                uint64_t now_ms = Timer::uptime_ms();
                for (uint8_t b = 1; b <= 4; b = static_cast<uint8_t>(b << 1)) {
                    if (pressed & b) {
                        uint8_t clicks = Cursor::record_button_down(b, mx, my, now_ms);
                        dispatch_window_mouse(*ds, MouseKind::DOWN, btns, b, clicks, mx, my, 0);
                    }
                }
            }
            if (released != 0) {
                for (uint8_t b = 1; b <= 4; b = static_cast<uint8_t>(b << 1)) {
                    if (released & b) {
                        dispatch_window_mouse(*ds, MouseKind::UP, btns, b, 0, mx, my, 0);
                    }
                }
            }
            if (btns == 0) {
                g_drag_mode = DRAG_NONE;
                g_drag_win_id = 0;
            }
            return;
        }
    }

    update_dock_hover(mx, my);

    // Mouse button press
    if (pressed != 0) {
        if ((pressed & ui::MOUSE_LEFT) != 0) {
            if (handle_sysmenu_click(mx, my)) return;
            if (handle_netmenu_click(mx, my)) return;
            if (handle_topbar_click(mx, my)) return;
            if (handle_dock_click(mx, my)) return;
        } else {
            close_sysmenu();
            close_netmenu();
        }

        int hit_idx = hit_window_at(mx, my);
        if (hit_idx < 0) {
            return;
        }

        detail::focus_slot(hit_idx);
        detail::WinSlot& s = g_slots[hit_idx];
        if (!s.active) return;

        Rect wr = detail::effective_outer_rect(s);

        // Titlebar interaction (left button)
        if ((pressed & ui::MOUSE_LEFT) != 0 && my < wr.y + Compositor::TITLEBAR_H) {
            if (pt_in_circle(mx, my, wr.x + 20, wr.y + 18, 8)) {
                detail::request_close_slot(hit_idx);
                return;
            }
            if (pt_in_circle(mx, my, wr.x + 40, wr.y + 18, 8)) {
                detail::invalidate_slot(s);
                s.minimized = true;
                invalidate_dock_full();
                sync_focus();
                return;
            }
            if (pt_in_circle(mx, my, wr.x + 60, wr.y + 18, 8)) {
                // Built-in windows and resizable user windows can maximize (spec rev 9 §6.13)
                if (can_resize_slot(s)) {
                    detail::invalidate_slot(s);
                    s.maximized = !s.maximized;
                    detail::invalidate_slot(s);
                    Rect cr = detail::content_screen_rect(s);
                    if (s.owner_pid == 0 && s.app) {
                        s.app->on_resize(cr.w, cr.h);
                        detail::flush_pending_closes();
                    } else if (s.owner_pid > 0 && s.u_resizable) {
                        s.u_content_w = cr.w;
                        s.u_content_h = cr.h;
                        ttos_event_t rev{};
                        rev.type = TTOS_EV_RESIZE;
                        rev.x    = cr.w;
                        rev.y    = cr.h;
                        detail::push_user_event(s, rev);
                    }
                }
                return;
            }
            if (!s.maximized) {
                g_drag_mode = DRAG_MOVE;
                g_drag_win_id = s.id;
                g_drag_off_x = mx - s.x;
                g_drag_off_y = my - s.y;
            }
            return;
        }

        // Bottom-right 12x12 resize grip for non-maximized resizable windows (spec rev 9 §6.13)
        if ((pressed & ui::MOUSE_LEFT) != 0 && can_resize_slot(s) && !s.maximized) {
            Rect grip{wr.x + wr.w - detail::RESIZE_GRIP_SIZE,
                      wr.y + wr.h - detail::RESIZE_GRIP_SIZE,
                      detail::RESIZE_GRIP_SIZE,
                      detail::RESIZE_GRIP_SIZE};
            if (rect_contains(grip, mx, my)) {
                g_drag_mode = DRAG_RESIZE;
                g_drag_win_id = s.id;
                g_resize_mx0 = mx;
                g_resize_my0 = my;
                g_resize_w0 = s.w;
                g_resize_h0 = s.h;
                return;
            }
        }

        // Content area click -> capture drag until release
        Rect cr = detail::content_screen_rect(s);
        if (rect_contains(cr, mx, my)) {
            g_drag_mode = DRAG_CONTENT;
            g_drag_win_id = s.id;
            uint64_t now_ms = Timer::uptime_ms();
            for (uint8_t b = 1; b <= 4; b = static_cast<uint8_t>(b << 1)) {
                if (pressed & b) {
                    uint8_t clicks = Cursor::record_button_down(b, mx, my, now_ms);
                    dispatch_window_mouse(s, MouseKind::DOWN, btns, b, clicks, mx, my, 0);
                }
            }
        }
        return;
    }

    // Hover move / wheel over window content
    int hover_idx = hit_window_at(mx, my);
    if (hover_idx >= 0) {
        detail::WinSlot& s = g_slots[hover_idx];
        Rect cr = detail::content_screen_rect(s);
        if (rect_contains(cr, mx, my)) {
            if (moved) {
                dispatch_window_mouse(s, MouseKind::MOVE, btns, 0, 0, mx, my, 0);
            }
            if (wheel != 0 && s.active) {
                dispatch_window_mouse(s, MouseKind::WHEEL, btns, 0, 0, mx, my, wheel);
            }
        }
    }
}

// ---------------------------------------------------------------------------
// Rendering helpers
// ---------------------------------------------------------------------------

void draw_desktop_background(const ThemePalette& theme) {
    int sw = Framebuffer::width();
    int sh = Framebuffer::height();
    Framebuffer::draw_gradient_v(0, 0, sw, sh, theme.bg_grad_top, theme.bg_grad_bottom);
}

void draw_window(const detail::WinSlot& s, const ThemePalette& theme, bool is_focused, const Rect& damage) {
    Rect wr = detail::effective_outer_rect(s);
    int radius = s.maximized ? 0 : 10;

    if (!s.maximized) {
        Framebuffer::draw_shadow(wr.x, wr.y, wr.w, wr.h, radius, 20, is_focused ? 72 : 42);
    }

    Framebuffer::draw_rounded_rect(wr.x, wr.y, wr.w, wr.h, radius, theme.win_bg);
    Framebuffer::draw_rounded_rect_outline(wr.x, wr.y, wr.w, wr.h, radius, 1,
                                           is_focused ? theme.win_border : with_alpha(theme.win_border, 170));

    // Titlebar (36 px)
    uint32_t tb_col = is_focused ? theme.surface_subtle : theme.win_bg;
    Framebuffer::draw_rounded_rect(wr.x + 1, wr.y + 1, wr.w - 2, Compositor::TITLEBAR_H - 1,
                                   radius > 1 ? radius - 1 : 0, tb_col);
    Framebuffer::draw_rect(wr.x + 1, wr.y + Compositor::TITLEBAR_H - 6, wr.w - 2, 6, tb_col);
    Framebuffer::draw_rect(wr.x + 1, wr.y + Compositor::TITLEBAR_H, wr.w - 2, 1, theme.surface_border);

    // Traffic lights: close, minimize, maximize (dimmed for non-resizable user windows)
    Framebuffer::draw_circle(wr.x + 20, wr.y + 18, 6, COLOR_TRAFFIC_CLOSE);
    Framebuffer::draw_circle(wr.x + 40, wr.y + 18, 6, COLOR_TRAFFIC_MIN);
    Framebuffer::draw_circle(wr.x + 60, wr.y + 18, 6,
                             can_resize_slot(s) ? COLOR_TRAFFIC_MAX : theme.surface_border);

    // Centered window title clipped cleanly inside titlebar
    int title_max_w = wr.w - 92;
    if (title_max_w > 16) {
        int tw = Font::measure_string(s.title, 1, is_focused);
        int tx = wr.x + (wr.w - tw) / 2;
        if (tx < wr.x + 76) tx = wr.x + 76;
        Framebuffer::set_clip_rect(wr.x + 76, wr.y + 2, title_max_w, Compositor::TITLEBAR_H - 4);
        Font::draw_string(tx, wr.y + 11, s.title,
                          is_focused ? theme.text_primary : theme.text_secondary, 1, is_focused);
        Framebuffer::set_clip_rect(damage.x, damage.y, damage.w, damage.h);
    }

    // Content rendering
    Rect cr = detail::content_screen_rect(s);
    if (rects_intersect(damage.x, damage.y, damage.w, damage.h, cr.x, cr.y, cr.w, cr.h)) {
        if (s.owner_pid == 0 && s.app) {
            detail::ServerCanvas canvas(cr.x, cr.y, cr.w, cr.h, damage, theme, g_theme == ThemeMode::DARK);
            canvas.fill_rect(0, 0, cr.w, cr.h, theme.win_bg);
            s.app->paint(canvas);
        } else if (s.owner_pid > 0 && s.surface_phys != 0) {
            int cx0 = (cr.x > damage.x) ? cr.x : damage.x;
            int cy0 = (cr.y > damage.y) ? cr.y : damage.y;
            int cx1 = (cr.x + cr.w < damage.x + damage.w) ? (cr.x + cr.w) : (damage.x + damage.w);
            int cy1 = (cr.y + cr.h < damage.y + damage.h) ? (cr.y + cr.h) : (damage.y + damage.h);
            if (cx1 > cx0 && cy1 > cy0) {
                Framebuffer::set_clip_rect(cx0, cy0, cx1 - cx0, cy1 - cy0);
                const auto* pixels = static_cast<const uint32_t*>(Pmm::phys_to_virt(s.surface_phys));
                int stride = (s.u_stride_px > 0) ? s.u_stride_px : s.u_content_w;
                Framebuffer::blit_opaque(cr.x, cr.y, pixels, s.u_content_w, s.u_content_h, stride);
            }
        }
        Framebuffer::set_clip_rect(damage.x, damage.y, damage.w, damage.h);
    }

    // Resize grip indicator (12x12 bottom-right) for non-maximized resizable windows
    if (can_resize_slot(s) && !s.maximized) {
        int gx = wr.x + wr.w - 4;
        int gy = wr.y + wr.h - 4;
        uint32_t gc = with_alpha(theme.text_secondary, 140);
        for (int k = 0; k < 3; ++k) {
            int off = k * 3;
            Framebuffer::draw_rect(gx - 2 - off, gy - 2, 2, 2, gc);
            Framebuffer::draw_rect(gx - 2, gy - 2 - off, 2, 2, gc);
        }
    }
}

void draw_dock(const ThemePalette& theme) {
    DockItem items[MAX_DOCK_ITEMS];
    Rect dr{};
    int sep_x = -1;
    size_t count = build_dock_items(items, &dr, &sep_x);

    Framebuffer::draw_shadow(dr.x, dr.y, dr.w, dr.h, 14, 16, 52);
    Framebuffer::draw_rounded_rect(dr.x, dr.y, dr.w, dr.h, 14, theme.bar_bg);
    Framebuffer::draw_rounded_rect_outline(dr.x, dr.y, dr.w, dr.h, 14, 1, with_alpha(theme.win_border, 220));

    if (sep_x >= 0) {
        Framebuffer::draw_rect(sep_x, dr.y + 10, 1, dr.h - 20, theme.surface_border);
    }

    for (size_t i = 0; i < count; ++i) {
        const DockItem& it = items[i];
        bool hovered = (static_cast<int>(i) == g_hovered_dock);
        int ix = it.icon_rect.x;
        int iy = it.icon_rect.y - (hovered ? 4 : 0);
        int isz = it.icon_rect.w;

        Framebuffer::draw_rounded_rect(ix, iy, isz, isz, 9, it.color);
        Framebuffer::draw_rounded_rect_outline(ix, iy, isz, isz, 9, 1,
                                               with_alpha(0xFFFFFFFFU, hovered ? 170 : 55));

        int gw = Font::measure_string(it.glyph, 1, true);
        int gx = ix + (isz - gw) / 2;
        int gy = iy + (isz - Font::line_height(1)) / 2 + 1;
        Font::draw_string(gx, gy, it.glyph, 0xFFFFFFFFU, 1, true);

        if (it.running) {
            Framebuffer::draw_circle(ix + isz / 2, dr.y + dr.h - 5, 2,
                                     it.minimized ? theme.text_secondary : theme.text_primary);
        }

        if (hovered && it.title && *it.title) {
            int tip_w = Font::measure_string(it.title, 1, true) + 18;
            int tip_x = ix + isz / 2 - tip_w / 2;
            if (tip_x < 4) tip_x = 4;
            if (tip_x + tip_w > Framebuffer::width() - 4) tip_x = Framebuffer::width() - 4 - tip_w;
            int tip_y = dr.y - 30;
            draw_pill(tip_x, tip_y, tip_w, 22, 6, theme.win_bg, theme.win_border, theme.text_primary, it.title, true);
        }
    }
}

void draw_topbar(const ThemePalette& theme) {
    int sw = Framebuffer::width();
    Framebuffer::draw_rect(0, 0, sw, Compositor::TOPBAR_HEIGHT, theme.bar_bg);
    Framebuffer::draw_rect(0, Compositor::TOPBAR_HEIGHT, sw, 1, with_alpha(theme.win_border, 200));

    TopbarLayout l = compute_topbar_layout();

    // [TT] system menu button
    draw_pill(l.tt_btn.x, l.tt_btn.y, l.tt_btn.w, l.tt_btn.h, 5,
              g_sysmenu_open ? COLOR_INDIGO_ACCENT : theme.accent, 0, 0xFFFFFFFFU, "TT", true);

    // Title of focused window
    int top_idx = detail::top_visible_slot();
    const char* title = (top_idx >= 0 && g_slots[top_idx].title[0]) ? g_slots[top_idx].title : "TTOS Desktop";
    int title_max_x = l.ttfs_badge.x - 12;
    if (title_max_x > 64) {
        int c0, cy0, c1, cy1;
        Framebuffer::clip_rect(&c0, &cy0, &c1, &cy1);
        int nx0 = (46 > c0) ? 46 : c0;
        int nx1 = (title_max_x < c1) ? title_max_x : c1;
        if (nx1 > nx0) {
            Framebuffer::set_clip_rect(nx0, cy0, nx1 - nx0, cy1 - cy0);
            Font::draw_string(46, 7, title, theme.text_primary, 1, true);
        }
        Framebuffer::set_clip_rect(c0, cy0, c1 - c0, cy1 - cy0);
    }

    // TTFS / Stealth badge
    if (g_stealth) {
        draw_pill(l.ttfs_badge.x, l.ttfs_badge.y, l.ttfs_badge.w, l.ttfs_badge.h, 5,
                  with_alpha(COLOR_STATUS_STEALTH, 36), with_alpha(COLOR_STATUS_STEALTH, 120),
                  COLOR_STATUS_STEALTH, "STEALTH: RAM-ONLY", true);
    } else if (Vfs::is_unlocked()) {
        draw_pill(l.ttfs_badge.x, l.ttfs_badge.y, l.ttfs_badge.w, l.ttfs_badge.h, 5,
                  with_alpha(COLOR_STATUS_OK, 34), with_alpha(COLOR_STATUS_OK, 120),
                  COLOR_STATUS_OK, "TTFS: offen", true);
    } else {
        draw_pill(l.ttfs_badge.x, l.ttfs_badge.y, l.ttfs_badge.w, l.ttfs_badge.h, 5,
                  with_alpha(COLOR_STATUS_WARN, 38), with_alpha(COLOR_STATUS_WARN, 130),
                  COLOR_STATUS_WARN, "TTFS: gesperrt", true);
    }

    // Network status & live traffic widget (150x20, spec rev 6 sec 6.8)
    {
        bool ks = ttnet_killswitch();
        uint64_t now_ms = Timer::uptime_ms();
        bool recent_block = (g_net_info.last_block_ms != 0 &&
                             now_ms >= g_net_info.last_block_ms &&
                             (now_ms - g_net_info.last_block_ms) < 5000ULL);
        bool net_prompt = has_pending_net_prompt();

        uint32_t dot_col = COLOR_STATUS_OK;
        uint32_t txt_col = theme.text_primary;
        char net_text[32];
        net_text[0] = '\0';

        if (ks) {
            dot_col = COLOR_STATUS_DANGER;
            txt_col = COLOR_STATUS_DANGER;
            detail::copy_ascii_cstr(net_text, sizeof(net_text), "OFFLINE");
        } else if (g_net_info.present == 0 || g_net_info.link_up == 0) {
            dot_col = theme.text_secondary;
            txt_col = theme.text_secondary;
            detail::copy_ascii_cstr(net_text, sizeof(net_text), "kein Netz");
        } else if (recent_block) {
            dot_col = COLOR_STATUS_DANGER;
            format_net_rates(net_text, sizeof(net_text), g_net_info.tx_rate, g_net_info.rx_rate);
        } else if (g_net_info.configured == 0 || net_prompt) {
            dot_col = COLOR_STATUS_WARN;
            if (g_net_info.configured == 0) {
                detail::copy_ascii_cstr(net_text, sizeof(net_text), "DHCP...");
            } else {
                format_net_rates(net_text, sizeof(net_text), g_net_info.tx_rate, g_net_info.rx_rate);
            }
        } else {
            dot_col = COLOR_STATUS_OK;
            format_net_rates(net_text, sizeof(net_text), g_net_info.tx_rate, g_net_info.rx_rate);
        }

        const Rect& nr = l.net_widget;
        uint32_t pill_bg = g_netmenu_open ? with_alpha(theme.accent, 36) : theme.surface_subtle;
        uint32_t pill_bd = g_netmenu_open ? with_alpha(theme.accent, 140) : theme.surface_border;
        Framebuffer::draw_rounded_rect(nr.x, nr.y, nr.w, nr.h, 5, pill_bg);
        Framebuffer::draw_rounded_rect_outline(nr.x, nr.y, nr.w, nr.h, 5, 1, pill_bd);

        // 8-px status dot (radius 4)
        Framebuffer::draw_circle(nr.x + 11, nr.y + nr.h / 2, 4, dot_col);

        int c0, cy0, c1, cy1;
        Framebuffer::clip_rect(&c0, &cy0, &c1, &cy1);
        int tx0 = (nr.x + 20 > c0) ? (nr.x + 20) : c0;
        int tx1 = (nr.x + nr.w - 4 < c1) ? (nr.x + nr.w - 4) : c1;
        if (tx1 > tx0) {
            Framebuffer::set_clip_rect(tx0, cy0, tx1 - tx0, cy1 - cy0);
            int ty = nr.y + (nr.h - Font::line_height(1)) / 2 + 1;
            Font::draw_string(nr.x + 20, ty, net_text, txt_col, 1, ks);
        }
        Framebuffer::set_clip_rect(c0, cy0, c1 - c0, cy1 - cy0);
    }

    // [AI] Spotlight button (spec rev 8 §6.7: cached via ttai_get_info at max 1/s)
    uint32_t ai_col = theme.text_secondary;
    if ((g_ai_info.route == TTOS_AI_ROUTE_LOCAL && g_ai_info.local_state != TTOS_AI_LOCAL_NONE) ||
        (g_ai_info.route == TTOS_AI_ROUTE_HOST && g_ai_info.host_state == TTAI_STATE_CONNECTED)) {
        ai_col = COLOR_STATUS_OK;
    } else if (g_ai_info.route == TTOS_AI_ROUTE_HOST && g_ai_info.host_state == TTAI_STATE_BLOCKED) {
        ai_col = COLOR_STATUS_DANGER;
    }
    draw_pill(l.ai_btn.x, l.ai_btn.y, l.ai_btn.w, l.ai_btn.h, 5,
              with_alpha(ai_col, g_spotlight_open ? 200 : 36),
              with_alpha(ai_col, 130),
              g_spotlight_open ? 0xFFFFFFFFU : ai_col, "AI", true);

    // Clock HH:MM via Rtc (fallback: uptime)
    char clock_buf[16];
    format_clock_str(clock_buf);
    int cw = Font::measure_string(clock_buf, 1, true);
    int cx = l.clock_rect.x + (l.clock_rect.w - cw) / 2;
    Font::draw_string(cx, 7, clock_buf, theme.text_primary, 1, true);
}

void draw_sysmenu(const ThemePalette& theme) {
    if (!g_sysmenu_open) return;
    Rect mr = sysmenu_rect();
    Framebuffer::draw_shadow(mr.x, mr.y, mr.w, mr.h, 8, 14, 60);
    Framebuffer::draw_rounded_rect(mr.x, mr.y, mr.w, mr.h, 8, theme.win_bg);
    Framebuffer::draw_rounded_rect_outline(mr.x, mr.y, mr.w, mr.h, 8, 1, theme.win_border);

    const char* base_items[4] = {
        "Ueber TTOS",
        "TT-Settings",
        "Theme wechseln",
        "TTFS sperren",
    };
    for (int i = 0; i < 4; ++i) {
        Font::draw_string(mr.x + 14, mr.y + 14 + i * 28, base_items[i], theme.text_primary, 1, i == 0);
        if (i < 3) {
            Framebuffer::draw_rect(mr.x + 10, mr.y + 36 + i * 28, mr.w - 20, 1, theme.surface_border);
        }
    }

    // Visual separator before vault/power actions (spec rev 7 §6.7)
    int sep_y = mr.y + 8 + 4 * 28 + 3;
    Framebuffer::draw_rect(mr.x + 10, sep_y, mr.w - 20, 2, theme.surface_border);

    bool has_vault = sysmenu_has_vault_lock();
    const char* extra_items[3];
    uint32_t extra_colors[3];
    int extra_n = 0;
    if (has_vault) {
        extra_items[extra_n] = "Tresor sperren";
        extra_colors[extra_n] = theme.text_primary;
        ++extra_n;
    }
    extra_items[extra_n] = "Neustart...";
    extra_colors[extra_n] = theme.text_primary;
    ++extra_n;
    extra_items[extra_n] = "Herunterfahren...";
    extra_colors[extra_n] = COLOR_STATUS_DANGER;
    ++extra_n;

    int extra_y = mr.y + 8 + 4 * 28 + 8;
    for (int i = 0; i < extra_n; ++i) {
        Font::draw_string(mr.x + 14, extra_y + 6 + i * 28, extra_items[i], extra_colors[i], 1, false);
        if (i + 1 < extra_n) {
            Framebuffer::draw_rect(mr.x + 10, extra_y + 28 + i * 28, mr.w - 20, 1, theme.surface_border);
        }
    }
}

void draw_netmenu(const ThemePalette& theme) {
    if (!g_netmenu_open) return;
    Rect mr = netmenu_rect();
    Framebuffer::draw_shadow(mr.x, mr.y, mr.w, mr.h, 8, 14, 60);
    Framebuffer::draw_rounded_rect(mr.x, mr.y, mr.w, mr.h, 8, theme.win_bg);
    Framebuffer::draw_rounded_rect_outline(mr.x, mr.y, mr.w, mr.h, 8, 1, theme.win_border);

    // Row 0: Network status (spec rev 7 §6.8: driver name + ", statisch" if static)
    char line0[80];
    if (g_net_info.present == 0) {
        detail::copy_ascii_cstr(line0, sizeof(line0), "Netz: keine Karte");
    } else if (g_net_info.configured == 0) {
        detail::copy_ascii_cstr(line0, sizeof(line0), "Netz: DHCP laeuft...");
    } else {
        size_t pos = append_str(line0, 0, sizeof(line0), "Netz: ");
        pos = append_ipv4(line0, pos, sizeof(line0), g_net_info.ip);
        pos = append_str(line0, pos, sizeof(line0), "/");
        pos = append_uint(line0, pos, sizeof(line0), g_net_info.prefix_len);
        pos = append_str(line0, pos, sizeof(line0), " (");
        pos = append_str(line0, pos, sizeof(line0), g_net_info.nic[0] ? g_net_info.nic : "e1000");
        if (g_net_info.dhcp_state == TTOS_NET_DHCP_STATIC) {
            pos = append_str(line0, pos, sizeof(line0), ", statisch");
        }
        append_str(line0, pos, sizeof(line0), ")");
    }

    // Row 1: Firewall status
    char line1[64];
    {
        size_t pos = append_str(line1, 0, sizeof(line1), "Firewall: aktiv, ");
        pos = append_uint(line1, pos, sizeof(line1), g_net_info.in_blocked);
        append_str(line1, pos, sizeof(line1), " blockiert");
    }

    // Row 2: Active connections
    char line2[48];
    {
        size_t pos = append_str(line2, 0, sizeof(line2), "Verbindungen: ");
        append_uint(line2, pos, sizeof(line2), g_net_info.active_conns);
    }

    // Row 3: Kill-Switch toggle
    bool ks = ttnet_killswitch();
    const char* line3 = ks ? "[ Kill-Switch: AN ]" : "[ Kill-Switch: AUS ]";

    // Row 4: Launch TT-Sec
    const char* line4 = "TT-Sec oeffnen";

    const char* lines[5] = {line0, line1, line2, line3, line4};
    uint32_t colors[5] = {
        theme.text_primary,
        theme.text_secondary,
        theme.text_secondary,
        ks ? COLOR_STATUS_DANGER : theme.text_primary,
        theme.text_primary,
    };
    bool bolds[5] = {true, false, false, true, false};

    int c0, cy0, c1, cy1;
    Framebuffer::clip_rect(&c0, &cy0, &c1, &cy1);
    int tx0 = (mr.x + 12 > c0) ? (mr.x + 12) : c0;
    int tx1 = (mr.x + mr.w - 12 < c1) ? (mr.x + mr.w - 12) : c1;

    for (int i = 0; i < 5; ++i) {
        if (tx1 > tx0) {
            Framebuffer::set_clip_rect(tx0, cy0, tx1 - tx0, cy1 - cy0);
            Font::draw_string(mr.x + 14, mr.y + 14 + i * 28, lines[i], colors[i], 1, bolds[i]);
        }
        Framebuffer::set_clip_rect(c0, cy0, c1 - c0, cy1 - cy0);
        if (i < 4) {
            Framebuffer::draw_rect(mr.x + 10, mr.y + 36 + i * 28, mr.w - 20, 1, theme.surface_border);
        }
    }
}

void draw_spotlight(const ThemePalette& theme, const Rect& damage) {
    if (!g_spotlight_open || !g_spotlight_edit) return;
    Rect sr = spotlight_rect();
    Framebuffer::draw_shadow(sr.x, sr.y, sr.w, sr.h, 12, 22, 86);
    Framebuffer::draw_rounded_rect(sr.x, sr.y, sr.w, sr.h, 12, theme.win_bg);
    Framebuffer::draw_rounded_rect_outline(sr.x, sr.y, sr.w, sr.h, 12, 2, theme.accent);

    detail::ServerCanvas canvas(sr.x, sr.y, sr.w, sr.h, damage, theme, g_theme == ThemeMode::DARK);
    Rect input_r{16, 14, sr.w - 32, 34};
    ui::draw_line_edit(canvas, input_r, *g_spotlight_edit, true,
                       "Suche Apps, Dateien, > Befehl oder AI...", false);
    canvas.hline(14, 56, sr.w - 28, theme.surface_border);

    if (g_spotlight_answer_mode) {
        // Status line from launcher_answer_status() + state suffix (spec rev 8 §6.12)
        char status_line[128];
        size_t slen = ttos::apps::launcher_answer_status(status_line, sizeof(status_line) - 24);
        if (slen >= sizeof(status_line) - 24) {
            slen = sizeof(status_line) - 24;
        }
        status_line[slen] = '\0';

        uint32_t status_col = theme.text_secondary;
        if (g_spotlight_answer_state == AnswerState::RUNNING) {
            append_str(status_line, slen, sizeof(status_line), " - antwortet...");
        } else if (g_spotlight_answer_state == AnswerState::DONE) {
            append_str(status_line, slen, sizeof(status_line), " - fertig");
        } else if (g_spotlight_answer_state == AnswerState::ERROR) {
            append_str(status_line, slen, sizeof(status_line), " - Fehler");
            status_col = COLOR_STATUS_DANGER;
        }
        canvas.push_clip(12, SPOTLIGHT_ANSWER_STATUS_Y, sr.w - 24, 20);
        canvas.text(12, SPOTLIGHT_ANSWER_STATUS_Y, status_line, status_col, false);
        canvas.pop_clip();

        // Wrap UTF-8 answer text to (bar width - 24 px), breaking at spaces (else hard),
        // keeping the last 8 lines visible and appending '_' while RUNNING.
        struct AnswerLine {
            size_t start;
            size_t len;
            bool   cursor;
        };
        AnswerLine ring[SPOTLIGHT_ANSWER_MAX_LINES]{};
        size_t total_lines = 0;

        auto push_line = [&](size_t start, size_t len, bool cursor) {
            while (len > 0 && g_spotlight_answer_buf[start + len - 1] == '\r') {
                --len;
            }
            ring[total_lines % SPOTLIGHT_ANSWER_MAX_LINES] = AnswerLine{start, len, cursor};
            ++total_lines;
        };

        int adv = Font::char_advance(1, false);
        int text_w = sr.w - 24;
        int max_cols = (adv > 0 && text_w > adv) ? (text_w / adv) : 1;

        const char* buf = g_spotlight_answer_buf;
        size_t total_bytes = g_spotlight_answer_len;
        const auto* ubuf = reinterpret_cast<const uint8_t*>(buf);

        size_t line_start = 0;
        size_t pos = 0;
        int cols = 0;
        bool has_space = false;
        size_t last_space_pos = 0;
        size_t last_space_end = 0;

        while (pos < total_bytes) {
            uint32_t cp = 0;
            bool trunc = false;
            size_t step = utf8::decode_next(ubuf + pos, total_bytes - pos, &cp, &trunc);
            if (step == 0) {
                break;
            }
            if (cp == '\n') {
                push_line(line_start, pos - line_start, false);
                pos += step;
                line_start = pos;
                cols = 0;
                has_space = false;
                continue;
            }
            if (cp == '\r') {
                pos += step;
                continue;
            }
            if (cols >= max_cols) {
                if (has_space) {
                    push_line(line_start, last_space_pos - line_start, false);
                    line_start = last_space_end;
                    pos = line_start;
                } else {
                    push_line(line_start, pos - line_start, false);
                    line_start = pos;
                }
                cols = 0;
                has_space = false;
                continue;
            }
            if (cp == ' ') {
                has_space = true;
                last_space_pos = pos;
                last_space_end = pos + step;
            }
            pos += step;
            ++cols;
        }

        bool show_cursor = (g_spotlight_answer_state == AnswerState::RUNNING);
        if (show_cursor) {
            if (cols >= max_cols) {
                push_line(line_start, pos - line_start, false);
                push_line(pos, 0, true);
            } else {
                push_line(line_start, pos - line_start, true);
            }
        } else if (pos > line_start || total_lines == 0) {
            push_line(line_start, pos - line_start, false);
        }

        size_t visible = (total_lines < SPOTLIGHT_ANSWER_MAX_LINES) ? total_lines : SPOTLIGHT_ANSWER_MAX_LINES;
        size_t first_idx = (total_lines > visible) ? (total_lines - visible) : 0;

        canvas.push_clip(12, SPOTLIGHT_ANSWER_TEXT_Y, text_w,
                         static_cast<int>(SPOTLIGHT_ANSWER_MAX_LINES) * SPOTLIGHT_ANSWER_LINE_H);
        for (size_t i = 0; i < visible; ++i) {
            const AnswerLine& ln = ring[(first_idx + i) % SPOTLIGHT_ANSWER_MAX_LINES];
            int ly = SPOTLIGHT_ANSWER_TEXT_Y + static_cast<int>(i) * SPOTLIGHT_ANSWER_LINE_H;
            if (ln.len > 0) {
                canvas.text_n(12, ly, buf + ln.start, ln.len, theme.text_primary, false);
            }
            if (ln.cursor) {
                int cx = 12 + Font::measure_string_n(buf + ln.start, ln.len, 1, false);
                canvas.text(cx, ly, "_", theme.text_primary, false);
            }
        }
        canvas.pop_clip();

        canvas.hline(14, SPOTLIGHT_ANSWER_SEP_Y, sr.w - 28, theme.surface_border);
        canvas.push_clip(12, SPOTLIGHT_ANSWER_FOOTER_Y, sr.w - 24, 18);
        canvas.text(12, SPOTLIGHT_ANSWER_FOOTER_Y,
                    "Esc: schliessen   Ctrl+Enter: in TT-AI oeffnen",
                    theme.text_secondary, false);
        canvas.pop_clip();
    } else if (g_spotlight_count == 0) {
        ui::draw_label(canvas, 20, 72, "Keine Treffer", true, false);
    } else {
        for (size_t i = 0; i < g_spotlight_count; ++i) {
            const LaunchResult& res = g_spotlight_results[i];
            Rect row{10, 62 + static_cast<int>(i) * 40, sr.w - 20, 38};
            bool sel = (static_cast<int>(i) == g_spotlight_sel);
            if (sel) {
                canvas.fill_round_rect(row.x, row.y, row.w, row.h, 6,
                                       with_alpha(theme.accent, g_theme == ThemeMode::DARK ? 70 : 38));
                canvas.stroke_round_rect(row.x, row.y, row.w, row.h, 6, 1, with_alpha(theme.accent, 140));
            }

            const char* kind_lbl = "App";
            uint32_t kind_col = theme.accent;
            switch (res.kind) {
                case LaunchKind::APP:       kind_lbl = "App";   kind_col = theme.accent;        break;
                case LaunchKind::FILE:      kind_lbl = "Datei"; kind_col = 0xFF34AADC;          break;
                case LaunchKind::PROGRAM:   kind_lbl = "Prog";  kind_col = COLOR_STATUS_OK;     break;
                case LaunchKind::COMMAND:   kind_lbl = "Cmd";   kind_col = COLOR_STATUS_WARN;   break;
                case LaunchKind::ASSISTANT: kind_lbl = "AI";    kind_col = COLOR_INDIGO_ACCENT; break;
            }
            ui::draw_badge(canvas, row.x + 8, row.y + 9, kind_lbl, kind_col);
            canvas.push_clip(row.x + 76, row.y, row.w - 84, row.h);
            canvas.text(row.x + 78, row.y + 3, res.title, theme.text_primary, sel);
            canvas.text(row.x + 78, row.y + 20, res.subtitle, theme.text_secondary, false);
            canvas.pop_clip();
        }
    }

    Framebuffer::set_clip_rect(damage.x, damage.y, damage.w, damage.h);
}

void draw_unlock_modal(const ThemePalette& theme, const Rect& damage) {
    if (!g_unlock_open || !g_unlock_edit) return;
    Rect ur = unlock_modal_rect();
    Framebuffer::draw_shadow(ur.x, ur.y, ur.w, ur.h, 12, 26, 96);
    Framebuffer::draw_rounded_rect(ur.x, ur.y, ur.w, ur.h, 12, theme.win_bg);
    Framebuffer::draw_rounded_rect_outline(ur.x, ur.y, ur.w, ur.h, 12, 2,
                                           g_unlock_error ? 0xFFFF3B30U : theme.accent);

    detail::ServerCanvas canvas(ur.x, ur.y, ur.w, ur.h, damage, theme, g_theme == ThemeMode::DARK);
    ui::draw_badge(canvas, 24, 22, "TTFS", theme.accent);
    ui::draw_label(canvas, 84, 24, "TTFS Volume entsperren", false, true);
    ui::draw_label(canvas, 24, 56, "Passwort eingeben (Standard: ttos):", true, false);

    Rect input_r{24, 88, ur.w - 48, 34};
    ui::draw_line_edit(canvas, input_r, *g_unlock_edit, true, "Passwort...", true);

    if (g_unlock_error) {
        canvas.text(24, 132, "Falsches Passwort! Bitte erneut versuchen.", 0xFFFF3B30U, true);
    } else {
        ui::draw_label(canvas, 24, 132, "ChaCha20-Poly1305 AEAD verschluesselt", true, false);
    }

    Rect cancel_btn{24, ur.h - 52, 196, 34};
    Rect unlock_btn{ur.w - 220, ur.h - 52, 196, 34};
    ui::draw_button(canvas, cancel_btn, "Abbrechen", ButtonKind::SECONDARY, true);
    ui::draw_button(canvas, unlock_btn, "Entsperren", ButtonKind::PRIMARY, true);

    Framebuffer::set_clip_rect(damage.x, damage.y, damage.w, damage.h);
}

void draw_toasts(const ThemePalette& theme) {
    int sw = Framebuffer::width();
    int idx = 0;
    for (size_t i = 0; i < detail::MAX_TOASTS; ++i) {
        const detail::ToastEntry& t = g_toasts[i];
        if (!t.active) continue;

        int w = 304;
        int h = 38;
        int x = sw - w - 12;
        int y = Compositor::TOPBAR_HEIGHT + 12 + idx * 46;
        ++idx;

        uint32_t accent = COLOR_STATUS_INFO;
        switch (t.level) {
            case NotifyLevel::INFO:  accent = COLOR_STATUS_INFO; break;
            case NotifyLevel::OK:    accent = COLOR_STATUS_OK;   break;
            case NotifyLevel::WARN:  accent = COLOR_STATUS_WARN; break;
            case NotifyLevel::ERROR: accent = 0xFFFF3B30U;       break;
        }

        Framebuffer::draw_shadow(x, y, w, h, 8, 12, 56);
        Framebuffer::draw_rounded_rect(x, y, w, h, 8, theme.win_bg);
        Framebuffer::draw_rounded_rect_outline(x, y, w, h, 8, 1, theme.win_border);
        Framebuffer::draw_rounded_rect(x + 6, y + 7, 4, h - 14, 2, accent);

        int c0, cy0, c1, cy1;
        Framebuffer::clip_rect(&c0, &cy0, &c1, &cy1);
        int tx0 = (x + 18 > c0) ? (x + 18) : c0;
        int tx1 = (x + w - 10 < c1) ? (x + w - 10) : c1;
        if (tx1 > tx0) {
            Framebuffer::set_clip_rect(tx0, cy0, tx1 - tx0, cy1 - cy0);
            Font::draw_string(x + 18, y + 11, t.text, theme.text_primary, 1, false);
        }
        Framebuffer::set_clip_rect(c0, cy0, c1 - c0, cy1 - cy0);
    }
}

void draw_power_dialog(const ThemePalette& theme, const Rect& damage) {
    if (!g_power_dialog_open) return;

    Framebuffer::draw_rect(0, 0, Framebuffer::width(), Framebuffer::height(), 0x58000000U);

    Rect pr = power_modal_rect();
    Framebuffer::draw_shadow(pr.x, pr.y, pr.w, pr.h, 12, 26, 100);
    Framebuffer::draw_rounded_rect(pr.x, pr.y, pr.w, pr.h, 12, theme.win_bg);
    Framebuffer::draw_rounded_rect_outline(pr.x, pr.y, pr.w, pr.h, 12, 2,
                                           g_power_dialog_reboot ? theme.accent : COLOR_STATUS_DANGER);

    detail::ServerCanvas canvas(pr.x, pr.y, pr.w, pr.h, damage, theme, g_theme == ThemeMode::DARK);
    ui::draw_badge(canvas, 24, 20, "POWER", g_power_dialog_reboot ? theme.accent : COLOR_STATUS_DANGER);
    ui::draw_label(canvas, 96, 22,
                   g_power_dialog_reboot ? "TTOS neu starten?" : "TTOS herunterfahren?",
                   false, true);
    canvas.hline(20, 48, pr.w - 40, theme.surface_border);

    ui::draw_label(canvas, 24, 64, "Nicht gespeicherte Aenderungen gehen verloren.", false, false);
    if (g_stealth) {
        canvas.text(24, 90, "Stealth: Alle Daten im Arbeitsspeicher werden geloescht.",
                    COLOR_STATUS_WARN, false);
    }

    Rect cancel_btn{24, pr.h - 52, 200, 34};
    Rect ok_btn{pr.w - 224, pr.h - 52, 200, 34};
    ui::draw_button(canvas, cancel_btn, "Abbrechen", ButtonKind::SECONDARY, true);
    ui::draw_button(canvas, ok_btn,
                    g_power_dialog_reboot ? "Neu starten" : "Herunterfahren",
                    g_power_dialog_reboot ? ButtonKind::PRIMARY : ButtonKind::DANGER, true);

    Framebuffer::set_clip_rect(damage.x, damage.y, damage.w, damage.h);
}

void draw_vault_prompt(const detail::PromptEntry& p, const ThemePalette& theme, const Rect& damage) {
    ensure_vault_edits_for(p.id);
    Framebuffer::draw_rect(0, 0, Framebuffer::width(), Framebuffer::height(), 0x58000000U);

    Rect vr = vault_modal_rect(p.vault_mode);
    Framebuffer::draw_shadow(vr.x, vr.y, vr.w, vr.h, 12, 28, 110);
    Framebuffer::draw_rounded_rect(vr.x, vr.y, vr.w, vr.h, 12, theme.win_bg);
    Framebuffer::draw_rounded_rect_outline(vr.x, vr.y, vr.w, vr.h, 12, 2,
                                           g_vault_err[0] ? COLOR_STATUS_DANGER : theme.accent);

    detail::ServerCanvas canvas(vr.x, vr.y, vr.w, vr.h, damage, theme, g_theme == ThemeMode::DARK);
    const char* badge = (p.vault_mode == 5U) ? "TTFS" : "TRESOR";
    ui::draw_badge(canvas, 24, 18, badge, theme.accent);
    const char* title = "Tresor entsperren";
    if (p.vault_mode == 3U)      title = "Tresor einrichten";
    else if (p.vault_mode == 4U) title = "Tresor-Passwort aendern";
    else if (p.vault_mode == 5U) title = "TTFS-Passwort aendern";
    ui::draw_label(canvas, 102, 20, title, false, true);
    canvas.hline(20, 46, vr.w - 40, theme.surface_border);

    char msg[128];
    const char* app = p.app_name[0] ? p.app_name : "Unbekannt";
    if (p.vault_mode == 1U) {
        size_t pos = append_str(msg, 0, sizeof(msg), app);
        pos = append_str(msg, pos, sizeof(msg), " (PID ");
        pos = append_uint(msg, pos, sizeof(msg), p.pid);
        append_str(msg, pos, sizeof(msg), ") moechte auf den Tresor (/home/vault) zugreifen.");
    } else if (p.vault_mode == 2U) {
        size_t pos = append_str(msg, 0, sizeof(msg), "Tresor ist gesperrt. ");
        pos = append_str(msg, pos, sizeof(msg), app);
        pos = append_str(msg, pos, sizeof(msg), " (PID ");
        pos = append_uint(msg, pos, sizeof(msg), p.pid);
        append_str(msg, pos, sizeof(msg), ") braucht das Tresor-Passwort.");
    } else if (p.vault_mode == 3U) {
        size_t pos = append_str(msg, 0, sizeof(msg), app);
        pos = append_str(msg, pos, sizeof(msg), " (PID ");
        pos = append_uint(msg, pos, sizeof(msg), p.pid);
        append_str(msg, pos, sizeof(msg), ") moechte einen Tresor einrichten.");
    } else if (p.vault_mode == 4U) {
        size_t pos = append_str(msg, 0, sizeof(msg), app);
        pos = append_str(msg, pos, sizeof(msg), " (PID ");
        pos = append_uint(msg, pos, sizeof(msg), p.pid);
        append_str(msg, pos, sizeof(msg), ") moechte das Tresor-Passwort aendern.");
    } else {
        size_t pos = append_str(msg, 0, sizeof(msg), app);
        pos = append_str(msg, pos, sizeof(msg), " (PID ");
        pos = append_uint(msg, pos, sizeof(msg), p.pid);
        append_str(msg, pos, sizeof(msg), ") moechte das TTFS-Passwort aendern.");
    }
    canvas.push_clip(24, 56, vr.w - 48, 36);
    canvas.text(24, 58, msg, theme.text_primary, false);
    canvas.pop_clip();

    bool is_change = (p.vault_mode == 4U || p.vault_mode == 5U);
    ui::draw_label(canvas, 24, 84, is_change ? "Altes Passwort:" : "Passwort:", true, false);
    Rect pw1_r{24, 104, vr.w - 48, 34};
    if (g_vault_pw1) {
        ui::draw_line_edit(canvas, pw1_r, *g_vault_pw1, g_vault_focus == 0,
                           is_change ? "Altes Passwort..." : "Passwort...", true);
    }

    int info_y = 148;
    if (p.vault_mode == 3U) {
        ui::draw_label(canvas, 24, 144, "Wiederholen:", true, false);
        Rect pw2_r{24, 162, vr.w - 48, 34};
        if (g_vault_pw2) {
            ui::draw_line_edit(canvas, pw2_r, *g_vault_pw2, g_vault_focus == 1, "Passwort wiederholen...", true);
        }
        info_y = 206;
    } else if (is_change) {
        ui::draw_label(canvas, 24, 144, "Neues Passwort:", true, false);
        Rect pw2_r{24, 162, vr.w - 48, 34};
        if (g_vault_pw2) {
            ui::draw_line_edit(canvas, pw2_r, *g_vault_pw2, g_vault_focus == 1, "Neues Passwort...", true);
        }
        ui::draw_label(canvas, 24, 202, "Wiederholen:", true, false);
        Rect pw3_r{24, 220, vr.w - 48, 34};
        if (g_vault_pw3) {
            ui::draw_line_edit(canvas, pw3_r, *g_vault_pw3, g_vault_focus == 2, "Passwort wiederholen...", true);
        }
        info_y = 264;
    }

    if (g_vault_err[0] != '\0') {
        canvas.text(24, info_y, g_vault_err, COLOR_STATUS_DANGER, true);
    } else {
        uint64_t now_ms = Timer::uptime_ms();
        uint64_t elapsed = (now_ms >= p.created_ms) ? (now_ms - p.created_ms) : 0ULL;
        uint64_t rem_ms = (elapsed < TTOS_VAULT_PROMPT_TIMEOUT_MS) ? (TTOS_VAULT_PROMPT_TIMEOUT_MS - elapsed) : 0ULL;
        uint64_t rem_s = (rem_ms + 999ULL) / 1000ULL;
        char rem_txt[64];
        size_t pos = append_str(rem_txt, 0, sizeof(rem_txt), "Zeitlimit: ");
        pos = append_uint(rem_txt, pos, sizeof(rem_txt), rem_s);
        append_str(rem_txt, pos, sizeof(rem_txt), " s  (Esc: abbrechen, Enter: bestaetigen)");
        canvas.text(24, info_y, rem_txt, theme.text_secondary, false);
    }

    Rect left_btn{24, vr.h - 52, 224, 34};
    Rect right_btn{vr.w - 248, vr.h - 52, 224, 34};
    ui::draw_button(canvas, left_btn,
                    (p.vault_mode == 3U || is_change) ? "Abbrechen" : "Ablehnen",
                    ButtonKind::SECONDARY, true);
    ui::draw_button(canvas, right_btn,
                    is_change ? "Aendern" : ((p.vault_mode == 3U) ? "Einrichten" : "Entsperren"),
                    ButtonKind::PRIMARY, true);

    Framebuffer::set_clip_rect(damage.x, damage.y, damage.w, damage.h);
}

void draw_permission_prompt(const ThemePalette& theme, const Rect& damage) {
    detail::PromptEntry* p = active_prompt();
    if (!p) return;

    if (p->is_vault) {
        draw_vault_prompt(*p, theme, damage);
        return;
    }

    bool is_sys_admin = ((p->cap & TTOS_CAP_SYS_ADMIN) != 0);
    uint32_t accent_col = is_sys_admin ? COLOR_STATUS_DANGER : COLOR_STATUS_WARN;

    // Dim backdrop so kernel modal is unmistakably on top
    Framebuffer::draw_rect(0, 0, Framebuffer::width(), Framebuffer::height(), 0x58000000U);

    Rect pr = prompt_modal_rect();
    Framebuffer::draw_shadow(pr.x, pr.y, pr.w, pr.h, 12, 28, 110);
    Framebuffer::draw_rounded_rect(pr.x, pr.y, pr.w, pr.h, 12, theme.win_bg);
    Framebuffer::draw_rounded_rect_outline(pr.x, pr.y, pr.w, pr.h, 12, 2, accent_col);

    detail::ServerCanvas canvas(pr.x, pr.y, pr.w, pr.h, damage, theme, g_theme == ThemeMode::DARK);

    ui::draw_badge(canvas, 24, 18, "SANDBOX", accent_col);
    ui::draw_label(canvas, 108, 20, "Berechtigungsanfrage", false, true);
    canvas.hline(20, 46, pr.w - 40, theme.surface_border);

    // Line 1: "<name> (PID <n>) moechte:"
    char line1[96];
    size_t pos = append_str(line1, 0, sizeof(line1), p->app_name[0] ? p->app_name : "Unbekannt");
    pos = append_str(line1, pos, sizeof(line1), " (PID ");
    pos = append_uint(line1, pos, sizeof(line1), p->pid);
    append_str(line1, pos, sizeof(line1), ") moechte:");
    ui::draw_label(canvas, 24, 58, line1, false, true);

    // Line 2: "<ttsb_cap_describe(cap)>"
    char desc[96];
    size_t desc_len = ttsb_cap_describe(p->cap, reinterpret_cast<uint8_t*>(desc), sizeof(desc) - 1);
    if (desc_len >= sizeof(desc)) desc_len = sizeof(desc) - 1;
    desc[desc_len] = '\0';
    if (desc_len == 0) {
        detail::copy_ascii_cstr(desc, sizeof(desc), "Privilegierten Zugriff ausfuehren");
    }
    if (is_sys_admin) {
        canvas.text(24, 84, desc, COLOR_STATUS_DANGER, true);
    } else {
        ui::draw_label(canvas, 24, 84, desc, false, false);
    }

    // Optional vault locked hint (spec rev 7 §6.6)
    int info_y = 136;
    if ((p->cap & TTOS_CAP_VAULT) != 0 && Vfs::vault_state() != Vfs::VAULT_UNLOCKED) {
        canvas.text(24, 108, "Tresor ist gesperrt - zuerst in TT-Files entsperren",
                    COLOR_STATUS_WARN, false);
    } else {
        info_y = 124;
    }

    // Line 3: "Berechtigung: <kw>" and "Automatisch abgelehnt in <s> s"
    char kw[32];
    size_t kw_len = ttsb_cap_keyword(p->cap, reinterpret_cast<uint8_t*>(kw), sizeof(kw) - 1);
    if (kw_len >= sizeof(kw)) kw_len = sizeof(kw) - 1;
    kw[kw_len] = '\0';
    if (kw_len == 0) {
        detail::copy_ascii_cstr(kw, sizeof(kw), "unknown");
    }

    char left_info[64];
    pos = append_str(left_info, 0, sizeof(left_info), "Berechtigung: ");
    append_str(left_info, pos, sizeof(left_info), kw);
    ui::draw_label(canvas, 24, info_y, left_info, true, false);

    uint64_t now_ms = Timer::uptime_ms();
    uint64_t elapsed = (now_ms >= p->created_ms) ? (now_ms - p->created_ms) : 0ULL;
    uint64_t rem_ms = (elapsed < TTOS_PROMPT_TIMEOUT_MS) ? (TTOS_PROMPT_TIMEOUT_MS - elapsed) : 0ULL;
    uint64_t rem_s = (rem_ms + 999ULL) / 1000ULL;

    char right_info[48];
    pos = append_str(right_info, 0, sizeof(right_info), "Automatisch abgelehnt in ");
    pos = append_uint(right_info, pos, sizeof(right_info), rem_s);
    append_str(right_info, pos, sizeof(right_info), " s");
    int rw = canvas.text_width(right_info, false);
    canvas.text(pr.w - 24 - rw, info_y, right_info, accent_col, false);

    int btn_y = pr.h - 62;
    int hint_y = pr.h - 24;
    if (p->can_persist && !is_sys_admin) {
        int bw = (pr.w - 48 - 20) / 3;
        Rect deny_btn{24, btn_y, bw, 34};
        Rect once_btn{24 + bw + 10, btn_y, bw, 34};
        Rect always_btn{24 + (bw + 10) * 2, btn_y, pr.w - 48 - (bw + 10) * 2, 34};
        ui::draw_button(canvas, deny_btn, "Ablehnen", ButtonKind::DANGER, true);
        ui::draw_button(canvas, once_btn, "Einmal erlauben", ButtonKind::SECONDARY, true);
        ui::draw_button(canvas, always_btn, "Immer erlauben", ButtonKind::PRIMARY, true);

        const char* h_esc = "(Esc)";
        const char* h_e   = "(Alt+E)";
        const char* h_i   = "(Alt+I)";
        canvas.text(deny_btn.x + (deny_btn.w - canvas.text_width(h_esc, false)) / 2,
                    hint_y, h_esc, theme.text_secondary, false);
        canvas.text(once_btn.x + (once_btn.w - canvas.text_width(h_e, false)) / 2,
                    hint_y, h_e, theme.text_secondary, false);
        canvas.text(always_btn.x + (always_btn.w - canvas.text_width(h_i, false)) / 2,
                    hint_y, h_i, theme.text_secondary, false);
    } else {
        Rect deny_btn{24, btn_y, 240, 34};
        Rect allow_btn{pr.w - 264, btn_y, 240, 34};
        ui::draw_button(canvas, deny_btn, "Ablehnen", ButtonKind::DANGER, true);
        ui::draw_button(canvas, allow_btn, "Einmal erlauben", ButtonKind::PRIMARY, true);

        const char* h_esc = "(Esc)";
        const char* h_e   = "(Alt+E)";
        canvas.text(deny_btn.x + (deny_btn.w - canvas.text_width(h_esc, false)) / 2,
                    hint_y, h_esc, theme.text_secondary, false);
        canvas.text(allow_btn.x + (allow_btn.w - canvas.text_width(h_e, false)) / 2,
                    hint_y, h_e, theme.text_secondary, false);
    }

    Framebuffer::set_clip_rect(damage.x, damage.y, damage.w, damage.h);
}

void render_damage_region(const Rect& damage, const ThemePalette& theme, int top_idx,
                          const Rect& dock_rect, const Rect& toast_rect) {
    Framebuffer::set_clip_rect(damage.x, damage.y, damage.w, damage.h);
    draw_desktop_background(theme);

    // Windows bottom-to-top
    for (size_t i = 0; i < g_z_count; ++i) {
        int idx = g_z_order[i];
        const detail::WinSlot& s = g_slots[idx];
        if (!s.active || s.minimized) continue;
        Rect wr = detail::effective_outer_rect(s);
        if (!rects_intersect(damage.x, damage.y, damage.w, damage.h,
                             wr.x - Compositor::SHADOW_MARGIN, wr.y - Compositor::SHADOW_MARGIN,
                             wr.w + Compositor::SHADOW_MARGIN * 2, wr.h + Compositor::SHADOW_MARGIN * 2 + 8)) {
            continue;
        }
        draw_window(s, theme, idx == top_idx, damage);
    }

    // Dock
    if (rects_intersect(damage.x, damage.y, damage.w, damage.h,
                        dock_rect.x - Compositor::SHADOW_MARGIN, dock_rect.y - 36,
                        dock_rect.w + Compositor::SHADOW_MARGIN * 2, dock_rect.h + 36 + Compositor::SHADOW_MARGIN)) {
        draw_dock(theme);
    }

    // Top-Bar
    if (damage.y <= Compositor::TOPBAR_HEIGHT) {
        draw_topbar(theme);
    }

    // System Menu
    if (g_sysmenu_open) {
        draw_sysmenu(theme);
    }

    // Network Menu
    if (g_netmenu_open) {
        draw_netmenu(theme);
    }

    // Power confirmation dialog
    if (g_power_dialog_open) {
        draw_power_dialog(theme, damage);
    }

    // Spotlight
    if (g_spotlight_open) {
        draw_spotlight(theme, damage);
    }

    // Unlock modal
    if (g_unlock_open) {
        draw_unlock_modal(theme, damage);
    }

    // Toasts
    if (rects_intersect(damage.x, damage.y, damage.w, damage.h,
                        toast_rect.x, toast_rect.y, toast_rect.w, toast_rect.h)) {
        draw_toasts(theme);
    }

    // Permission prompt is ALWAYS on the very top layer (sec 6.6)
    if (active_prompt() != nullptr) {
        draw_permission_prompt(theme, damage);
    }
}

void render_frame() {
    if (g_shutdown_active || g_damage_count == 0 || !Framebuffer::is_ready()) {
        return;
    }

    uint64_t t0_us = Timer::uptime_us();

    const ThemePalette& theme = palette_for(g_theme);
    int top_idx = detail::top_visible_slot();
    DockItem dock_items[MAX_DOCK_ITEMS];
    Rect dock_rect{};
    build_dock_items(dock_items, &dock_rect, nullptr);
    Rect toast_rect = toast_region_rect();

    Framebuffer::reset_clip_rect();
    Cursor::hide();

    for (size_t i = 0; i < g_damage_count; ++i) {
        const Rect& d = g_damage[i];
        if (d.w <= 0 || d.h <= 0) continue;
        render_damage_region(d, theme, top_idx, dock_rect, toast_rect);
    }

    Framebuffer::reset_clip_rect();
    Cursor::show();

    for (size_t i = 0; i < g_damage_count; ++i) {
        const Rect& d = g_damage[i];
        if (d.w <= 0 || d.h <= 0) continue;
        Framebuffer::present_rect(d.x, d.y, d.w, d.h);
    }
    Framebuffer::present_rect(Cursor::x(), Cursor::y(), Cursor::WIDTH, Cursor::HEIGHT);

    g_damage_count = 0;

    uint64_t t1_us = Timer::uptime_us();
    uint32_t dt_us = (t1_us >= t0_us) ? static_cast<uint32_t>(t1_us - t0_us) : 0U;

    ++g_perf_frames;
    ++g_perf_sec_frames;
    g_frame_us_ring[g_frame_us_idx] = dt_us;
    g_frame_us_idx = (g_frame_us_idx + 1) & 63U;
    if (g_frame_us_count < 64) {
        ++g_frame_us_count;
    }
    if (dt_us > g_perf_max_us) {
        g_perf_max_us = dt_us;
    }
}

} // namespace

// ===========================================================================
// detail:: helpers (shared with ui.cpp & wm.cpp)
// ===========================================================================
namespace detail {

void secure_zero(void* ptr, size_t len) {
    if (!ptr) return;
    volatile uint8_t* p = static_cast<volatile uint8_t*>(ptr);
    for (size_t i = 0; i < len; ++i) {
        p[i] = 0;
    }
}

size_t str_len(const char* s) {
    if (!s) return 0;
    size_t n = 0;
    while (s[n] != '\0') {
        ++n;
    }
    return n;
}

bool str_eq(const char* a, const char* b) {
    if (!a || !b) return a == b;
    while (*a && *b) {
        if (*a != *b) return false;
        ++a;
        ++b;
    }
    return *a == *b;
}

void copy_ascii(char* dst, size_t dst_cap, const char* src, size_t max_src_len) {
    if (!dst || dst_cap == 0) return;
    size_t n = 0;
    if (src) {
        while (n + 1 < dst_cap && n < max_src_len && src[n] != '\0') {
            uint8_t u = static_cast<uint8_t>(src[n]);
            dst[n] = (u >= 0x20U && u <= 0x7EU) ? static_cast<char>(u) : ' ';
            ++n;
        }
    }
    dst[n] = '\0';
}

void copy_ascii_cstr(char* dst, size_t dst_cap, const char* src) {
    copy_ascii(dst, dst_cap, src, dst_cap > 0 ? (dst_cap - 1) : 0);
}

WinSlot* find_slot_by_id(uint32_t id) {
    if (id == 0) return nullptr;
    for (size_t i = 0; i < Wm::MAX_WINDOWS; ++i) {
        if (g_slots[i].active && g_slots[i].id == id) {
            return &g_slots[i];
        }
    }
    return nullptr;
}

WinSlot* find_builtin_by_app_id(const char* app_id) {
    if (!app_id || !*app_id) return nullptr;
    for (size_t i = 0; i < Wm::MAX_WINDOWS; ++i) {
        if (g_slots[i].active && g_slots[i].owner_pid == 0 && str_eq(g_slots[i].app_id, app_id)) {
            return &g_slots[i];
        }
    }
    return nullptr;
}

WinSlot* find_uwin(uint32_t pid, int64_t handle) {
    if (pid == 0 || handle < 1) return nullptr;
    for (size_t i = 0; i < Wm::MAX_WINDOWS; ++i) {
        if (g_slots[i].active && g_slots[i].owner_pid == pid &&
            static_cast<int64_t>(g_slots[i].id) == handle) {
            return &g_slots[i];
        }
    }
    return nullptr;
}

int slot_index_of(const WinSlot* s) {
    if (!s) return -1;
    if (s < &g_slots[0] || s >= &g_slots[Wm::MAX_WINDOWS]) return -1;
    return static_cast<int>(s - &g_slots[0]);
}

size_t count_uwin_for_pid(uint32_t pid) {
    if (pid == 0) return 0;
    size_t count = 0;
    for (size_t i = 0; i < Wm::MAX_WINDOWS; ++i) {
        if (g_slots[i].active && g_slots[i].owner_pid == pid) {
            ++count;
        }
    }
    return count;
}

int alloc_slot_index() {
    for (size_t i = 0; i < Wm::MAX_WINDOWS; ++i) {
        if (!g_slots[i].active) {
            g_slots[i] = WinSlot{};
            return static_cast<int>(i);
        }
    }
    return -1;
}

WinSlot* slot_at(int idx) {
    if (idx < 0 || static_cast<size_t>(idx) >= Wm::MAX_WINDOWS) return nullptr;
    return &g_slots[idx];
}

uint32_t alloc_win_id() {
    uint32_t id = g_next_win_id++;
    if (g_next_win_id == 0) {
        g_next_win_id = 1;
    }
    return id;
}

void next_cascade_pos(int w, int h, int* out_x, int* out_y) {
    int sw = Framebuffer::width();
    int sh = Framebuffer::height();
    int max_x = sw - w - 16;
    int max_y = sh - Compositor::DOCK_HEIGHT - Compositor::DOCK_MARGIN - h - 12;
    if (max_x < 16) max_x = 16;
    if (max_y < Compositor::TOPBAR_HEIGHT + 8) max_y = Compositor::TOPBAR_HEIGHT + 8;

    int x = CASCADE_START_X + g_cascade_idx * CASCADE_STEP;
    int y = CASCADE_START_Y + g_cascade_idx * CASCADE_STEP;
    if (x > max_x || y > max_y) {
        g_cascade_idx = 0;
        x = CASCADE_START_X;
        y = CASCADE_START_Y;
    } else {
        ++g_cascade_idx;
    }

    x = clamp_i(x, 12, max_x);
    y = clamp_i(y, Compositor::TOPBAR_HEIGHT + 8, max_y);
    if (out_x) *out_x = x;
    if (out_y) *out_y = y;
}

Rect effective_outer_rect(const WinSlot& s) {
    if (s.maximized && can_resize_slot(s)) {
        int sw = Framebuffer::width();
        int sh = Framebuffer::height();
        int work_h = sh - Compositor::TOPBAR_HEIGHT - Compositor::DOCK_HEIGHT - Compositor::DOCK_MARGIN * 2;
        if (work_h < 220) work_h = sh - Compositor::TOPBAR_HEIGHT - 8;
        int ow = sw;
        int oh = work_h;
        if (s.owner_pid > 0) {
            int max_ow = TTOS_WIN_MAX_W + 2;
            int max_oh = TTOS_WIN_MAX_H + Compositor::TITLEBAR_H + 2;
            if (ow > max_ow) ow = max_ow;
            if (oh > max_oh) oh = max_oh;
        }
        int ox = (sw - ow) / 2;
        return Rect{ox, Compositor::TOPBAR_HEIGHT + 1, ow, oh};
    }
    return Rect{s.x, s.y, s.w, s.h};
}

Rect content_screen_rect(const WinSlot& s) {
    Rect wr = effective_outer_rect(s);
    int cw = wr.w - 2;
    int ch = wr.h - Compositor::TITLEBAR_H - 2;
    if (cw < 0) cw = 0;
    if (ch < 0) ch = 0;
    return Rect{wr.x + 1, wr.y + Compositor::TITLEBAR_H + 1, cw, ch};
}

int top_visible_slot() {
    for (size_t i = g_z_count; i > 0; --i) {
        int idx = g_z_order[i - 1];
        if (g_slots[idx].active && !g_slots[idx].minimized) {
            return idx;
        }
    }
    return -1;
}

uint32_t focused_win_id() {
    return g_focused_id;
}

void z_push_front(int slot_idx) {
    if (slot_idx < 0 || static_cast<size_t>(slot_idx) >= Wm::MAX_WINDOWS) return;

    size_t found = g_z_count;
    for (size_t i = 0; i < g_z_count; ++i) {
        if (g_z_order[i] == slot_idx) {
            found = i;
            break;
        }
    }
    if (found < g_z_count) {
        for (size_t i = found; i + 1 < g_z_count; ++i) {
            g_z_order[i] = g_z_order[i + 1];
        }
        g_z_order[g_z_count - 1] = slot_idx;
    } else if (g_z_count < Wm::MAX_WINDOWS) {
        g_z_order[g_z_count++] = slot_idx;
    }
}

static void z_remove_slot(int slot_idx) {
    for (size_t i = 0; i < g_z_count; ++i) {
        if (g_z_order[i] == slot_idx) {
            for (size_t j = i; j + 1 < g_z_count; ++j) {
                g_z_order[j] = g_z_order[j + 1];
            }
            --g_z_count;
            break;
        }
    }
}

void focus_slot(int slot_idx) {
    if (slot_idx < 0 || static_cast<size_t>(slot_idx) >= Wm::MAX_WINDOWS) return;
    if (!g_slots[slot_idx].active) return;

    z_push_front(slot_idx);
    invalidate_slot(g_slots[slot_idx]);
    sync_focus();
}

void invalidate_slot(const WinSlot& s) {
    Rect wr = effective_outer_rect(s);
    Compositor::invalidate_rect(wr.x - Compositor::SHADOW_MARGIN,
                                wr.y - Compositor::SHADOW_MARGIN,
                                wr.w + Compositor::SHADOW_MARGIN * 2,
                                wr.h + Compositor::SHADOW_MARGIN * 2 + 8);
}

void invalidate_slot_content_rect(const WinSlot& s, int x, int y, int w, int h) {
    if (w <= 0 || h <= 0) return;
    Rect cr = content_screen_rect(s);
    int x0 = clamp_i(cr.x + x, cr.x, cr.x + cr.w);
    int y0 = clamp_i(cr.y + y, cr.y, cr.y + cr.h);
    int x1 = clamp_i(cr.x + x + w, cr.x, cr.x + cr.w);
    int y1 = clamp_i(cr.y + y + h, cr.y, cr.y + cr.h);
    if (x1 > x0 && y1 > y0) {
        Compositor::invalidate_rect(x0, y0, x1 - x0, y1 - y0);
    }
}

void invalidate_topbar() {
    Compositor::invalidate_rect(0, 0, Framebuffer::width(), Compositor::TOPBAR_HEIGHT + 2);
}

void invalidate_dock() {
    invalidate_dock_full();
}

void set_slot_title(WinSlot& s, const char* title, size_t max_chars) {
    size_t cap = (max_chars + 1 < sizeof(s.title)) ? (max_chars + 1) : sizeof(s.title);
    copy_ascii(s.title, cap, title ? title : "", max_chars);
    Rect wr = effective_outer_rect(s);
    Compositor::invalidate_rect(wr.x, wr.y, wr.w, Compositor::TITLEBAR_H + 2);
    if (s.id == g_focused_id) {
        invalidate_topbar();
    }
    if (s.owner_pid > 0) {
        invalidate_dock_full();
    }
}

void push_user_event(WinSlot& s, const ttos_event_t& ev_in) {
    if (!s.active || s.owner_pid == 0) return;
    ttos_event_t ev = ev_in;
    ev.time_ms = Timer::uptime_ms();

    // Coalesce consecutive MOUSE_MOVE events (sec 6.5)
    if (ev.type == TTOS_EV_MOUSE_MOVE && s.ev_count > 0) {
        size_t last = (s.ev_head + s.ev_count - 1) % TTOS_WIN_EVENT_QUEUE;
        if (s.ev_queue[last].type == TTOS_EV_MOUSE_MOVE) {
            s.ev_queue[last] = ev;
            return;
        }
    }

    // Coalesce pending RESIZE events: at most one waits, newest wins (spec rev 9 §6.13)
    if (ev.type == TTOS_EV_RESIZE && s.ev_count > 0) {
        for (size_t i = 0; i < s.ev_count; ++i) {
            size_t idx = (s.ev_head + i) % TTOS_WIN_EVENT_QUEUE;
            if (s.ev_queue[idx].type == TTOS_EV_RESIZE) {
                s.ev_queue[idx] = ev;
                return;
            }
        }
    }

    // Coalesce consecutive WHEEL events by summing steps (spec rev 9 §6.13)
    if (ev.type == TTOS_EV_WHEEL && s.ev_count > 0) {
        size_t last = (s.ev_head + s.ev_count - 1) % TTOS_WIN_EVENT_QUEUE;
        if (s.ev_queue[last].type == TTOS_EV_WHEEL) {
            int32_t sum = static_cast<int32_t>(s.ev_queue[last].key) + static_cast<int32_t>(ev.key);
            s.ev_queue[last] = ev;
            s.ev_queue[last].key = static_cast<uint32_t>(sum);
            return;
        }
    }

    // Ring full: drop oldest event (sec 6.5)
    if (s.ev_count >= TTOS_WIN_EVENT_QUEUE) {
        s.ev_head = (s.ev_head + 1) % TTOS_WIN_EVENT_QUEUE;
        --s.ev_count;
    }

    size_t tail = (s.ev_head + s.ev_count) % TTOS_WIN_EVENT_QUEUE;
    s.ev_queue[tail] = ev;
    ++s.ev_count;
}

void destroy_slot_now(int slot_idx) {
    if (slot_idx < 0 || static_cast<size_t>(slot_idx) >= Wm::MAX_WINDOWS) return;
    WinSlot& s = g_slots[slot_idx];
    if (!s.active) return;

    uint32_t old_id = s.id;
    bool was_focused = (old_id == g_focused_id);
    if (g_drag_win_id == old_id) {
        g_drag_mode = DRAG_NONE;
        g_drag_win_id = 0;
    }

    invalidate_slot(s);
    z_remove_slot(slot_idx);

    ttos::ui::App* app_to_delete = s.app;
    ServerWindow*  handle_to_delete = s.win_handle;
    uint64_t       phys_to_free = s.surface_phys;
    size_t         pages_to_free = s.surface_pages;

    s = WinSlot{};
    if (was_focused) {
        g_focused_id = 0;
    }

    if (app_to_delete) {
        delete app_to_delete;
    }
    if (handle_to_delete) {
        delete handle_to_delete;
    }
    if (phys_to_free != 0 && pages_to_free > 0) {
        Pmm::free_pages(phys_to_free, pages_to_free);
    }

    invalidate_dock_full();
    invalidate_topbar();
    sync_focus();
}

void mark_slot_pending_close(uint32_t win_id) {
    WinSlot* s = find_slot_by_id(win_id);
    if (s) {
        s->pending_close = true;
    }
}

void flush_pending_closes() {
    bool again = true;
    while (again) {
        again = false;
        for (size_t i = 0; i < Wm::MAX_WINDOWS; ++i) {
            if (g_slots[i].active && g_slots[i].pending_close) {
                destroy_slot_now(static_cast<int>(i));
                again = true;
                break;
            }
        }
    }
}

void request_close_slot(int slot_idx) {
    if (slot_idx < 0 || static_cast<size_t>(slot_idx) >= Wm::MAX_WINDOWS) return;
    WinSlot& s = g_slots[slot_idx];
    if (!s.active) return;

    if (s.owner_pid == 0 && s.app) {
        uint32_t id = s.id;
        bool allow_close = s.app->on_close_request();
        if (allow_close) {
            mark_slot_pending_close(id);
        }
        flush_pending_closes();
    } else if (s.owner_pid > 0) {
        ttos_event_t ev{};
        ev.type = TTOS_EV_CLOSE;
        push_user_event(s, ev);
        if (!s.close_requested) {
            s.close_requested = true;
            s.close_req_ms = Timer::uptime_ms();
        }
    }
}

// ---------------------------------------------------------------------------
// Wm facade backing implementations
// ---------------------------------------------------------------------------

bool server_is_dark() {
    return g_theme == ThemeMode::DARK;
}

void server_set_dark(bool dark) {
    ThemeMode next = dark ? ThemeMode::DARK : ThemeMode::LIGHT;
    bool changed = (next != g_theme);
    g_theme = next;
    // Always notify all user windows to redraw after set_dark (spec rev 10 §6.13)
    for (size_t i = 0; i < Wm::MAX_WINDOWS; ++i) {
        if (g_slots[i].active && g_slots[i].owner_pid > 0) {
            ttos_event_t ev{};
            ev.type = TTOS_EV_REDRAW;
            push_user_event(g_slots[i], ev);
        }
    }
    if (changed) {
        Compositor::invalidate_all();
    }
}

void server_notify(NotifyLevel level, const char* text) {
    // Shift left if full (max 4 stacked)
    size_t slot = MAX_TOASTS;
    for (size_t i = 0; i < MAX_TOASTS; ++i) {
        if (!g_toasts[i].active) {
            slot = i;
            break;
        }
    }
    if (slot == MAX_TOASTS) {
        for (size_t i = 0; i + 1 < MAX_TOASTS; ++i) {
            g_toasts[i] = g_toasts[i + 1];
        }
        slot = MAX_TOASTS - 1;
    }

    ToastEntry& t = g_toasts[slot];
    t.active = true;
    t.level = level;
    copy_ascii_cstr(t.text, sizeof(t.text), text ? text : "");
    t.expires_ms = Timer::uptime_ms() + TOAST_DURATION_MS;

    Rect tr = toast_region_rect();
    Compositor::invalidate_rect(tr.x - Compositor::SHADOW_MARGIN, tr.y - Compositor::SHADOW_MARGIN,
                                tr.w + Compositor::SHADOW_MARGIN * 2, tr.h + Compositor::SHADOW_MARGIN * 2);
}

void server_show_unlock_dialog() {
    if (g_stealth || Vfs::is_unlocked()) {
        return;
    }
    if (!g_unlock_edit) {
        g_unlock_edit = new LineEdit();
        if (!g_unlock_edit) return;
    }
    g_unlock_edit->set_secret(true);
    close_sysmenu();
    close_netmenu();
    close_spotlight();
    close_power_dialog();
    g_unlock_edit->clear();
    g_unlock_error = false;
    g_unlock_open = true;
    Rect ur = unlock_modal_rect();
    Compositor::invalidate_rect(ur.x - Compositor::SHADOW_MARGIN, ur.y - Compositor::SHADOW_MARGIN,
                                ur.w + Compositor::SHADOW_MARGIN * 2, ur.h + Compositor::SHADOW_MARGIN * 2 + 8);
}

void server_open_spotlight(const char* initial_query) {
    if (!g_spotlight_edit) {
        g_spotlight_edit = new LineEdit();
        if (!g_spotlight_edit) return;
    }
    close_sysmenu();
    close_netmenu();
    exit_spotlight_answer_mode(true);
    g_spotlight_open = true;
    g_spotlight_edit->set_text(initial_query ? initial_query : "");
    refresh_spotlight_query();
    invalidate_topbar();
}

size_t server_list_windows(WinListEntry* out, size_t max) {
    if (!out || max == 0) {
        return 0;
    }
    size_t written = 0;
    for (size_t i = g_z_count; i > 0 && written < max; --i) {
        int idx = g_z_order[i - 1];
        const WinSlot& s = g_slots[idx];
        if (!s.active) continue;

        WinListEntry& e = out[written++];
        e = WinListEntry{};
        e.id = s.id;
        e.owner_pid = s.owner_pid;
        copy_ascii_cstr(e.title, sizeof(e.title), s.title);
        copy_ascii_cstr(e.app_id, sizeof(e.app_id), s.app_id[0] ? s.app_id : "user");
        e.focused = (s.id == g_focused_id);
        e.minimized = s.minimized;
    }
    return written;
}

int32_t server_prompt_open(uint32_t pid, const char* app_name, uint64_t cap) {
    size_t pending = 0;
    size_t free_idx = PROMPT_SLOTS;
    for (size_t i = 0; i < PROMPT_SLOTS; ++i) {
        if (g_prompts[i].in_use) {
            if (g_prompts[i].state == 0) {
                ++pending;
            }
        } else if (free_idx == PROMPT_SLOTS) {
            free_idx = i;
        }
    }
    if (pending >= MAX_PENDING_PROMPTS || free_idx == PROMPT_SLOTS) {
        return TTOS_ERR_LIMIT;
    }

    int32_t id = g_next_prompt_id++;
    if (g_next_prompt_id <= 0) {
        g_next_prompt_id = 1;
    }

    PromptEntry& p = g_prompts[free_idx];
    p = PromptEntry{};
    p.in_use = true;
    p.id = id;
    p.pid = pid;
    copy_ascii_cstr(p.app_name, sizeof(p.app_name), app_name ? app_name : "Unbekannt");
    p.cap = cap;
    p.created_ms = Timer::uptime_ms();
    p.state = 0;
    p.can_persist = ((cap & TTOS_CAP_SYS_ADMIN) == 0) && ttsb_can_persist(pid, cap);
    p.is_vault = false;

    char kw[32];
    size_t kw_len = ttsb_cap_keyword(cap, reinterpret_cast<uint8_t*>(kw), sizeof(kw) - 1);
    if (kw_len >= sizeof(kw)) kw_len = sizeof(kw) - 1;
    kw[kw_len] = '\0';
    if (kw_len == 0) {
        copy_ascii_cstr(kw, sizeof(kw), "unknown");
    }
    Serial::info("TTOS_PROMPT_OPEN id=%d pid=%u app=%s cap=%s",
                 static_cast<int>(id), static_cast<unsigned int>(pid), p.app_name, kw);

    Compositor::invalidate_all();
    return id;
}

int32_t server_vault_prompt_open(uint32_t pid, const char* app_name, uint32_t mode) {
    if (mode < 1U || mode > 5U) {
        return TTOS_ERR_INVAL;
    }
    size_t pending = 0;
    size_t free_idx = PROMPT_SLOTS;
    for (size_t i = 0; i < PROMPT_SLOTS; ++i) {
        if (g_prompts[i].in_use) {
            if (g_prompts[i].state == 0) {
                ++pending;
            }
        } else if (free_idx == PROMPT_SLOTS) {
            free_idx = i;
        }
    }
    if (pending >= MAX_PENDING_PROMPTS || free_idx == PROMPT_SLOTS) {
        return TTOS_ERR_LIMIT;
    }

    int32_t id = g_next_prompt_id++;
    if (g_next_prompt_id <= 0) {
        g_next_prompt_id = 1;
    }

    PromptEntry& p = g_prompts[free_idx];
    p = PromptEntry{};
    p.in_use = true;
    p.id = id;
    p.pid = pid;
    copy_ascii_cstr(p.app_name, sizeof(p.app_name), app_name ? app_name : "Unbekannt");
    p.cap = TTOS_CAP_VAULT;
    p.created_ms = Timer::uptime_ms();
    p.state = 0;
    p.can_persist = false;
    p.is_vault = true;
    p.vault_mode = mode;
    p.vault_tries = 0;

    Serial::info("TTOS_VAULT_PROMPT_OPEN id=%d pid=%u app=%s mode=%s",
                 static_cast<int>(id),
                 static_cast<unsigned int>(pid),
                 p.app_name,
                 vault_mode_str(mode));

    Compositor::invalidate_all();
    return id;
}

int32_t server_prompt_state(int32_t prompt_id) {
    if (prompt_id <= 0) {
        return 2;
    }
    check_prompt_timeouts(Timer::uptime_ms());

    for (size_t i = 0; i < PROMPT_SLOTS; ++i) {
        PromptEntry& p = g_prompts[i];
        if (!p.in_use || p.id != prompt_id) continue;
        if (p.state == 0) {
            return 0;
        }
        int32_t result = p.state;
        p = PromptEntry{}; // Free after reading final state once (sec 6.6)
        return result;
    }
    return 2;
}

void server_proc_exited(uint32_t pid) {
    if (pid == 0) return;

    // Destroy all windows owned by pid
    for (size_t i = 0; i < Wm::MAX_WINDOWS; ++i) {
        if (g_slots[i].active && g_slots[i].owner_pid == pid) {
            destroy_slot_now(static_cast<int>(i));
        }
    }

    // Deny all pending prompts for pid (sandbox & vault)
    for (size_t i = 0; i < PROMPT_SLOTS; ++i) {
        if (g_prompts[i].in_use && g_prompts[i].pid == pid && g_prompts[i].state == 0) {
            resolve_prompt(g_prompts[i], 2, "deny");
        }
    }

    // Clear pending open-path storage for pid
    for (size_t i = 0; i < MAX_PROG_APPS; ++i) {
        if (g_open_paths[i].active && g_open_paths[i].pid == pid) {
            secure_zero(g_open_paths[i].path, sizeof(g_open_paths[i].path));
            g_open_paths[i].active = false;
            g_open_paths[i].pid = 0;
        }
    }

    // Clear and zero pending handoff storage for pid (spec rev 10 §6.13, §6.16)
    for (size_t i = 0; i < MAX_PROG_APPS; ++i) {
        if (g_handoff_slots[i].active && g_handoff_slots[i].pid == pid) {
            if (g_handoff_slots[i].data) {
                secure_zero(g_handoff_slots[i].data, sizeof(ttos_desk_handoff_t));
                ::kfree(g_handoff_slots[i].data);
                g_handoff_slots[i].data = nullptr;
            }
            g_handoff_slots[i].active = false;
            g_handoff_slots[i].pid = 0;
        }
    }

    // Clear ring-3 program-app mapping and log TTOS_APP_EXIT
    for (size_t i = 0; i < MAX_PROG_APPS; ++i) {
        if (g_prog_apps[i].active && g_prog_apps[i].pid == pid) {
            Serial::info("TTOS_APP_EXIT id=%s pid=%u",
                         g_prog_apps[i].app_id, static_cast<unsigned int>(pid));
            g_prog_apps[i] = ProgramAppEntry{};
            invalidate_dock_full();
        }
    }
}

ProgramAppEntry* find_prog_app_by_id(const char* app_id) {
    if (!app_id || !*app_id) return nullptr;
    for (size_t i = 0; i < MAX_PROG_APPS; ++i) {
        if (g_prog_apps[i].active && str_eq(g_prog_apps[i].app_id, app_id)) {
            return &g_prog_apps[i];
        }
    }
    return nullptr;
}

ProgramAppEntry* find_prog_app_by_pid(uint32_t pid) {
    if (pid == 0) return nullptr;
    for (size_t i = 0; i < MAX_PROG_APPS; ++i) {
        if (g_prog_apps[i].active && g_prog_apps[i].pid == pid) {
            return &g_prog_apps[i];
        }
    }
    return nullptr;
}

void register_prog_app(const char* app_id, uint32_t pid) {
    if (!app_id || !*app_id || pid == 0) return;
    ProgramAppEntry* existing = find_prog_app_by_id(app_id);
    if (existing) {
        existing->pid = pid;
        existing->window_logged = false;
        return;
    }
    for (size_t i = 0; i < MAX_PROG_APPS; ++i) {
        if (!g_prog_apps[i].active) {
            g_prog_apps[i] = ProgramAppEntry{};
            g_prog_apps[i].active = true;
            copy_ascii_cstr(g_prog_apps[i].app_id, sizeof(g_prog_apps[i].app_id), app_id);
            g_prog_apps[i].pid = pid;
            g_prog_apps[i].window_logged = false;
            return;
        }
    }
}

static void copy_path_cstr(char* dst, size_t dst_cap, const char* src) {
    if (!dst || dst_cap == 0) return;
    size_t n = 0;
    if (src) {
        while (n + 1 < dst_cap && src[n] != '\0') {
            dst[n] = src[n];
            ++n;
        }
    }
    dst[n] = '\0';
}

void set_open_path_for_pid(uint32_t pid, const char* path) {
    if (pid == 0 || !path || !*path) return;
    size_t free_idx = MAX_PROG_APPS;
    for (size_t i = 0; i < MAX_PROG_APPS; ++i) {
        if (g_open_paths[i].active && g_open_paths[i].pid == pid) {
            copy_path_cstr(g_open_paths[i].path, sizeof(g_open_paths[i].path), path);
            return;
        }
        if (!g_open_paths[i].active && free_idx == MAX_PROG_APPS) {
            free_idx = i;
        }
    }
    if (free_idx < MAX_PROG_APPS) {
        g_open_paths[free_idx].active = true;
        g_open_paths[free_idx].pid = pid;
        copy_path_cstr(g_open_paths[free_idx].path, sizeof(g_open_paths[free_idx].path), path);
    }
}

size_t server_take_open_path(uint32_t pid, char* out, size_t cap) {
    if (out && cap > 0) {
        out[0] = '\0';
    }
    if (pid == 0) {
        return 0;
    }
    for (size_t i = 0; i < MAX_PROG_APPS; ++i) {
        if (g_open_paths[i].active && g_open_paths[i].pid == pid) {
            size_t len = str_len(g_open_paths[i].path);
            if (out && cap > 0) {
                copy_path_cstr(out, cap, g_open_paths[i].path);
            }
            secure_zero(g_open_paths[i].path, sizeof(g_open_paths[i].path));
            g_open_paths[i].active = false;
            g_open_paths[i].pid = 0;
            return len;
        }
    }
    return 0;
}

WinSlot* find_first_uwin_for_pid(uint32_t pid) {
    if (pid == 0) return nullptr;
    WinSlot* best = nullptr;
    for (size_t i = 0; i < Wm::MAX_WINDOWS; ++i) {
        if (g_slots[i].active && g_slots[i].owner_pid == pid) {
            if (!best || g_slots[i].id < best->id) {
                best = &g_slots[i];
            }
        }
    }
    return best;
}

int64_t server_queue_launch(uint32_t from_pid, const char* app_id, const char* abs_path_or_null) {
    if (!app_id || !*app_id) {
        return TTOS_ERR_INVAL;
    }
    if (!ttos::apps::app_find(app_id)) {
        return TTOS_ERR_NOENT;
    }
    if (g_desk_q_count >= DESK_QUEUE_MAX) {
        return TTOS_ERR_LIMIT;
    }
    size_t tail = (g_desk_q_head + g_desk_q_count) % DESK_QUEUE_MAX;
    DeskReq& req = g_desk_queue[tail];
    req = DeskReq{};
    req.op = DeskOp::LAUNCH;
    req.from_pid = from_pid;
    copy_ascii_cstr(req.app_id, sizeof(req.app_id), app_id);
    if (abs_path_or_null && *abs_path_or_null) {
        copy_path_cstr(req.path, sizeof(req.path), abs_path_or_null);
    }
    ++g_desk_q_count;
    return TTOS_OK;
}

int64_t server_queue_open_path(uint32_t from_pid, const char* abs_path) {
    if (!abs_path || !*abs_path) {
        return TTOS_ERR_INVAL;
    }
    if (g_desk_q_count >= DESK_QUEUE_MAX) {
        return TTOS_ERR_LIMIT;
    }
    size_t tail = (g_desk_q_head + g_desk_q_count) % DESK_QUEUE_MAX;
    DeskReq& req = g_desk_queue[tail];
    req = DeskReq{};
    req.op = DeskOp::OPEN_PATH;
    req.from_pid = from_pid;
    copy_path_cstr(req.path, sizeof(req.path), abs_path);
    ++g_desk_q_count;
    return TTOS_OK;
}

int64_t server_queue_close_window(uint32_t win_id) {
    if (!find_slot_by_id(win_id)) {
        return TTOS_ERR_NOENT;
    }
    if (g_desk_q_count >= DESK_QUEUE_MAX) {
        return TTOS_ERR_LIMIT;
    }
    size_t tail = (g_desk_q_head + g_desk_q_count) % DESK_QUEUE_MAX;
    DeskReq& req = g_desk_queue[tail];
    req = DeskReq{};
    req.op = DeskOp::CLOSE_WIN;
    req.win_id = win_id;
    ++g_desk_q_count;
    return TTOS_OK;
}

int64_t server_set_handoff_for_pid(uint32_t pid, uint32_t from_pid, const ttos_desk_handoff_t& h) {
    if (pid == 0) {
        return TTOS_ERR_INVAL;
    }
    size_t free_idx = MAX_PROG_APPS;
    for (size_t i = 0; i < MAX_PROG_APPS; ++i) {
        if (g_handoff_slots[i].active && g_handoff_slots[i].pid == pid) {
            if (g_handoff_slots[i].data) {
                secure_zero(g_handoff_slots[i].data, sizeof(ttos_desk_handoff_t));
            } else {
                g_handoff_slots[i].data =
                    static_cast<ttos_desk_handoff_t*>(::kmalloc(sizeof(ttos_desk_handoff_t)));
                if (!g_handoff_slots[i].data) {
                    return TTOS_ERR_NOMEM;
                }
            }
            *g_handoff_slots[i].data = h;
            g_handoff_slots[i].data->from_pid = from_pid;
            return TTOS_OK;
        }
        if (!g_handoff_slots[i].active && free_idx == MAX_PROG_APPS) {
            free_idx = i;
        }
    }
    if (free_idx >= MAX_PROG_APPS) {
        return TTOS_ERR_LIMIT;
    }
    auto* buf = static_cast<ttos_desk_handoff_t*>(::kmalloc(sizeof(ttos_desk_handoff_t)));
    if (!buf) {
        return TTOS_ERR_NOMEM;
    }
    *buf = h;
    buf->from_pid = from_pid;
    g_handoff_slots[free_idx].active = true;
    g_handoff_slots[free_idx].pid = pid;
    g_handoff_slots[free_idx].data = buf;
    return TTOS_OK;
}

int64_t server_take_handoff(uint32_t pid, ttos_desk_handoff_t* out) {
    if (pid == 0 || !out) {
        return 0;
    }
    for (size_t i = 0; i < MAX_PROG_APPS; ++i) {
        if (g_handoff_slots[i].active && g_handoff_slots[i].pid == pid) {
            if (!g_handoff_slots[i].data) {
                g_handoff_slots[i].active = false;
                g_handoff_slots[i].pid = 0;
                return 0;
            }
            *out = *g_handoff_slots[i].data;
            secure_zero(g_handoff_slots[i].data, sizeof(ttos_desk_handoff_t));
            ::kfree(g_handoff_slots[i].data);
            g_handoff_slots[i].data = nullptr;
            g_handoff_slots[i].active = false;
            g_handoff_slots[i].pid = 0;
            return 1;
        }
    }
    return 0;
}

int64_t server_queue_handoff(uint32_t from_pid, const ttos_desk_handoff_t& h) {
    if (g_handoff_q_count >= HANDOFF_QUEUE_MAX) {
        return TTOS_ERR_LIMIT;
    }
    auto* buf = static_cast<ttos_desk_handoff_t*>(::kmalloc(sizeof(ttos_desk_handoff_t)));
    if (!buf) {
        return TTOS_ERR_NOMEM;
    }
    *buf = h;
    size_t tail = (g_handoff_q_head + g_handoff_q_count) % HANDOFF_QUEUE_MAX;
    g_handoff_queue[tail].from_pid = from_pid;
    g_handoff_queue[tail].data = buf;
    ++g_handoff_q_count;
    return TTOS_OK;
}

int64_t server_queue_session(uint32_t action, int64_t arg) {
    DeskOp op = DeskOp::NONE;
    if (action == Wm::SESSION_THEME) {
        op = DeskOp::SESSION_THEME;
    } else if (action == Wm::SESSION_TTFS_LOCK) {
        op = DeskOp::SESSION_TTFS_LOCK;
    } else {
        return TTOS_ERR_INVAL;
    }
    if (g_desk_q_count >= DESK_QUEUE_MAX) {
        return TTOS_ERR_LIMIT;
    }
    size_t tail = (g_desk_q_head + g_desk_q_count) % DESK_QUEUE_MAX;
    DeskReq& req = g_desk_queue[tail];
    req = DeskReq{};
    req.op = op;
    req.session_arg = arg;
    ++g_desk_q_count;
    return TTOS_OK;
}

uint32_t server_focused_pid() {
    int top_idx = top_visible_slot();
    if (top_idx < 0) {
        return 0;
    }
    const WinSlot& s = g_slots[top_idx];
    if (!s.active || s.minimized) {
        return 0;
    }
    if (s.owner_pid > 0) {
        return s.owner_pid;
    }
    if (s.app) {
        return s.app->foreground_pid();
    }
    return 0;
}

void server_show_power_dialog(bool reboot) {
    if (g_shutdown_active) {
        return;
    }
    close_sysmenu();
    close_netmenu();
    close_spotlight();
    g_power_dialog_reboot = reboot;
    g_power_dialog_open = true;
    Compositor::invalidate_all();
}

void server_perf(WmPerf* out) {
    if (!out) {
        return;
    }
    uint64_t sum = 0;
    for (size_t i = 0; i < g_frame_us_count; ++i) {
        sum += g_frame_us_ring[i];
    }
    out->frames = g_perf_frames;
    out->fps = g_perf_fps;
    out->frame_us_avg = (g_frame_us_count > 0)
                            ? static_cast<uint32_t>(sum / static_cast<uint64_t>(g_frame_us_count))
                            : 0U;
    out->frame_us_max = g_perf_max_us;
    out->idle_ticks = g_perf_idle_ticks;
}

void server_shutdown_begin(bool reboot) {
    exit_spotlight_answer_mode(true);
    g_shutdown_active = true;
    g_power_dialog_open = false;
    g_sysmenu_open = false;
    g_netmenu_open = false;
    g_spotlight_open = false;
    g_unlock_open = false;
    if (g_vault_pw1) g_vault_pw1->clear();
    if (g_vault_pw2) g_vault_pw2->clear();
    g_vault_err[0] = '\0';

    WmPerf perf{};
    server_perf(&perf);
    Serial::info("TTOS_WM_PERF frames=%llu fps=%u avg_us=%u max_us=%u",
                 static_cast<unsigned long long>(perf.frames),
                 static_cast<unsigned int>(perf.fps),
                 static_cast<unsigned int>(perf.frame_us_avg),
                 static_cast<unsigned int>(perf.frame_us_max));

    // Destroy all built-in apps without asking (spec rev 7 §5.12, §6.7)
    for (size_t i = 0; i < Wm::MAX_WINDOWS; ++i) {
        if (g_slots[i].active && g_slots[i].owner_pid == 0) {
            destroy_slot_now(static_cast<int>(i));
        }
    }

    // Zero-fill clipboard (spec rev 7 §6.9)
    Wm::clipboard_clear();

    // Draw shutdown screen immediately without frame-pacing (spec rev 7 §6.7)
    if (Framebuffer::is_ready()) {
        int sw = Framebuffer::width();
        int sh = Framebuffer::height();
        const ThemePalette& theme = palette_for(g_theme);

        Framebuffer::reset_clip_rect();
        Cursor::hide();
        Framebuffer::draw_rect(0, 0, sw, sh, 0x90000000U);

        int pw = 460;
        int ph = 124;
        int px = (sw - pw) / 2;
        int py = (sh - ph) / 2;
        Framebuffer::draw_shadow(px, py, pw, ph, 12, 24, 110);
        Framebuffer::draw_rounded_rect(px, py, pw, ph, 12, theme.win_bg);
        Framebuffer::draw_rounded_rect_outline(px, py, pw, ph, 12, 2, theme.accent);

        const char* title = reboot ? "TTOS startet neu..." : "TTOS wird heruntergefahren...";
        const char* sub   = "Speicher wird geloescht (Zero-Trace)";
        int tw = Font::measure_string(title, 1, true);
        int sw_txt = Font::measure_string(sub, 1, false);
        Font::draw_string(px + (pw - tw) / 2, py + 34, title, theme.text_primary, 1, true);
        Font::draw_string(px + (pw - sw_txt) / 2, py + 68, sub, theme.text_secondary, 1, false);

        Framebuffer::present();
    }
}

void server_shutdown_final() {
    g_shutdown_active = true;
    g_damage_count = 0;
    Cursor::hide();
    Framebuffer::wipe_all();
}

} // namespace detail

// ===========================================================================
// Public Compositor API (stable for main.cpp, sec 6.1)
// ===========================================================================

void Compositor::init(bool stealth_mode, bool heap_ok) {
    (void)heap_ok;
    g_stealth = stealth_mode;
    g_theme = ThemeMode::LIGHT;

    for (size_t i = 0; i < Wm::MAX_WINDOWS; ++i) {
        g_slots[i] = detail::WinSlot{};
        g_z_order[i] = 0;
    }
    g_z_count = 0;
    g_next_win_id = 1;
    g_cascade_idx = 0;
    g_focused_id = 0;

    for (size_t i = 0; i < detail::MAX_TOASTS; ++i) {
        g_toasts[i] = detail::ToastEntry{};
    }
    for (size_t i = 0; i < detail::PROMPT_SLOTS; ++i) {
        g_prompts[i] = detail::PromptEntry{};
    }
    g_next_prompt_id = 1;
    if (g_vault_pw1) g_vault_pw1->clear();
    if (g_vault_pw2) g_vault_pw2->clear();
    g_vault_active_id = 0;
    g_vault_focus = 0;
    g_vault_err[0] = '\0';

    for (size_t i = 0; i < MAX_PROG_APPS; ++i) {
        g_prog_apps[i] = detail::ProgramAppEntry{};
        g_open_paths[i] = OpenPathEntry{};
    }
    for (size_t i = 0; i < DESK_QUEUE_MAX; ++i) {
        g_desk_queue[i] = DeskReq{};
    }
    g_desk_q_head = 0;
    g_desk_q_count = 0;

    if (!g_spotlight_edit) {
        g_spotlight_edit = new LineEdit();
    } else {
        g_spotlight_edit->clear();
    }
    if (!g_unlock_edit) {
        g_unlock_edit = new LineEdit();
    } else {
        g_unlock_edit->clear();
    }
    if (g_unlock_edit) {
        g_unlock_edit->set_secret(true);
    }

    g_sysmenu_open = false;
    g_netmenu_open = false;
    g_power_dialog_open = false;
    g_power_dialog_reboot = false;
    g_shutdown_active = false;
    g_net_info = ttos_net_info_t{};
    ttnet_get_info(&g_net_info);
    g_last_killswitch = ttnet_killswitch();
    g_ai_info = ttos_ai_info_t{};
    ttai_get_info(&g_ai_info);
    g_spotlight_open = false;
    g_spotlight_count = 0;
    g_spotlight_sel = 0;
    g_spotlight_answer_mode = false;
    g_spotlight_answer_state = AnswerState::IDLE;
    detail::secure_zero(g_spotlight_answer_buf, sizeof(g_spotlight_answer_buf));
    g_spotlight_answer_len = 0;
    g_unlock_error = false;
    g_unlock_open = (!stealth_mode && !Vfs::is_unlocked());
    g_hovered_dock = -1;

    g_drag_mode = DRAG_NONE;
    g_drag_win_id = 0;
    g_prev_btns = 0;
    g_prev_mx = -1;
    g_prev_my = -1;
    g_mod_shift = false;
    g_mod_ctrl = false;
    g_mod_alt = false;

    uint64_t now_ms = Timer::uptime_ms();
    g_last_app_tick_ms = now_ms;
    g_last_sec = now_ms / 1000ULL;
    g_last_vfs_unlocked = Vfs::is_unlocked();
    format_clock_str(g_last_clock_str);
    g_last_net_prompt = false;

    g_damage_count = 0;
    g_last_frame_ms = now_ms;
    g_has_rendered_once = false;
    g_desktop_ready_logged = false;
    g_perf_frames = 0;
    g_perf_fps = 0;
    g_perf_max_us = 0;
    g_perf_idle_ticks = 0;
    g_perf_sec_start_ms = now_ms;
    g_perf_sec_frames = 0;
    g_perf_sec_idle = 0;
    g_frame_us_idx = 0;
    g_frame_us_count = 0;

    invalidate_all();
    render_frame();
    // Queue one full frame for the first tick_and_render() in the main loop so
    // TTOS_DESKTOP_READY is logged after TTOS_WM_OK and TTOS_BOOT_OK (spec rev 7 §3.4, §6.11).
    invalidate_all();

    Serial::ok("TTOS_WM_OK windows=%u apps=%u",
               static_cast<unsigned int>(Wm::MAX_WINDOWS),
               static_cast<unsigned int>(ttos::apps::app_count()));
}

void Compositor::toggle_theme() {
    detail::server_set_dark(g_theme != ThemeMode::DARK);
}

void Compositor::invalidate_rect(int x, int y, int w, int h) {
    if (g_shutdown_active || w <= 0 || h <= 0) return;
    int sw = Framebuffer::width();
    int sh = Framebuffer::height();
    int nx0 = clamp_i(x, 0, sw);
    int ny0 = clamp_i(y, 0, sh);
    int nx1 = clamp_i(x + w, 0, sw);
    int ny1 = clamp_i(y + h, 0, sh);
    if (nx0 >= nx1 || ny0 >= ny1) return;

    // R-FPS2: Merge overlapping or adjacent rectangles (up to 32 entries)
    bool merged = true;
    while (merged) {
        merged = false;
        for (size_t i = 0; i < g_damage_count; ++i) {
            const Rect& r = g_damage[i];
            int rx0 = r.x;
            int ry0 = r.y;
            int rx1 = r.x + r.w;
            int ry1 = r.y + r.h;
            if (rx0 <= nx1 && rx1 >= nx0 && ry0 <= ny1 && ry1 >= ny0) {
                if (rx0 < nx0) nx0 = rx0;
                if (ry0 < ny0) ny0 = ry0;
                if (rx1 > nx1) nx1 = rx1;
                if (ry1 > ny1) ny1 = ry1;
                // Remove entry i by swapping with last
                g_damage[i] = g_damage[g_damage_count - 1];
                --g_damage_count;
                merged = true;
                break;
            }
        }
    }

    if (g_damage_count < MAX_DAMAGE_RECTS) {
        g_damage[g_damage_count++] = Rect{nx0, ny0, nx1 - nx0, ny1 - ny0};
        return;
    }

    // Overflow: collapse all rectangles + new rectangle into one bounding box
    for (size_t i = 0; i < g_damage_count; ++i) {
        const Rect& r = g_damage[i];
        if (r.x < nx0) nx0 = r.x;
        if (r.y < ny0) ny0 = r.y;
        if (r.x + r.w > nx1) nx1 = r.x + r.w;
        if (r.y + r.h > ny1) ny1 = r.y + r.h;
    }
    g_damage[0] = Rect{nx0, ny0, nx1 - nx0, ny1 - ny0};
    g_damage_count = 1;
}

void Compositor::invalidate_all() {
    invalidate_rect(0, 0, Framebuffer::width(), Framebuffer::height());
}

void Compositor::handle_key_event(const KeyEvent& ev) {
    if (g_shutdown_active) {
        return;
    }
    // Track modifier state for MouseEvent
    g_mod_shift = ev.shift;
    g_mod_ctrl  = ev.ctrl;
    g_mod_alt   = ev.alt;

    if (!ev.pressed) {
        return;
    }

    // Priority 1: Permission / Vault popup (spec rev 9 §6.4, §6.14)
    detail::PromptEntry* p = active_prompt();
    if (p != nullptr) {
        if (p->is_vault) {
            ensure_vault_edits_for(p->id);
            if (ev.special == KeySpecial::ESCAPE) {
                resolve_vault_prompt(*p, 2, "deny");
                return;
            }
            if (ev.special == KeySpecial::TAB && p->vault_mode >= 3U) {
                int fields = (p->vault_mode == 3U) ? 2 : 3;
                g_vault_focus = (g_vault_focus + 1) % fields;
                Rect vr = vault_modal_rect(p->vault_mode);
                invalidate_rect(vr.x, vr.y, vr.w, vr.h);
                return;
            }
            if (ev.special == KeySpecial::ENTER) {
                submit_vault_prompt(*p);
                return;
            }
            LineEdit* target_edit = g_vault_pw1;
            if (p->vault_mode >= 3U && g_vault_focus == 1) {
                target_edit = g_vault_pw2;
            } else if ((p->vault_mode == 4U || p->vault_mode == 5U) && g_vault_focus == 2) {
                target_edit = g_vault_pw3;
            }
            if (target_edit && target_edit->handle_key(ev)) {
                g_vault_err[0] = '\0';
                Rect vr = vault_modal_rect(p->vault_mode);
                invalidate_rect(vr.x, vr.y, vr.w, vr.h);
            }
            return;
        }
        // Sandbox popup: Esc = deny, Alt+E = allow once, Alt+I = allow always (if visible); Enter ignored
        if (ev.special == KeySpecial::ESCAPE) {
            resolve_prompt(*p, 2, "deny");
        } else if (ev.alt && !ev.ctrl && (ev.ch == 'e' || ev.ch == 'E')) {
            resolve_prompt(*p, 1, "allow");
        } else if (ev.alt && !ev.ctrl && (ev.ch == 'i' || ev.ch == 'I') &&
                   p->can_persist && ((p->cap & TTOS_CAP_SYS_ADMIN) == 0)) {
            resolve_prompt(*p, 3, "allow_always");
        }
        return;
    }

    // Priority 2: Unlock dialog (sec 6.4, sec 6.7)
    if (g_unlock_open) {
        if (ev.special == KeySpecial::ESCAPE) {
            close_unlock_modal();
            return;
        }
        if (ev.special == KeySpecial::ENTER) {
            submit_unlock();
            return;
        }
        if (g_unlock_edit && g_unlock_edit->handle_key(ev)) {
            g_unlock_error = false;
            Rect ur = unlock_modal_rect();
            invalidate_rect(ur.x, ur.y, ur.w, ur.h);
        }
        return;
    }

    // Priority 3: Spotlight & Spotlight answer mode (spec rev 8 §6.4, §6.7, §6.12)
    if (g_spotlight_open) {
        if (ev.special == KeySpecial::ESCAPE || (ev.alt && !ev.ctrl && ev.ch == ' ')) {
            close_spotlight();
            return;
        }
        if (g_spotlight_answer_mode) {
            if (ev.ctrl && ev.special == KeySpecial::ENTER) {
                close_spotlight(false);
                ttos::apps::launcher_answer_to_ai();
                return;
            }
            if (ev.special == KeySpecial::ENTER) {
                const char* cur = g_spotlight_edit ? g_spotlight_edit->text() : "";
                if (!start_spotlight_answer(cur)) {
                    LaunchResult fallback{};
                    size_t cnt = ttos::apps::launcher_query(cur, &fallback, 1);
                    close_spotlight();
                    if (cnt > 0) {
                        ttos::apps::launcher_activate(fallback);
                    }
                }
                return;
            }
            uint32_t sp_cp = (ev.cp != 0) ? ev.cp : static_cast<uint32_t>(static_cast<uint8_t>(ev.ch));
            bool is_edit_key = (ev.special == KeySpecial::BACKSPACE ||
                                ev.special == KeySpecial::DELETE ||
                                (!ev.ctrl && !ev.alt && utf8::is_printable_cp(sp_cp)) ||
                                (ev.ctrl && !ev.alt &&
                                 (ev.ch == 'v' || ev.ch == 'V' || ev.ch == 'x' || ev.ch == 'X')));
            if (is_edit_key) {
                if (g_spotlight_edit) {
                    g_spotlight_edit->handle_key(ev);
                }
                exit_spotlight_answer_mode(true);
                refresh_spotlight_query();
                return;
            }
            if (g_spotlight_edit && g_spotlight_edit->handle_key(ev)) {
                Rect sr = spotlight_rect();
                invalidate_rect(sr.x, sr.y, sr.w, 60);
            }
            return;
        }
        if (ev.special == KeySpecial::UP) {
            if (g_spotlight_count > 0) {
                g_spotlight_sel = (g_spotlight_sel > 0)
                                      ? (g_spotlight_sel - 1)
                                      : static_cast<int>(g_spotlight_count - 1);
                Rect sr = spotlight_rect();
                invalidate_rect(sr.x, sr.y, sr.w, sr.h);
            }
            return;
        }
        if (ev.special == KeySpecial::DOWN) {
            if (g_spotlight_count > 0) {
                g_spotlight_sel = (g_spotlight_sel + 1) % static_cast<int>(g_spotlight_count);
                Rect sr = spotlight_rect();
                invalidate_rect(sr.x, sr.y, sr.w, sr.h);
            }
            return;
        }
        if (ev.special == KeySpecial::ENTER) {
            const char* q = g_spotlight_edit ? g_spotlight_edit->text() : "";
            if (g_spotlight_count > 0 && g_spotlight_sel >= 0 &&
                static_cast<size_t>(g_spotlight_sel) < g_spotlight_count) {
                LaunchResult chosen = g_spotlight_results[g_spotlight_sel];
                if (chosen.kind == LaunchKind::ASSISTANT || query_starts_with_qmark(q)) {
                    const char* target = (chosen.kind == LaunchKind::ASSISTANT) ? chosen.target : q;
                    if (start_spotlight_answer(target)) {
                        return;
                    }
                }
                close_spotlight();
                ttos::apps::launcher_activate(chosen);
            } else if (query_starts_with_qmark(q) && start_spotlight_answer(q)) {
                return;
            } else {
                close_spotlight();
            }
            return;
        }
        if (g_spotlight_edit && g_spotlight_edit->handle_key(ev)) {
            refresh_spotlight_query();
        }
        return;
    }

    // Power confirmation dialog (same priority as system menu: Esc = cancel, Enter = confirm)
    if (g_power_dialog_open) {
        if (ev.special == KeySpecial::ESCAPE) {
            close_power_dialog();
        } else if (ev.special == KeySpecial::ENTER) {
            confirm_power_dialog();
        }
        return;
    }

    // Priority 4: Global shortcuts (sec 6.4; F1 is NOT globally bound)
    if (ev.alt && !ev.ctrl && ev.ch == ' ') {
        detail::server_open_spotlight(nullptr);
        return;
    }
    if (ev.alt && !ev.ctrl && ev.special == KeySpecial::TAB) {
        // Focus next non-minimized window
        int visible[Wm::MAX_WINDOWS];
        size_t vcount = 0;
        for (size_t i = 0; i < g_z_count; ++i) {
            int idx = g_z_order[i];
            if (g_slots[idx].active && !g_slots[idx].minimized) {
                visible[vcount++] = idx;
            }
        }
        if (vcount >= 2) {
            // Bring the window just below the current top (or bottom-most cycle) to front
            int next_idx = visible[0];
            detail::focus_slot(next_idx);
        }
        return;
    }
    if (ev.alt && !ev.ctrl && ev.special == KeySpecial::F4) {
        int top_idx = detail::top_visible_slot();
        if (top_idx >= 0) {
            detail::request_close_slot(top_idx);
        }
        return;
    }
    if (ev.ctrl && ev.alt && (ev.ch == 't' || ev.ch == 'T')) {
        Wm::launch("term", nullptr);
        return;
    }
    if (ev.ctrl && ev.alt && (ev.ch == 'k' || ev.ch == 'K')) {
        ttnet_set_killswitch(true, 0);
        ttnet_get_info(&g_net_info);
        g_last_killswitch = true;
        detail::server_notify(NotifyLevel::WARN, "Netzwerk gekappt (Kill-Switch)");
        detail::invalidate_topbar();
        if (g_netmenu_open) {
            invalidate_netmenu();
        }
        return;
    }
    if (!ev.ctrl && !ev.alt && ev.special == KeySpecial::F2) {
        toggle_theme();
        return;
    }
    if (ev.special == KeySpecial::ESCAPE && (g_sysmenu_open || g_netmenu_open)) {
        close_sysmenu();
        close_netmenu();
        return;
    }

    // Priority 5: Focused window (sec 6.4)
    int top_idx = detail::top_visible_slot();
    if (top_idx < 0) {
        return;
    }
    detail::WinSlot& s = g_slots[top_idx];
    if (s.owner_pid == 0 && s.app) {
        s.app->on_key(ev);
        detail::flush_pending_closes();
    } else if (s.owner_pid > 0) {
        ttos_event_t uev{};
        uev.type = TTOS_EV_KEY_DOWN;
        uev.mods = current_mods_mask();
        uev.key  = static_cast<uint32_t>(ev.special);
        uev.ch   = (ev.cp != 0) ? ev.cp : static_cast<uint32_t>(static_cast<uint8_t>(ev.ch));
        detail::push_user_event(s, uev);
    }
}

__attribute__((noinline))
static void process_desktop_queues() {
    auto path_ends_ttsh_ci = [](const char* p) -> bool {
        size_t n = detail::str_len(p);
        if (n < 5) return false;
        const char* s = p + (n - 5);
        auto lo = [](char c) -> char { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c; };
        return s[0] == '.' && lo(s[1]) == 't' && lo(s[2]) == 't' && lo(s[3]) == 's' && lo(s[4]) == 'h';
    };
    auto handle_ring3_ttsh = [](const char* path) {
        for (size_t i = 0; path[i] != '\0'; ++i) {
            if (path[i] == ' ') {
                detail::server_notify(NotifyLevel::WARN, "Pfad mit Leerzeichen wird nicht unterstuetzt");
                return;
            }
        }
        char cmd[264];
        size_t pos = append_str(cmd, 0, sizeof(cmd), "run ");
        pos = append_str(cmd, pos, sizeof(cmd), path);
        ttos::apps::app_handoff("term", TTOS_HANDOFF_TERM_LINE, cmd, pos);
    };

    while (g_desk_q_count > 0) {
        DeskReq req = g_desk_queue[g_desk_q_head];
        g_desk_queue[g_desk_q_head] = DeskReq{};
        g_desk_q_head = (g_desk_q_head + 1) % DESK_QUEUE_MAX;
        --g_desk_q_count;

        switch (req.op) {
            case DeskOp::LAUNCH:
                if (req.from_pid != 0 && detail::str_eq(req.app_id, "term") &&
                    req.path[0] != '\0' && path_ends_ttsh_ci(req.path)) {
                    handle_ring3_ttsh(req.path);
                } else {
                    Wm::launch_ex(req.app_id, req.path[0] ? req.path : nullptr);
                }
                break;
            case DeskOp::OPEN_PATH:
                if (req.from_pid != 0 && path_ends_ttsh_ci(req.path)) {
                    handle_ring3_ttsh(req.path);
                } else {
                    Wm::open_path(req.path);
                }
                break;
            case DeskOp::CLOSE_WIN:
                Wm::close_window(req.win_id);
                break;
            case DeskOp::SESSION_THEME:
                Wm::set_dark(req.session_arg != 0);
                break;
            case DeskOp::SESSION_TTFS_LOCK:
                Vfs::lock();
                Wm::show_unlock_dialog();
                break;
            default:
                break;
        }
    }

    // Process queued handoffs (max 4, spec rev 10 §6.16 no. 2)
    while (g_handoff_q_count > 0) {
        QueuedHandoff qh = g_handoff_queue[g_handoff_q_head];
        g_handoff_queue[g_handoff_q_head] = QueuedHandoff{};
        g_handoff_q_head = (g_handoff_q_head + 1) % HANDOFF_QUEUE_MAX;
        --g_handoff_q_count;

        if (!qh.data) continue;
        int64_t hr = Wm::handoff(qh.from_pid, *qh.data);
        if (hr < 0) {
            const AppInfo* info = ttos::apps::app_find(qh.data->app_id);
            const char* title = (info && info->title && info->title[0]) ? info->title : qh.data->app_id;
            char msg[96];
            size_t pos = append_str(msg, 0, sizeof(msg), "Uebergabe an ");
            pos = append_str(msg, pos, sizeof(msg), title);
            append_str(msg, pos, sizeof(msg), " fehlgeschlagen");
            detail::server_notify(NotifyLevel::ERROR, msg);
        }
        detail::secure_zero(qh.data, sizeof(ttos_desk_handoff_t));
        ::kfree(qh.data);
    }
}

void Compositor::tick_and_render() {
    if (g_shutdown_active) {
        return;
    }

    handle_mouse_input();
    process_desktop_queues();

    if (!Timer::consume_frame_tick()) {
        return;
    }

    uint64_t now_ms = Timer::uptime_ms();

    // Update per-second performance statistics (R-FPS7)
    if (now_ms >= g_perf_sec_start_ms && (now_ms - g_perf_sec_start_ms) >= 1000ULL) {
        g_perf_fps = g_perf_sec_frames;
        g_perf_idle_ticks = g_perf_sec_idle;
        g_perf_sec_frames = 0;
        g_perf_sec_idle = 0;
        g_perf_sec_start_ms = now_ms;
    }

    // Built-in App::on_tick every 100 ms for every open window (including minimized ones, sec 6.3)
    if (now_ms >= g_last_app_tick_ms && (now_ms - g_last_app_tick_ms) >= detail::APP_TICK_INTERVAL_MS) {
        g_last_app_tick_ms = now_ms;

        uint32_t ids[Wm::MAX_WINDOWS];
        size_t n = 0;
        for (size_t i = 0; i < Wm::MAX_WINDOWS; ++i) {
            if (g_slots[i].active && g_slots[i].owner_pid == 0 && g_slots[i].app) {
                ids[n++] = g_slots[i].id;
            }
        }
        for (size_t i = 0; i < n; ++i) {
            detail::WinSlot* s = detail::find_slot_by_id(ids[i]);
            if (s && s->active && s->app && !s->pending_close) {
                s->app->on_tick(now_ms);
                detail::flush_pending_closes();
            }
        }
    }

    // User window close fallback: kill owner if still alive 5 s after TTOS_EV_CLOSE (sec 6.5)
    uint32_t kill_pids[Wm::MAX_WINDOWS];
    size_t kill_n = 0;
    for (size_t i = 0; i < Wm::MAX_WINDOWS; ++i) {
        detail::WinSlot& s = g_slots[i];
        if (s.active && s.owner_pid > 0 && s.close_requested &&
            now_ms >= s.close_req_ms && (now_ms - s.close_req_ms) >= detail::UWIN_CLOSE_TIMEOUT_MS) {
            s.close_requested = false;
            kill_pids[kill_n++] = s.owner_pid;
        }
    }
    for (size_t i = 0; i < kill_n; ++i) {
        ttos::proc::kill(kill_pids[i]);
    }

    // Permission prompt 30 s timeouts (sec 6.6)
    check_prompt_timeouts(now_ms);

    // Toast expirations (3 s, sec 6.7)
    bool toasts_changed = false;
    for (size_t i = 0; i < detail::MAX_TOASTS; ++i) {
        if (g_toasts[i].active && now_ms >= g_toasts[i].expires_ms) {
            g_toasts[i].active = false;
            toasts_changed = true;
        }
    }
    if (toasts_changed) {
        // Compact remaining toasts cleanly
        size_t w = 0;
        for (size_t i = 0; i < detail::MAX_TOASTS; ++i) {
            if (g_toasts[i].active) {
                if (w != i) {
                    g_toasts[w] = g_toasts[i];
                    g_toasts[i].active = false;
                }
                ++w;
            }
        }
        Rect tr = toast_region_rect();
        invalidate_rect(tr.x - SHADOW_MARGIN, tr.y - SHADOW_MARGIN,
                        tr.w + SHADOW_MARGIN * 2, tr.h + SHADOW_MARGIN * 2);
    }

    // R-FPS5: Top-Bar periodic check (max 1/s): invalidate ONLY on minute or value changes
    uint64_t cur_sec = now_ms / 1000ULL;
    if (cur_sec != g_last_sec) {
        g_last_sec = cur_sec;

        bool topbar_dirty = false;

        char clock_now[16];
        format_clock_str(clock_now);
        if (!detail::str_eq(clock_now, g_last_clock_str)) {
            detail::copy_ascii_cstr(g_last_clock_str, sizeof(g_last_clock_str), clock_now);
            topbar_dirty = true;
        }

        ttos_net_info_t net_now{};
        ttnet_get_info(&net_now);
        bool net_prompt_now = has_pending_net_prompt();
        if (net_info_topbar_differs(net_now, g_net_info) || net_prompt_now != g_last_net_prompt) {
            g_net_info = net_now;
            g_last_net_prompt = net_prompt_now;
            topbar_dirty = true;
            if (g_netmenu_open) {
                invalidate_netmenu();
            }
        }

        ttos_ai_info_t ai_now{};
        ttai_get_info(&ai_now);
        if (ai_now.route != g_ai_info.route ||
            ai_now.local_state != g_ai_info.local_state ||
            ai_now.host_state != g_ai_info.host_state) {
            g_ai_info = ai_now;
            topbar_dirty = true;
        }

        if (topbar_dirty) {
            detail::invalidate_topbar();
        }
        if (detail::PromptEntry* ap = active_prompt()) {
            Rect pr = ap->is_vault ? vault_modal_rect(ap->vault_mode) : prompt_modal_rect();
            invalidate_rect(pr.x, pr.y, pr.w, pr.h);
        }
    }

    bool unlocked_now = Vfs::is_unlocked();
    if (unlocked_now != g_last_vfs_unlocked) {
        g_last_vfs_unlocked = unlocked_now;
        detail::invalidate_topbar();
    }

    bool ks_now = ttnet_killswitch();
    if (ks_now != g_last_killswitch) {
        g_last_killswitch = ks_now;
        ttnet_get_info(&g_net_info);
        detail::invalidate_topbar();
        if (g_netmenu_open) {
            invalidate_netmenu();
        }
    }

    // Spotlight inline answer streaming (spec rev 8 §6.12, R-FPS2)
    if (g_spotlight_open && g_spotlight_answer_mode &&
        g_spotlight_answer_state == AnswerState::RUNNING) {
        AnswerState next_state =
            ttos::apps::launcher_answer_poll(g_spotlight_answer_buf, sizeof(g_spotlight_answer_buf));
        g_spotlight_answer_buf[sizeof(g_spotlight_answer_buf) - 1] = '\0';
        size_t next_len = detail::str_len(g_spotlight_answer_buf);
        if (next_state != g_spotlight_answer_state || next_len != g_spotlight_answer_len) {
            g_spotlight_answer_state = next_state;
            g_spotlight_answer_len = next_len;
            Rect ar = spotlight_answer_rect();
            invalidate_rect(ar.x, ar.y, ar.w, ar.h);
        }
    }

    detail::flush_pending_closes();

    // R-FPS1: Frame pacing (16 ms) only when damaged (no catch-up)
    if (g_damage_count == 0) {
        ++g_perf_sec_idle;
        return;
    }

    if (g_has_rendered_once && now_ms < g_last_frame_ms + 16ULL) {
        return;
    }

    g_last_frame_ms = now_ms;
    g_has_rendered_once = true;
    render_frame();

    // R-FPS8: Log TTOS_DESKTOP_READY once after the first complete frame in main loop
    if (!g_desktop_ready_logged) {
        g_desktop_ready_logged = true;
        Serial::ok("TTOS_DESKTOP_READY ms=%llu", static_cast<unsigned long long>(Timer::uptime_ms()));
    }
}

} // namespace ttos::gui
