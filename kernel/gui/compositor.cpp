#include "gui/compositor.hpp"
#include "drivers/ata.hpp"
#include "drivers/framebuffer.hpp"
#include "drivers/keyboard.hpp"
#include "drivers/timer.hpp"
#include "fs/vfs.hpp"
#include "gui/cursor.hpp"
#include "gui/font.hpp"
#include "mm/heap.hpp"
#include "mm/pmm.hpp"
#include "mm/vmm.hpp"

namespace ttos::gui {

using ttos::drivers::Ata;
using ttos::drivers::Framebuffer;
using ttos::drivers::KeyEvent;
using ttos::drivers::KeySpecial;
using ttos::drivers::Keyboard;
using ttos::drivers::Timer;
using ttos::fs::TtfsStats;
using ttos::fs::Vfs;
using ttos::fs::VfsDirEntry;
using ttos::mm::Heap;
using ttos::mm::Pmm;
using ttos::mm::Vmm;

WindowState Compositor::windows_[Compositor::APP_COUNT]{};
int Compositor::z_order_[Compositor::APP_COUNT]{};

ThemeMode Compositor::theme_mode_ = ThemeMode::LIGHT;
bool Compositor::stealth_mode_ = false;
bool Compositor::heap_ok_ = false;
bool Compositor::firewall_active_ = true;
bool Compositor::code_ran_ = false;
int Compositor::files_section_ = 0;

bool Compositor::unlock_modal_open_ = false;
bool Compositor::unlock_error_ = false;
char Compositor::unlock_pw_buf_[33]{};
size_t Compositor::unlock_pw_len_ = 0;

uint64_t Compositor::files_cur_inode_ = 1;
char Compositor::files_cur_path_[64] = "/";
VfsDirEntry Compositor::files_entries_[16]{};
size_t Compositor::files_entry_count_ = 0;
int Compositor::files_selected_idx_ = -1;
char Compositor::files_preview_[256]{};
bool Compositor::files_preview_verified_ = false;
uint32_t Compositor::files_new_counter_ = 1;

bool Compositor::sysmenu_open_ = false;
bool Compositor::spotlight_open_ = false;
int Compositor::hovered_dock_idx_ = -1;

int Compositor::dragging_app_ = -1;
int Compositor::drag_off_x_ = 0;
int Compositor::drag_off_y_ = 0;
uint8_t Compositor::prev_buttons_ = 0;

uint64_t Compositor::last_uptime_sec_ = 0;
uint64_t Compositor::last_blink_phase_ = 0;
bool Compositor::blink_on_ = true;

bool Compositor::dirty_ = false;
int Compositor::dirty_x0_ = 0;
int Compositor::dirty_y0_ = 0;
int Compositor::dirty_x1_ = 0;
int Compositor::dirty_y1_ = 0;

namespace {

inline bool pt_in_rect(int px, int py, int x, int y, int w, int h) {
    return px >= x && px < (x + w) && py >= y && py < (y + h);
}

inline bool rects_intersect(int ax, int ay, int aw, int ah, int bx, int by, int bw, int bh) {
    return ax < (bx + bw) && (ax + aw) > bx && ay < (by + bh) && (ay + ah) > by;
}

inline bool pt_in_circle(int px, int py, int cx, int cy, int r) {
    int dx = px - cx;
    int dy = py - cy;
    return (dx * dx + dy * dy) <= (r * r);
}

inline int clamp_i(int v, int lo, int hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

size_t append_str(char* dst, size_t pos, size_t max_len, const char* src) {
    if (!src) src = "";
    while (*src && pos + 1 < max_len) {
        dst[pos++] = *src++;
    }
    dst[pos] = '\0';
    return pos;
}

size_t append_uint(char* dst, size_t pos, size_t max_len, uint64_t val) {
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
    for (int i = len - 1; i >= 0 && pos + 1 < max_len; --i) {
        dst[pos++] = tmp[i];
    }
    dst[pos] = '\0';
    return pos;
}

void format_mm_ss(char* buf, size_t max_len, uint64_t sec, const char* prefix) {
    size_t p = append_str(buf, 0, max_len, prefix);
    uint64_t m = (sec / 60ULL) % 100ULL;
    uint64_t s = sec % 60ULL;
    if (p + 5 < max_len) {
        buf[p++] = static_cast<char>('0' + (m / 10ULL));
        buf[p++] = static_cast<char>('0' + (m % 10ULL));
        buf[p++] = ':';
        buf[p++] = static_cast<char>('0' + (s / 10ULL));
        buf[p++] = static_cast<char>('0' + (s % 10ULL));
        buf[p] = '\0';
    }
}

void draw_pill(int x, int y, int w, int h, int radius, uint32_t bg, uint32_t border, uint32_t fg, const char* text, bool bold) {
    Framebuffer::draw_rounded_rect(x, y, w, h, radius, bg);
    if ((border >> 24) > 0) {
        Framebuffer::draw_rounded_rect_outline(x, y, w, h, radius, 1, border);
    }
    int tw = Font::measure_string(text, 1, bold);
    int tx = x + (w - tw) / 2;
    int ty = y + (h - Font::line_height(1)) / 2 + 1;
    Font::draw_string(tx, ty, text, fg, 1, bold);
}

void draw_progress_bar(int x, int y, int w, int h, uint64_t num, uint64_t den, uint32_t fill_color, const ThemePalette& theme) {
    Framebuffer::draw_rounded_rect(x, y, w, h, h / 2, theme.surface_border);
    if (den == 0) return;
    uint64_t pct_w = (num * static_cast<uint64_t>(w)) / den;
    int fw = static_cast<int>(pct_w);
    if (fw < h && num > 0) fw = h;
    if (fw > w) fw = w;
    if (fw > 0) {
        Framebuffer::draw_rounded_rect(x, y, fw, h, h / 2, fill_color);
    }
}

Rect sysmenu_rect() {
    return Rect{8, Compositor::TOPBAR_HEIGHT + 4, 244, 152};
}

Rect spotlight_rect() {
    int sw = Framebuffer::width();
    int sh = Framebuffer::height();
    int w = (sw >= 600) ? 540 : (sw - 40);
    int h = 116;
    return Rect{(sw - w) / 2, sh / 3 - 40, w, h};
}

Rect unlock_modal_rect() {
    int sw = Framebuffer::width();
    int sh = Framebuffer::height();
    int w = 460;
    int h = 248;
    return Rect{(sw - w) / 2, (sh - h) / 2, w, h};
}

const char* const FILES_SIDEBAR_LABELS[9] = {
    "Home", "Projects", "Docs", "SecRpt", "Vault", "Apps", "System", "Models", "Tmp",
};

const char* const FILES_SIDEBAR_PATHS[9] = {
    "/home", "/home/projects", "/home/documents", "/home/security_reports",
    "/home/vault", "/apps", "/system", "/models", "/tmp",
};

} // namespace

void Compositor::init_windows() {
    int sw = Framebuffer::width();
    int sh = Framebuffer::height();

    windows_[0] = WindowState{
        AppId::TERM, "TT-Term", ">_", 0xFF1F2430,
        64, 72, 490, 320, 64, 72, 490, 320,
        true, false, false,
    };
    windows_[1] = WindowState{
        AppId::CODE, "TT-Code - scanner.py", "<>", 0xFF007AFF,
        (sw >= 960) ? 270 : 110, (sh >= 660) ? 210 : 120, 560, 370,
        (sw >= 960) ? 270 : 110, (sh >= 660) ? 210 : 120, 560, 370,
        true, false, false,
    };
    windows_[2] = WindowState{
        AppId::FILES, "TT-Files (TTFS Explorer)", "FL", 0xFF34AADC,
        150, 108, 560, 380, 150, 108, 560, 380,
        true, false, false,
    };
    windows_[3] = WindowState{
        AppId::SEC, "TT-Sec", "SC", 0xFFFF3B30,
        240, 140, 560, 360, 240, 140, 560, 360,
        false, false, false,
    };
    windows_[4] = WindowState{
        AppId::AI, "TT-AI", "AI", 0xFF5856D6,
        300, 130, 520, 350, 300, 130, 520, 350,
        false, false, false,
    };
    windows_[5] = WindowState{
        AppId::MONITOR, "TT-Monitor", "MN", 0xFF28CD41,
        (sw >= 1180) ? (sw - 530) : 220, 76, 480, 330,
        (sw >= 1180) ? (sw - 530) : 220, 76, 480, 330,
        true, false, false,
    };
    windows_[6] = WindowState{
        AppId::SETTINGS, "TT-Settings", "ST", 0xFF8E8E93,
        (sw - 520) / 2, 140, 520, 350, (sw - 520) / 2, 140, 520, 350,
        false, false, false,
    };

    // Bottom-to-top initial Z-order: Term -> Monitor -> Code -> Files (focused on top)
    z_order_[0] = static_cast<int>(AppId::SEC);
    z_order_[1] = static_cast<int>(AppId::AI);
    z_order_[2] = static_cast<int>(AppId::SETTINGS);
    z_order_[3] = static_cast<int>(AppId::TERM);
    z_order_[4] = static_cast<int>(AppId::MONITOR);
    z_order_[5] = static_cast<int>(AppId::CODE);
    z_order_[6] = static_cast<int>(AppId::FILES);
}

void Compositor::init(bool stealth_mode, bool heap_ok) {
    stealth_mode_ = stealth_mode;
    heap_ok_ = heap_ok;
    theme_mode_ = ThemeMode::LIGHT;
    firewall_active_ = true;
    code_ran_ = false;
    files_section_ = 1; // /home/projects
    unlock_error_ = false;
    unlock_pw_len_ = 0;
    unlock_pw_buf_[0] = '\0';
    unlock_modal_open_ = !Vfs::is_unlocked();
    files_new_counter_ = 1;
    sysmenu_open_ = false;
    spotlight_open_ = false;
    hovered_dock_idx_ = -1;
    dragging_app_ = -1;
    prev_buttons_ = 0;
    last_uptime_sec_ = 0;
    last_blink_phase_ = 0;
    blink_on_ = true;

    init_windows();
    if (Vfs::is_unlocked()) {
        navigate_files_path("/home/projects", 1);
    }
    invalidate_all();
    render();
}

Rect Compositor::effective_window_rect(const WindowState& win) {
    if (win.maximized) {
        int sw = Framebuffer::width();
        int sh = Framebuffer::height();
        int work_h = sh - TOPBAR_HEIGHT - DOCK_HEIGHT - DOCK_MARGIN * 2;
        if (work_h < 220) work_h = sh - TOPBAR_HEIGHT - 10;
        return Rect{0, TOPBAR_HEIGHT + 1, sw, work_h};
    }
    return Rect{win.x, win.y, win.w, win.h};
}

Rect Compositor::dock_rect() {
    constexpr int icon_size = 38;
    constexpr int icon_gap  = 12;
    constexpr int pad_x     = 16;
    int dock_w = pad_x * 2 + APP_COUNT * icon_size + (APP_COUNT - 1) * icon_gap;
    int dock_x = (Framebuffer::width() - dock_w) / 2;
    int dock_y = Framebuffer::height() - DOCK_HEIGHT - DOCK_MARGIN;
    return Rect{dock_x, dock_y, dock_w, DOCK_HEIGHT};
}

void Compositor::bring_to_front(int app_idx) {
    int pos = -1;
    for (int i = 0; i < APP_COUNT; ++i) {
        if (z_order_[i] == app_idx) {
            pos = i;
            break;
        }
    }
    if (pos < 0 || pos == APP_COUNT - 1) {
        return;
    }
    for (int i = pos; i < APP_COUNT - 1; ++i) {
        z_order_[i] = z_order_[i + 1];
    }
    z_order_[APP_COUNT - 1] = app_idx;
}

int Compositor::top_visible_app() {
    for (int i = APP_COUNT - 1; i >= 0; --i) {
        int idx = z_order_[i];
        if (windows_[idx].open && !windows_[idx].minimized) {
            return idx;
        }
    }
    return -1;
}

void Compositor::toggle_theme() {
    theme_mode_ = (theme_mode_ == ThemeMode::LIGHT) ? ThemeMode::DARK : ThemeMode::LIGHT;
    invalidate_all();
}

void Compositor::invalidate_rect(int x, int y, int w, int h) {
    if (w <= 0 || h <= 0 || !Framebuffer::is_ready()) {
        return;
    }
    int x0 = clamp_i(x, 0, Framebuffer::width());
    int y0 = clamp_i(y, 0, Framebuffer::height());
    int x1 = clamp_i(x + w, 0, Framebuffer::width());
    int y1 = clamp_i(y + h, 0, Framebuffer::height());
    if (x0 >= x1 || y0 >= y1) {
        return;
    }

    if (!dirty_) {
        dirty_x0_ = x0;
        dirty_y0_ = y0;
        dirty_x1_ = x1;
        dirty_y1_ = y1;
        dirty_ = true;
    } else {
        if (x0 < dirty_x0_) dirty_x0_ = x0;
        if (y0 < dirty_y0_) dirty_y0_ = y0;
        if (x1 > dirty_x1_) dirty_x1_ = x1;
        if (y1 > dirty_y1_) dirty_y1_ = y1;
    }
}

void Compositor::invalidate_all() {
    dirty_x0_ = 0;
    dirty_y0_ = 0;
    dirty_x1_ = Framebuffer::width();
    dirty_y1_ = Framebuffer::height();
    dirty_ = true;
}

void Compositor::invalidate_window_bounds(const Rect& r) {
    invalidate_rect(r.x - SHADOW_MARGIN, r.y - SHADOW_MARGIN,
                    r.w + SHADOW_MARGIN * 2, r.h + SHADOW_MARGIN * 2 + 8);
}

void Compositor::invalidate_dock() {
    Rect dr = dock_rect();
    invalidate_rect(dr.x - SHADOW_MARGIN, dr.y - 36,
                    dr.w + SHADOW_MARGIN * 2, dr.h + 36 + SHADOW_MARGIN);
}

void Compositor::navigate_files_path(const char* path, int sidebar_idx) {
    if (!Vfs::is_unlocked()) {
        files_entry_count_ = 0;
        files_selected_idx_ = -1;
        files_preview_[0] = '\0';
        files_preview_verified_ = false;
        return;
    }
    uint64_t ino = Vfs::lookup_path(path);
    if (ino == 0) {
        return;
    }
    files_cur_inode_ = ino;
    append_str(files_cur_path_, 0, sizeof(files_cur_path_), path);
    if (sidebar_idx >= 0 && sidebar_idx < 9) {
        files_section_ = sidebar_idx;
    }
    files_selected_idx_ = -1;
    files_preview_[0] = '\0';
    files_preview_verified_ = false;
    refresh_files_listing();
}

void Compositor::refresh_files_listing() {
    if (!Vfs::is_unlocked()) {
        files_entry_count_ = 0;
        return;
    }
    files_entry_count_ = Vfs::list_dir(files_cur_inode_, files_entries_, 16);
    if (files_entry_count_ > 0 && files_selected_idx_ < 0) {
        for (size_t i = 0; i < files_entry_count_; ++i) {
            if (files_entries_[i].file_type != ttos::fs::VFS_TYPE_DIR) {
                files_selected_idx_ = static_cast<int>(i);
                int64_t n = Vfs::read_file(files_entries_[i].inode_id, files_preview_, sizeof(files_preview_) - 1);
                if (n >= 0) {
                    files_preview_[n] = '\0';
                    files_preview_verified_ = true;
                }
                break;
            }
        }
    }
}

void Compositor::submit_unlock(const char* pw) {
    if (Vfs::unlock(pw)) {
        unlock_modal_open_ = false;
        unlock_error_ = false;
        unlock_pw_len_ = 0;
        unlock_pw_buf_[0] = '\0';
        Keyboard::clear_typed_text();
        navigate_files_path("/home/projects", 1);
        int fl = static_cast<int>(AppId::FILES);
        windows_[fl].open = true;
        windows_[fl].minimized = false;
        bring_to_front(fl);
        invalidate_all();
    } else {
        unlock_error_ = true;
        unlock_pw_len_ = 0;
        unlock_pw_buf_[0] = '\0';
        Rect ur = unlock_modal_rect();
        invalidate_rect(ur.x - SHADOW_MARGIN, ur.y - SHADOW_MARGIN,
                        ur.w + SHADOW_MARGIN * 2, ur.h + SHADOW_MARGIN * 2);
    }
}

bool Compositor::handle_unlock_click(int mx, int my) {
    if (!unlock_modal_open_) {
        return false;
    }
    Rect ur = unlock_modal_rect();
    int by = ur.y + ur.h - 52;
    if (pt_in_rect(mx, my, ur.x + 24, by, 194, 32)) {
        submit_unlock(unlock_pw_len_ == 0 ? "ttos" : unlock_pw_buf_);
        return true;
    }
    if (pt_in_rect(mx, my, ur.x + 230, by, 206, 32)) {
        submit_unlock("ttos");
        return true;
    }
    return true;
}

void Compositor::handle_key_event(const KeyEvent& ev) {
    if (!ev.pressed) {
        return;
    }

    if (unlock_modal_open_) {
        Rect ur = unlock_modal_rect();
        if (ev.special == KeySpecial::ENTER) {
            submit_unlock(unlock_pw_len_ == 0 ? "ttos" : unlock_pw_buf_);
            return;
        }
        if (ev.special == KeySpecial::BACKSPACE) {
            if (unlock_pw_len_ > 0) {
                --unlock_pw_len_;
                unlock_pw_buf_[unlock_pw_len_] = '\0';
                invalidate_rect(ur.x - SHADOW_MARGIN, ur.y - SHADOW_MARGIN,
                                ur.w + SHADOW_MARGIN * 2, ur.h + SHADOW_MARGIN * 2);
            }
            return;
        }
        if (ev.special == KeySpecial::ESCAPE) {
            unlock_pw_len_ = 0;
            unlock_pw_buf_[0] = '\0';
            unlock_error_ = false;
            invalidate_rect(ur.x - SHADOW_MARGIN, ur.y - SHADOW_MARGIN,
                            ur.w + SHADOW_MARGIN * 2, ur.h + SHADOW_MARGIN * 2);
            return;
        }
        if (ev.ch >= 0x20 && ev.ch <= 0x7E && unlock_pw_len_ < sizeof(unlock_pw_buf_) - 1) {
            unlock_pw_buf_[unlock_pw_len_++] = ev.ch;
            unlock_pw_buf_[unlock_pw_len_] = '\0';
            unlock_error_ = false;
            invalidate_rect(ur.x - SHADOW_MARGIN, ur.y - SHADOW_MARGIN,
                            ur.w + SHADOW_MARGIN * 2, ur.h + SHADOW_MARGIN * 2);
        }
        return;
    }

    if (ev.special == KeySpecial::F2) {
        toggle_theme();
        return;
    }
    if (ev.special == KeySpecial::F1) {
        invalidate_rect(0, 0, Framebuffer::width(), Framebuffer::height());
        return;
    }
    if (ev.alt && ev.ch == ' ') {
        spotlight_open_ = !spotlight_open_;
        sysmenu_open_ = false;
        Rect sr = spotlight_rect();
        invalidate_rect(sr.x - SHADOW_MARGIN, sr.y - SHADOW_MARGIN,
                        sr.w + SHADOW_MARGIN * 2, sr.h + SHADOW_MARGIN * 2);
        return;
    }
    if (ev.special == KeySpecial::ESCAPE) {
        if (spotlight_open_) {
            spotlight_open_ = false;
            Rect sr = spotlight_rect();
            invalidate_rect(sr.x - SHADOW_MARGIN, sr.y - SHADOW_MARGIN,
                            sr.w + SHADOW_MARGIN * 2, sr.h + SHADOW_MARGIN * 2);
        }
        if (sysmenu_open_) {
            sysmenu_open_ = false;
            Rect mr = sysmenu_rect();
            invalidate_rect(mr.x - SHADOW_MARGIN, mr.y - SHADOW_MARGIN,
                            mr.w + SHADOW_MARGIN * 2, mr.h + SHADOW_MARGIN * 2);
        }
    }
}

bool Compositor::handle_spotlight_click(int mx, int my) {
    if (!spotlight_open_) {
        return false;
    }
    Rect sr = spotlight_rect();
    if (!pt_in_rect(mx, my, sr.x, sr.y, sr.w, sr.h)) {
        spotlight_open_ = false;
        invalidate_rect(sr.x - SHADOW_MARGIN, sr.y - SHADOW_MARGIN,
                        sr.w + SHADOW_MARGIN * 2, sr.h + SHADOW_MARGIN * 2);
        return true;
    }
    // Quick action pills inside Spotlight
    int py = sr.y + 72;
    if (pt_in_rect(mx, my, sr.x + 16, py, 148, 28)) {
        spotlight_open_ = false;
        int sec = static_cast<int>(AppId::SEC);
        windows_[sec].open = true;
        windows_[sec].minimized = false;
        bring_to_front(sec);
        invalidate_all();
    } else if (pt_in_rect(mx, my, sr.x + 174, py, 148, 28)) {
        spotlight_open_ = false;
        toggle_theme();
    } else if (pt_in_rect(mx, my, sr.x + 332, py, 148, 28)) {
        spotlight_open_ = false;
        int ai = static_cast<int>(AppId::AI);
        windows_[ai].open = true;
        windows_[ai].minimized = false;
        bring_to_front(ai);
        invalidate_all();
    }
    return true;
}

bool Compositor::handle_sysmenu_click(int mx, int my) {
    if (!sysmenu_open_) {
        return false;
    }
    Rect mr = sysmenu_rect();
    if (!pt_in_rect(mx, my, mr.x, mr.y, mr.w, mr.h)) {
        sysmenu_open_ = false;
        invalidate_rect(mr.x - SHADOW_MARGIN, mr.y - SHADOW_MARGIN,
                        mr.w + SHADOW_MARGIN * 2, mr.h + SHADOW_MARGIN * 2);
        return false; // Allow click-through to desktop/topbar/dock
    }

    int item = (my - (mr.y + 8)) / 28;
    sysmenu_open_ = false;
    if (item == 0) {
        int st = static_cast<int>(AppId::SETTINGS);
        windows_[st].open = true;
        windows_[st].minimized = false;
        bring_to_front(st);
        invalidate_all();
    } else if (item == 1) {
        toggle_theme();
    } else if (item == 2) {
        Keyboard::toggle_layout();
        invalidate_all();
    } else if (item == 3) {
        spotlight_open_ = true;
        invalidate_all();
    } else if (item == 4) {
        for (int i = 0; i < APP_COUNT; ++i) {
            windows_[i].open = true;
            windows_[i].minimized = false;
        }
        invalidate_all();
    } else {
        invalidate_rect(mr.x - SHADOW_MARGIN, mr.y - SHADOW_MARGIN,
                        mr.w + SHADOW_MARGIN * 2, mr.h + SHADOW_MARGIN * 2);
    }
    return true;
}

bool Compositor::handle_topbar_click(int mx, int my) {
    if (my >= TOPBAR_HEIGHT) {
        return false;
    }
    int sw = Framebuffer::width();

    if (pt_in_rect(mx, my, 8, 2, 34, 24)) {
        sysmenu_open_ = !sysmenu_open_;
        Rect mr = sysmenu_rect();
        invalidate_rect(mr.x - SHADOW_MARGIN, mr.y - SHADOW_MARGIN,
                        mr.w + SHADOW_MARGIN * 2, mr.h + SHADOW_MARGIN * 2);
        return true;
    }

    // Right status widgets (right-to-left geometry matching draw_topbar)
    int rx = sw - 88;
    rx -= 8;

    // Theme badge [Light]/[Dark] (64px)
    rx -= 64;
    if (pt_in_rect(mx, my, rx, 2, 64, 24)) {
        toggle_theme();
        return true;
    }
    rx -= 8;

    // [AI] button (36px)
    rx -= 36;
    if (pt_in_rect(mx, my, rx, 2, 36, 24)) {
        spotlight_open_ = !spotlight_open_;
        Rect sr = spotlight_rect();
        invalidate_rect(sr.x - SHADOW_MARGIN, sr.y - SHADOW_MARGIN,
                        sr.w + SHADOW_MARGIN * 2, sr.h + SHADOW_MARGIN * 2);
        return true;
    }
    rx -= 8;

    // [FW: OK] / [FW: OFF] kill-switch (86px)
    rx -= 86;
    if (pt_in_rect(mx, my, rx, 2, 86, 24)) {
        firewall_active_ = !firewall_active_;
        invalidate_all();
        return true;
    }

    return true;
}

bool Compositor::handle_dock_click(int mx, int my) {
    Rect dr = dock_rect();
    if (!pt_in_rect(mx, my, dr.x, dr.y - 6, dr.w, dr.h + 6)) {
        return false;
    }

    constexpr int icon_size = 38;
    constexpr int icon_gap  = 12;
    constexpr int pad_x     = 16;

    for (int i = 0; i < APP_COUNT; ++i) {
        int ix = dr.x + pad_x + i * (icon_size + icon_gap);
        if (mx >= ix - 4 && mx < ix + icon_size + 4) {
            WindowState& win = windows_[i];
            if (!win.open) {
                win.open = true;
                win.minimized = false;
                bring_to_front(i);
            } else if (win.minimized) {
                win.minimized = false;
                bring_to_front(i);
            } else if (top_visible_app() == i) {
                win.minimized = true;
            } else {
                bring_to_front(i);
            }
            invalidate_all();
            return true;
        }
    }
    return true;
}

void Compositor::handle_window_body_click(int app_idx, const Rect& wr, int mx, int my) {
    int bx = wr.x + 16;
    int by = wr.y + TITLEBAR_H + 14;
    int bw = wr.w - 32;

    if (app_idx == static_cast<int>(AppId::CODE)) {
        // [ > Run ] button at top right of TT-Code
        if (pt_in_rect(mx, my, bx + bw - 96, by, 96, 26)) {
            code_ran_ = !code_ran_;
            invalidate_window_bounds(wr);
        }
    } else if (app_idx == static_cast<int>(AppId::FILES)) {
        // Sidebar navigation items (9 compact rows)
        if (mx >= bx && mx < bx + 118 && my >= by + 8 && my < by + 260) {
            int sec = (my - (by + 8)) / 28;
            if (sec >= 0 && sec < 9) {
                navigate_files_path(FILES_SIDEBAR_PATHS[sec], sec);
                invalidate_window_bounds(wr);
                return;
            }
        }

        int fx = bx + 130;
        int fw = bw - 130;

        // Top buttons: [ / ] root and [ + New ]
        if (pt_in_rect(mx, my, fx + fw - 132, by + 2, 42, 24)) {
            navigate_files_path("/", -1);
            invalidate_window_bounds(wr);
            return;
        }
        if (pt_in_rect(mx, my, fx + fw - 84, by + 2, 80, 24) && Vfs::is_unlocked()) {
            char fname[24];
            size_t p = append_str(fname, 0, sizeof(fname), "note_");
            p = append_uint(fname, p, sizeof(fname), files_new_counter_++);
            append_str(fname, p, sizeof(fname), ".txt");
            const char* body = "Encrypted TTFS note created at runtime.\nVerified via ChaCha20-Poly1305 AEAD.\n";
            size_t blen = 0;
            while (body[blen]) ++blen;
            Vfs::write_file(files_cur_inode_, fname, ttos::fs::VFS_TYPE_FILE,
                            ttos::fs::VFS_PERM_USER_READ | ttos::fs::VFS_PERM_USER_WRITE,
                            body, blen);
            refresh_files_listing();
            invalidate_window_bounds(wr);
            return;
        }

        // File/directory rows (5 visible rows starting at by + 40, height 26 each)
        if (mx >= fx && mx < fx + fw && my >= by + 40 && my < by + 170) {
            size_t row_idx = static_cast<size_t>((my - (by + 40)) / 26);
            if (row_idx < files_entry_count_) {
                const VfsDirEntry& ent = files_entries_[row_idx];
                if (ent.file_type == ttos::fs::VFS_TYPE_DIR) {
                    size_t cur_len = 0;
                    while (files_cur_path_[cur_len]) ++cur_len;
                    char next_path[64];
                    size_t p = append_str(next_path, 0, sizeof(next_path), files_cur_path_);
                    if (cur_len > 1) {
                        p = append_str(next_path, p, sizeof(next_path), "/");
                    }
                    append_str(next_path, p, sizeof(next_path), ent.name);
                    files_cur_inode_ = ent.inode_id;
                    append_str(files_cur_path_, 0, sizeof(files_cur_path_), next_path);
                    files_selected_idx_ = -1;
                    files_preview_[0] = '\0';
                    files_preview_verified_ = false;
                    refresh_files_listing();
                } else {
                    files_selected_idx_ = static_cast<int>(row_idx);
                    int64_t n = Vfs::read_file(ent.inode_id, files_preview_, sizeof(files_preview_) - 1);
                    if (n >= 0) {
                        files_preview_[n] = '\0';
                        files_preview_verified_ = true;
                    } else {
                        append_str(files_preview_, 0, sizeof(files_preview_), "Poly1305 authentication failed!");
                        files_preview_verified_ = false;
                    }
                }
                invalidate_window_bounds(wr);
            }
        }
    } else if (app_idx == static_cast<int>(AppId::SEC)) {
        // Firewall kill-switch toggle button
        if (pt_in_rect(mx, my, bx + bw - 140, by + 6, 132, 26)) {
            firewall_active_ = !firewall_active_;
            invalidate_all();
        }
    } else if (app_idx == static_cast<int>(AppId::SETTINGS)) {
        // Theme toggle button
        if (pt_in_rect(mx, my, bx + 16, by + 44, 210, 30)) {
            toggle_theme();
        }
        // Lock TTFS Volume button (Normal Mode only)
        else if (!stealth_mode_ && pt_in_rect(mx, my, bx + 240, by + 44, 210, 30)) {
            Vfs::lock();
            unlock_modal_open_ = true;
            unlock_error_ = false;
            unlock_pw_len_ = 0;
            unlock_pw_buf_[0] = '\0';
            invalidate_all();
        }
        // Keyboard layout button
        else if (pt_in_rect(mx, my, bx + 16, by + 88, 210, 30)) {
            Keyboard::toggle_layout();
            invalidate_all();
        }
        // Firewall button
        else if (pt_in_rect(mx, my, bx + 16, by + 132, 210, 30)) {
            firewall_active_ = !firewall_active_;
            invalidate_all();
        }
    }
}

void Compositor::handle_window_click(int app_idx, int mx, int my) {
    WindowState& win = windows_[app_idx];
    Rect wr = effective_window_rect(win);

    // Check macOS traffic lights first (Red, Yellow, Green)
    if (pt_in_circle(mx, my, wr.x + 20, wr.y + 18, 8)) {
        win.open = false;
        win.minimized = false;
        win.maximized = false;
        invalidate_all();
        return;
    }
    if (pt_in_circle(mx, my, wr.x + 40, wr.y + 18, 8)) {
        win.minimized = true;
        invalidate_all();
        return;
    }
    if (pt_in_circle(mx, my, wr.x + 60, wr.y + 18, 8)) {
        if (!win.maximized) {
            win.saved_x = win.x;
            win.saved_y = win.y;
            win.saved_w = win.w;
            win.saved_h = win.h;
            win.maximized = true;
        } else {
            win.maximized = false;
            win.x = win.saved_x;
            win.y = win.saved_y;
            win.w = win.saved_w;
            win.h = win.saved_h;
        }
        bring_to_front(app_idx);
        invalidate_all();
        return;
    }

    bool was_top = (top_visible_app() == app_idx);
    bring_to_front(app_idx);
    if (!was_top) {
        invalidate_window_bounds(wr);
        invalidate_rect(0, 0, Framebuffer::width(), TOPBAR_HEIGHT);
    }

    if (my < wr.y + TITLEBAR_H) {
        if (!win.maximized) {
            dragging_app_ = app_idx;
            drag_off_x_ = mx - win.x;
            drag_off_y_ = my - win.y;
        }
    } else {
        handle_window_body_click(app_idx, wr, mx, my);
    }
}

void Compositor::update_dock_hover(int mx, int my) {
    Rect dr = dock_rect();
    int new_hover = -1;

    if (pt_in_rect(mx, my, dr.x, dr.y - 6, dr.w, dr.h + 6)) {
        constexpr int icon_size = 38;
        constexpr int icon_gap  = 12;
        constexpr int pad_x     = 16;
        for (int i = 0; i < APP_COUNT; ++i) {
            int ix = dr.x + pad_x + i * (icon_size + icon_gap);
            if (mx >= ix - 4 && mx < ix + icon_size + 4) {
                new_hover = i;
                break;
            }
        }
    }

    if (new_hover != hovered_dock_idx_) {
        hovered_dock_idx_ = new_hover;
        invalidate_dock();
    }
}

void Compositor::handle_mouse(int mx, int my, uint8_t btns) {
    bool left_down = (btns & 0x01U) != 0;
    bool prev_left = (prev_buttons_ & 0x01U) != 0;
    bool left_pressed = left_down && !prev_left;

    update_dock_hover(mx, my);

    if (dragging_app_ >= 0) {
        if (left_down) {
            WindowState& win = windows_[dragging_app_];
            Rect old_r = effective_window_rect(win);
            int nx = mx - drag_off_x_;
            int ny = my - drag_off_y_;
            int sw = Framebuffer::width();
            int sh = Framebuffer::height();
            nx = clamp_i(nx, 60 - win.w, sw - 60);
            ny = clamp_i(ny, TOPBAR_HEIGHT + 1, sh - 44);
            if (nx != win.x || ny != win.y) {
                win.x = nx;
                win.y = ny;
                invalidate_window_bounds(old_r);
                invalidate_window_bounds(effective_window_rect(win));
            }
        } else {
            dragging_app_ = -1;
        }
    }

    if (left_pressed) {
        if (unlock_modal_open_) {
            handle_unlock_click(mx, my);
            prev_buttons_ = btns;
            return;
        }
        if (handle_spotlight_click(mx, my)) {
            prev_buttons_ = btns;
            return;
        }
        if (sysmenu_open_ && handle_sysmenu_click(mx, my)) {
            prev_buttons_ = btns;
            return;
        }
        if (handle_topbar_click(mx, my)) {
            prev_buttons_ = btns;
            return;
        }
        if (handle_dock_click(mx, my)) {
            prev_buttons_ = btns;
            return;
        }

        // Hit-test windows top-to-bottom in Z-order
        for (int i = APP_COUNT - 1; i >= 0; --i) {
            int idx = z_order_[i];
            const WindowState& win = windows_[idx];
            if (!win.open || win.minimized) {
                continue;
            }
            Rect wr = effective_window_rect(win);
            if (pt_in_rect(mx, my, wr.x, wr.y, wr.w, wr.h)) {
                handle_window_click(idx, mx, my);
                break;
            }
        }
    }

    prev_buttons_ = btns;
}

void Compositor::draw_desktop_background(const ThemePalette& theme) {
    Framebuffer::draw_gradient_v(0, 0, Framebuffer::width(), Framebuffer::height(),
                                 theme.bg_grad_top, theme.bg_grad_bottom);
}

void Compositor::draw_window_content(const WindowState& win, const Rect& wr, const ThemePalette& theme) {
    int bx = wr.x + 16;
    int by = wr.y + TITLEBAR_H + 14;
    int bw = wr.w - 32;
    int bh = wr.h - TITLEBAR_H - 28;

    switch (win.id) {
        case AppId::TERM: {
            uint32_t term_bg = (theme_mode_ == ThemeMode::DARK) ? 0xFF13161E : 0xFF1A1E29;
            Framebuffer::draw_rounded_rect(bx, by, bw, bh, 8, term_bg);
            Framebuffer::draw_rounded_rect_outline(bx, by, bw, bh, 8, 1, theme.surface_border);

            Font::draw_string(bx + 14, by + 14, "TTOS Shell v0.3 (Phase 3 Compositor)", 0xFF34D058, 1, true);
            Font::draw_string(bx + 14, by + 38, "ttos@ring0:~$ uname -a", 0xFF8B949E, 1, false);
            Font::draw_string(bx + 14, by + 58, "TTOS 1.0 x86_64 Long Mode | Heap OK | 60 FPS", 0xFFF5F5F7, 1, false);
            Font::draw_string(bx + 14, by + 84, "ttos@ring0:~$ layout --current", 0xFF8B949E, 1, false);

            char lbuf[48];
            size_t p = append_str(lbuf, 0, sizeof(lbuf), "Active keyboard: ");
            append_str(lbuf, p, sizeof(lbuf), Keyboard::layout_name());
            Font::draw_string(bx + 14, by + 104, lbuf, 0xFF79C0FF, 1, false);

            // Live interactive input line
            Font::draw_string(bx + 14, by + 136, "ttos@ring0:~$ ", 0xFF34D058, 1, true);
            const char* typed = Keyboard::typed_text();
            size_t tlen = Keyboard::typed_length();
            constexpr size_t MAX_TERM_CHARS = 36;
            const char* vis = (tlen > MAX_TERM_CHARS) ? (typed + tlen - MAX_TERM_CHARS) : typed;
            char in_buf[MAX_TERM_CHARS + 2];
            size_t ilen = append_str(in_buf, 0, sizeof(in_buf), vis);
            if (blink_on_ && top_visible_app() == static_cast<int>(AppId::TERM)) {
                in_buf[ilen] = '_';
                in_buf[ilen + 1] = '\0';
            }
            Font::draw_string(bx + 126, by + 136, in_buf, 0xFFFFFFFFU, 1, false);
            Font::draw_string(bx + 14, by + bh - 28, "Tip: [F1] Layout | [F2] Theme | [Alt+Space] AI", 0xFF8B949E, 1, false);
            break;
        }
        case AppId::CODE: {
            draw_pill(bx, by, 138, 26, 6, theme.surface_subtle, theme.surface_border, theme.text_primary, "scanner.py", true);
            draw_pill(bx + bw - 96, by, 96, 26, 6, theme.accent, 0, 0xFFFFFFFFU, code_ran_ ? "[>] Re-Run" : "[>] Run", true);

            int ed_y = by + 36;
            int ed_h = bh - 110;
            Framebuffer::draw_rounded_rect(bx, ed_y, bw, ed_h, 8, theme.surface_subtle);
            Framebuffer::draw_rounded_rect_outline(bx, ed_y, bw, ed_h, 8, 1, theme.surface_border);

            const char* lines[6] = {
                "1 | import tt_ui, tt_net",
                "2 |",
                "3 | win = tt_ui.Window(\"Port Check\", 400, 280)",
                "4 | for port in [22, 80, 443]:",
                "5 |     status = tt_net.probe(\"10.0.2.2\", port)",
                "6 | win.run()",
            };
            for (int i = 0; i < 6; ++i) {
                uint32_t col = (i == 0 || i == 3) ? theme.accent : theme.text_primary;
                Font::draw_string(bx + 12, ed_y + 14 + i * 24, lines[i], col, 1, i == 0);
            }

            int out_y = ed_y + ed_h + 10;
            Framebuffer::draw_rounded_rect(bx, out_y, bw, 64, 6, (theme_mode_ == ThemeMode::DARK) ? 0xFF13161E : 0xFF1D222B);
            Font::draw_string(bx + 12, out_y + 10,
                              code_ran_ ? "[RUN] python3 scanner.py -> 10.0.2.2:80 OPEN" : "[IDLE] Click [>] Run to execute scanner.py",
                              code_ran_ ? COLOR_STATUS_OK : 0xFF8B949E, 1, code_ran_);
            Font::draw_string(bx + 12, out_y + 34,
                              code_ran_ ? "      Port 22 CLOSED | Port 443 CLOSED (2 ms)" : "      Runtime: MicroPython Sandbox Ready",
                              0xFFD0D7DE, 1, false);
            break;
        }
        case AppId::FILES: {
            // Left Sidebar (9 VFS directories)
            Framebuffer::draw_rounded_rect(bx, by, 118, bh, 8, theme.surface_subtle);
            Framebuffer::draw_rounded_rect_outline(bx, by, 118, bh, 8, 1, theme.surface_border);
            for (int i = 0; i < 9; ++i) {
                bool sel = (i == files_section_);
                if (sel) {
                    Framebuffer::draw_rounded_rect(bx + 6, by + 8 + i * 28, 106, 24, 5, theme.accent);
                }
                Font::draw_string(bx + 14, by + 12 + i * 28, FILES_SIDEBAR_LABELS[i],
                                  sel ? 0xFFFFFFFFU : theme.text_primary, 1, sel);
            }

            int fx = bx + 130;
            int fw = bw - 130;

            // Top action bar: current path + [ / ] + [ + New ]
            char path_lbl[34];
            size_t pp = append_str(path_lbl, 0, sizeof(path_lbl), "Path: ");
            append_str(path_lbl, pp, sizeof(path_lbl), files_cur_path_);
            Font::draw_string(fx, by + 6, path_lbl, theme.accent, 1, true);
            draw_pill(fx + fw - 132, by + 2, 42, 24, 5, theme.surface_subtle, theme.surface_border, theme.text_primary, "/", true);
            draw_pill(fx + fw - 84,  by + 2, 80, 24, 5, theme.accent, 0, 0xFFFFFFFFU, "+ New", true);

            // Directory entries box (5 visible rows)
            Framebuffer::draw_rounded_rect(fx, by + 34, fw, 142, 8, theme.surface_subtle);
            Framebuffer::draw_rounded_rect_outline(fx, by + 34, fw, 142, 8, 1, theme.surface_border);

            if (!Vfs::is_unlocked()) {
                Font::draw_string(fx + 14, by + 56, "TTFS Volume is locked. Unlock to browse.", COLOR_STATUS_WARN, 1, true);
            } else if (files_entry_count_ == 0) {
                Font::draw_string(fx + 14, by + 56, "(Empty directory)", theme.text_secondary, 1, false);
            } else {
                size_t show_count = (files_entry_count_ > 5) ? 5 : files_entry_count_;
                for (size_t i = 0; i < show_count; ++i) {
                    const VfsDirEntry& ent = files_entries_[i];
                    int ry = by + 40 + static_cast<int>(i) * 26;
                    bool sel = (static_cast<int>(i) == files_selected_idx_);
                    if (sel) {
                        Framebuffer::draw_rounded_rect(fx + 6, ry, fw - 12, 24, 5, with_alpha(theme.accent, 34));
                    }

                    const char* tag = "[FILE]";
                    uint32_t tag_col = theme.accent;
                    if (ent.file_type == ttos::fs::VFS_TYPE_DIR) {
                        tag = "[DIR ]";
                        tag_col = COLOR_INDIGO_ACCENT;
                    } else if (ent.file_type == ttos::fs::VFS_TYPE_APP) {
                        tag = "[APP ]";
                        tag_col = COLOR_STATUS_OK;
                    } else if (ent.permissions & ttos::fs::VFS_PERM_VAULT_ENC) {
                        tag = "[VAUL]";
                        tag_col = COLOR_STATUS_STEALTH;
                    }

                    Font::draw_string(fx + 12, ry + 4, tag, tag_col, 1, true);
                    Font::draw_string(fx + 68, ry + 4, ent.name, theme.text_primary, 1, sel);

                    if (ent.file_type != ttos::fs::VFS_TYPE_DIR) {
                        char sz_buf[16];
                        size_t sp = append_uint(sz_buf, 0, sizeof(sz_buf), ent.size_bytes);
                        append_str(sz_buf, sp, sizeof(sz_buf), " B");
                        int sw_px = Font::measure_string(sz_buf, 1, false);
                        Font::draw_string(fx + fw - 14 - sw_px, ry + 4, sz_buf, theme.text_secondary, 1, false);
                    }
                }
            }

            // Bottom Decrypted File Preview & TTFS Stats Pane
            int py = by + 184;
            int ph = bh - 184;
            Framebuffer::draw_rounded_rect(fx, py, fw, ph, 8, theme.surface_subtle);
            Framebuffer::draw_rounded_rect_outline(fx, py, fw, ph, 8, 1, theme.surface_border);

            Font::draw_string(fx + 12, py + 10, "Decrypted Preview", theme.text_primary, 1, true);
            if (files_preview_verified_) {
                draw_pill(fx + fw - 142, py + 6, 132, 22, 5, with_alpha(COLOR_STATUS_OK, 34),
                          with_alpha(COLOR_STATUS_OK, 110), 0xFF147A2E, "Poly1305: OK", true);
            }

            // Render up to 3 lines of decrypted content
            int line_y = py + 34;
            size_t pos = 0;
            for (int line = 0; line < 3 && files_preview_[pos] != '\0'; ++line) {
                char lbuf[46];
                size_t c = 0;
                while (files_preview_[pos] != '\0' && files_preview_[pos] != '\n' && c < 44) {
                    lbuf[c++] = files_preview_[pos++];
                }
                lbuf[c] = '\0';
                if (files_preview_[pos] == '\n') {
                    ++pos;
                }
                Font::draw_string(fx + 12, line_y + line * 20, lbuf, theme.text_secondary, 1, false);
            }

            TtfsStats st = Vfs::stats();
            char sbuf[56];
            size_t sp = append_str(sbuf, 0, sizeof(sbuf),
                                   stealth_mode_ ? "RAM-Disk Blks: " : "TTFS Blks: ");
            sp = append_uint(sbuf, sp, sizeof(sbuf), st.used_blocks);
            sp = append_str(sbuf, sp, sizeof(sbuf), "/");
            sp = append_uint(sbuf, sp, sizeof(sbuf), st.total_blocks);
            sp = append_str(sbuf, sp, sizeof(sbuf), " | AEAD Reads: ");
            append_uint(sbuf, sp, sizeof(sbuf), st.verified_reads);
            Font::draw_string(fx + 12, py + ph - 20, sbuf,
                              stealth_mode_ ? COLOR_STATUS_STEALTH : theme.accent, 1, false);
            break;
        }
        case AppId::SEC: {
            Font::draw_string(bx, by + 10, "TT-Sec Security & Firewall Center", theme.text_primary, 1, true);
            draw_pill(bx + bw - 140, by + 6, 132, 26, 6,
                      firewall_active_ ? COLOR_STATUS_OK : 0xFFFF3B30, 0, 0xFFFFFFFFU,
                      firewall_active_ ? "Kill-Switch: OK" : "NET BLOCKED", true);

            Framebuffer::draw_rounded_rect(bx, by + 44, bw, bh - 44, 8, theme.surface_subtle);
            Framebuffer::draw_rounded_rect_outline(bx, by + 44, bw, bh - 44, 8, 1, theme.surface_border);
            Font::draw_string(bx + 14, by + 58, "ACTIVE SANDBOX & FIREWALL RULES", theme.accent, 1, true);
            Font::draw_string(bx + 14, by + 88,  "1. 10.0.2.2:80      TCP   Allowed (HTTP)", theme.text_primary, 1, false);
            Font::draw_string(bx + 14, by + 114, "2. 127.0.0.1:11434  Bridge Ollama Host-AI", theme.text_primary, 1, false);
            Font::draw_string(bx + 14, by + 140, "3. COM1 (0x3F8)     UART  Debug Active", theme.text_primary, 1, false);
            Font::draw_string(bx + 14, by + 174, "Crypto Engine: ChaCha20-Poly1305 | NX-Bit ON", theme.text_secondary, 1, false);
            break;
        }
        case AppId::AI: {
            Font::draw_string(bx, by + 6, "TT-AI Hybrid Assistant", theme.text_primary, 1, true);
            draw_pill(bx + bw - 148, by + 2, 148, 24, 6, with_alpha(COLOR_INDIGO_ACCENT, 30), with_alpha(COLOR_INDIGO_ACCENT, 110), COLOR_INDIGO_ACCENT, "Mode: RAM / Bridge", true);

            Framebuffer::draw_rounded_rect(bx, by + 38, bw, bh - 38, 8, theme.surface_subtle);
            Framebuffer::draw_rounded_rect_outline(bx, by + 38, bw, bh - 38, 8, 1, theme.surface_border);
            Font::draw_string(bx + 14, by + 54, "TT-AI:", theme.accent, 1, true);
            Font::draw_string(bx + 14, by + 76, "Welcome to TTOS 1.0 Phase 3 Compositor!", theme.text_primary, 1, false);
            Font::draw_string(bx + 14, by + 100, "Press [Alt + Space] anytime for Spotlight.", theme.text_primary, 1, false);
            Font::draw_string(bx + 14, by + 132, "Capabilities ready:", theme.text_secondary, 1, false);
            Font::draw_string(bx + 14, by + 154, "- Offline RAM Mini-LLM (Stealth safe)", theme.text_primary, 1, false);
            Font::draw_string(bx + 14, by + 176, "- Host Bridge (Ollama / API)", theme.text_primary, 1, false);
            break;
        }
        case AppId::MONITOR: {
            uint64_t pmm_used_mib = Pmm::used_bytes() / (1024ULL * 1024ULL);
            uint64_t pmm_tot_mib  = Pmm::total_bytes() / (1024ULL * 1024ULL);
            uint64_t heap_used_kb = Heap::used_bytes() / 1024ULL;
            uint64_t heap_tot_kb  = Heap::total_bytes() / 1024ULL;

            Framebuffer::draw_rounded_rect(bx, by, bw, bh, 8, theme.surface_subtle);
            Framebuffer::draw_rounded_rect_outline(bx, by, bw, bh, 8, 1, theme.surface_border);
            Font::draw_string(bx + 14, by + 14, "SYSTEM RESOURCE TELEMETRY", theme.accent, 1, true);

            char buf[48];
            size_t p = append_str(buf, 0, sizeof(buf), "Physical RAM (PMM): ");
            p = append_uint(buf, p, sizeof(buf), pmm_used_mib);
            p = append_str(buf, p, sizeof(buf), " / ");
            p = append_uint(buf, p, sizeof(buf), pmm_tot_mib);
            append_str(buf, p, sizeof(buf), " MiB");
            Font::draw_string(bx + 14, by + 44, buf, theme.text_primary, 1, false);
            draw_progress_bar(bx + 14, by + 66, bw - 28, 12, Pmm::used_bytes(), Pmm::total_bytes(), theme.accent, theme);

            p = append_str(buf, 0, sizeof(buf), "Kernel Heap: ");
            p = append_uint(buf, p, sizeof(buf), heap_used_kb);
            p = append_str(buf, p, sizeof(buf), " / ");
            p = append_uint(buf, p, sizeof(buf), heap_tot_kb);
            append_str(buf, p, sizeof(buf), " KiB");
            Font::draw_string(bx + 14, by + 94, buf, theme.text_primary, 1, false);
            draw_progress_bar(bx + 14, by + 116, bw - 28, 12, Heap::used_bytes(), Heap::total_bytes(), COLOR_STATUS_OK, theme);

            p = append_str(buf, 0, sizeof(buf), "Secure Zeroed Pages: ");
            append_uint(buf, p, sizeof(buf), Pmm::zeroed_pages_count());
            Font::draw_string(bx + 14, by + 146, buf, theme.text_primary, 1, false);

            format_mm_ss(buf, sizeof(buf), Timer::uptime_seconds(), "System Uptime: ");
            Font::draw_string(bx + 14, by + 172, buf, theme.text_primary, 1, false);

            Font::draw_string(bx + 14, by + 198,
                              Vmm::nx_enabled() ? "Paging: 4-Level PML4 + NX Enabled" : "Paging: 4-Level PML4",
                              theme.text_secondary, 1, false);
            break;
        }
        case AppId::SETTINGS: {
            Font::draw_string(bx, by + 10, "TTOS 1.0 System Preferences", theme.text_primary, 1, true);
            draw_pill(bx + 16, by + 44, 210, 30, 6, theme.accent, 0, 0xFFFFFFFFU,
                      theme_mode_ == ThemeMode::DARK ? "Theme: Clean Dark (Click)" : "Theme: Clean Light (Click)", true);

            if (!stealth_mode_) {
                draw_pill(bx + 240, by + 44, 210, 30, 6, 0xFFFF3B30, 0, 0xFFFFFFFFU, "Lock TTFS Volume", true);
            } else {
                draw_pill(bx + 240, by + 44, 210, 30, 6, with_alpha(COLOR_STATUS_STEALTH, 36),
                          with_alpha(COLOR_STATUS_STEALTH, 120), COLOR_STATUS_STEALTH, "ATA Write-Block: ON", true);
            }

            char kbuf[32];
            size_t p = append_str(kbuf, 0, sizeof(kbuf), "Keyboard: ");
            append_str(kbuf, p, sizeof(kbuf), Keyboard::layout_name());
            draw_pill(bx + 16, by + 88, 210, 30, 6, theme.surface_subtle, theme.surface_border, theme.text_primary, kbuf, true);

            draw_pill(bx + 16, by + 132, 210, 30, 6,
                      firewall_active_ ? COLOR_STATUS_OK : 0xFFFF3B30, 0, 0xFFFFFFFFU,
                      firewall_active_ ? "Firewall: Active" : "Firewall: Blocked", true);

            TtfsStats st = Vfs::stats();
            char fsbuf[56];
            p = append_str(fsbuf, 0, sizeof(fsbuf), "TTFS AEAD: ");
            p = append_uint(fsbuf, p, sizeof(fsbuf), st.verified_reads);
            p = append_str(fsbuf, p, sizeof(fsbuf), " reads / ");
            p = append_uint(fsbuf, p, sizeof(fsbuf), st.encrypted_writes);
            append_str(fsbuf, p, sizeof(fsbuf), " writes");
            Font::draw_string(bx + 16, by + 184,
                              stealth_mode_ ? "Boot Mode: Stealth RAM-Only (Ephemeral Key)" : "Boot Mode: Persistent TTFS (ChaCha20-Poly1305)",
                              stealth_mode_ ? COLOR_STATUS_STEALTH : theme.text_secondary, 1, true);
            Font::draw_string(bx + 16, by + 208, fsbuf, theme.text_primary, 1, false);
            break;
        }
        default:
            break;
    }
}

void Compositor::draw_window(const WindowState& win, const ThemePalette& theme, bool is_focused) {
    Rect wr = effective_window_rect(win);
    int radius = win.maximized ? 0 : 10;

    if (!win.maximized) {
        Framebuffer::draw_shadow(wr.x, wr.y, wr.w, wr.h, radius, 20, is_focused ? 72 : 42);
    }

    Framebuffer::draw_rounded_rect(wr.x, wr.y, wr.w, wr.h, radius, theme.win_bg);
    Framebuffer::draw_rounded_rect_outline(wr.x, wr.y, wr.w, wr.h, radius, 1,
                                           is_focused ? theme.win_border : with_alpha(theme.win_border, 170));

    // Titlebar
    uint32_t tb_col = is_focused ? theme.surface_subtle : theme.win_bg;
    Framebuffer::draw_rounded_rect(wr.x + 1, wr.y + 1, wr.w - 2, TITLEBAR_H - 1, radius > 1 ? radius - 1 : 0, tb_col);
    Framebuffer::draw_rect(wr.x + 1, wr.y + TITLEBAR_H - 6, wr.w - 2, 6, tb_col);
    Framebuffer::draw_rect(wr.x + 1, wr.y + TITLEBAR_H, wr.w - 2, 1, theme.surface_border);

    // 3 macOS traffic-light buttons
    Framebuffer::draw_circle(wr.x + 20, wr.y + 18, 6, COLOR_TRAFFIC_CLOSE);
    Framebuffer::draw_circle(wr.x + 40, wr.y + 18, 6, COLOR_TRAFFIC_MIN);
    Framebuffer::draw_circle(wr.x + 60, wr.y + 18, 6, COLOR_TRAFFIC_MAX);

    int tw = Font::measure_string(win.title, 1, is_focused);
    int tx = wr.x + (wr.w - tw) / 2;
    if (tx < wr.x + 80) tx = wr.x + 80;
    Font::draw_string(tx, wr.y + 11, win.title, is_focused ? theme.text_primary : theme.text_secondary, 1, is_focused);

    draw_window_content(win, wr, theme);
}

void Compositor::draw_dock(const ThemePalette& theme) {
    Rect dr = dock_rect();
    constexpr int icon_size = 38;
    constexpr int icon_gap  = 12;
    constexpr int pad_x     = 16;

    Framebuffer::draw_shadow(dr.x, dr.y, dr.w, dr.h, 14, 16, 52);
    Framebuffer::draw_rounded_rect(dr.x, dr.y, dr.w, dr.h, 14, theme.bar_bg);
    Framebuffer::draw_rounded_rect_outline(dr.x, dr.y, dr.w, dr.h, 14, 1, with_alpha(theme.win_border, 220));

    for (int i = 0; i < APP_COUNT; ++i) {
        const WindowState& win = windows_[i];
        bool hovered = (i == hovered_dock_idx_);
        int ix = dr.x + pad_x + i * (icon_size + icon_gap);
        int iy = dr.y + 7 - (hovered ? 4 : 0);

        Framebuffer::draw_rounded_rect(ix, iy, icon_size, icon_size, 9, win.dock_color);
        Framebuffer::draw_rounded_rect_outline(ix, iy, icon_size, icon_size, 9, 1,
                                               with_alpha(0xFFFFFFFFU, hovered ? 160 : 55));

        int gw = Font::measure_string(win.dock_glyph, 1, true);
        int gx = ix + (icon_size - gw) / 2;
        int gy = iy + (icon_size - Font::line_height(1)) / 2 + 1;
        Font::draw_string(gx, gy, win.dock_glyph, 0xFFFFFFFFU, 1, true);

        if (win.open) {
            Framebuffer::draw_circle(ix + icon_size / 2, dr.y + dr.h - 5, 2,
                                   win.minimized ? theme.text_secondary : theme.text_primary);
        }

        if (hovered) {
            int tip_w = Font::measure_string(win.title, 1, true) + 18;
            int tip_x = ix + icon_size / 2 - tip_w / 2;
            int tip_y = dr.y - 30;
            draw_pill(tip_x, tip_y, tip_w, 22, 6, theme.win_bg, theme.win_border, theme.text_primary, win.title, true);
        }
    }
}

void Compositor::draw_topbar(const ThemePalette& theme) {
    int sw = Framebuffer::width();
    Framebuffer::draw_rect(0, 0, sw, TOPBAR_HEIGHT, theme.bar_bg);
    Framebuffer::draw_rect(0, TOPBAR_HEIGHT, sw, 1, with_alpha(theme.win_border, 200));

    // Left: [TT] System menu button + Focused App Name + Menus
    draw_pill(10, 4, 28, 20, 5, sysmenu_open_ ? COLOR_INDIGO_ACCENT : theme.accent, 0, 0xFFFFFFFFU, "TT", true);

    int top_app = top_visible_app();
    const char* app_name = (top_app >= 0) ? windows_[top_app].title : "TTOS Desktop";
    Font::draw_string(46, 7, app_name, theme.text_primary, 1, true);

    int name_end = 46 + Font::measure_string(app_name, 1, true) + 20;
    if (sw >= 780 && name_end < sw - 460) {
        Font::draw_string(name_end, 7, "Datei   Bearbeiten   Ansicht   Fenster", theme.text_secondary, 1, false);
    }

    // Right status widgets (right-to-left)
    int rx = sw - 88;
    char up_buf[16];
    format_mm_ss(up_buf, sizeof(up_buf), last_uptime_sec_, "UP ");
    Font::draw_string(sw - 80, 7, up_buf, theme.text_primary, 1, true);
    rx -= 8;

    rx -= 64;
    draw_pill(rx, 4, 64, 20, 5, with_alpha(theme.accent, 28), with_alpha(theme.accent, 110),
              theme.accent, (theme_mode_ == ThemeMode::DARK) ? "Dark" : "Light", true);
    rx -= 8;

    rx -= 36;
    draw_pill(rx, 4, 36, 20, 5, with_alpha(COLOR_INDIGO_ACCENT, spotlight_open_ ? 190 : 36),
              with_alpha(COLOR_INDIGO_ACCENT, 120),
              spotlight_open_ ? 0xFFFFFFFFU : COLOR_INDIGO_ACCENT, "AI", true);
    rx -= 8;

    rx -= 86;
    draw_pill(rx, 4, 86, 20, 5,
              with_alpha(firewall_active_ ? COLOR_STATUS_OK : 0xFFFF3B30, 34),
              with_alpha(firewall_active_ ? COLOR_STATUS_OK : 0xFFFF3B30, 120),
              firewall_active_ ? 0xFF147A2E : 0xFFFF3B30,
              firewall_active_ ? "FW: OK" : "FW: BLOCK", true);
    rx -= 8;

    if (stealth_mode_) {
        rx -= 168;
        draw_pill(rx, 4, 168, 20, 5, with_alpha(COLOR_STATUS_STEALTH, 36), with_alpha(COLOR_STATUS_STEALTH, 120), COLOR_STATUS_STEALTH, "STEALTH: RAM-ONLY", true);
    } else {
        rx -= 160;
        draw_pill(rx, 4, 160, 20, 5, with_alpha(theme.accent, 28), with_alpha(theme.accent, 110), theme.accent, "TTFS: PERSISTENT", true);
    }
}

void Compositor::draw_sysmenu(const ThemePalette& theme) {
    if (!sysmenu_open_) {
        return;
    }
    Rect mr = sysmenu_rect();
    Framebuffer::draw_shadow(mr.x, mr.y, mr.w, mr.h, 8, 14, 60);
    Framebuffer::draw_rounded_rect(mr.x, mr.y, mr.w, mr.h, 8, theme.win_bg);
    Framebuffer::draw_rounded_rect_outline(mr.x, mr.y, mr.w, mr.h, 8, 1, theme.win_border);

    const char* items[5] = {
        "System Settings...",
        theme_mode_ == ThemeMode::DARK ? "Switch to Light Mode" : "Switch to Dark Mode",
        "Toggle Keyboard Layout",
        "TT-AI Spotlight (Alt+Space)",
        "Show All Core Windows",
    };
    for (int i = 0; i < 5; ++i) {
        Font::draw_string(mr.x + 14, mr.y + 12 + i * 28, items[i], theme.text_primary, 1, i == 0);
        if (i < 4) {
            Framebuffer::draw_rect(mr.x + 10, mr.y + 34 + i * 28, mr.w - 20, 1, theme.surface_border);
        }
    }
}

void Compositor::draw_spotlight(const ThemePalette& theme) {
    if (!spotlight_open_) {
        return;
    }
    Rect sr = spotlight_rect();
    Framebuffer::draw_shadow(sr.x, sr.y, sr.w, sr.h, 12, 22, 84);
    Framebuffer::draw_rounded_rect(sr.x, sr.y, sr.w, sr.h, 12, theme.win_bg);
    Framebuffer::draw_rounded_rect_outline(sr.x, sr.y, sr.w, sr.h, 12, 2, theme.accent);

    draw_pill(sr.x + 16, sr.y + 16, 40, 26, 6, COLOR_INDIGO_ACCENT, 0, 0xFFFFFFFFU, "AI", true);
    Font::draw_string(sr.x + 68, sr.y + 22, "TT-AI Spotlight: Ask or run command...", theme.text_secondary, 1, false);
    Framebuffer::draw_rect(sr.x + 14, sr.y + 54, sr.w - 28, 1, theme.surface_border);

    int py = sr.y + 72;
    draw_pill(sr.x + 16,  py, 148, 28, 6, theme.surface_subtle, theme.surface_border, theme.text_primary, "Open TT-Sec", true);
    draw_pill(sr.x + 174, py, 148, 28, 6, theme.surface_subtle, theme.surface_border, theme.text_primary, "Toggle Theme", true);
    draw_pill(sr.x + 332, py, 148, 28, 6, theme.accent, 0, 0xFFFFFFFFU, "Open TT-AI", true);
}

void Compositor::draw_unlock_modal(const ThemePalette& theme) {
    if (!unlock_modal_open_) {
        return;
    }
    Rect ur = unlock_modal_rect();
    Framebuffer::draw_shadow(ur.x, ur.y, ur.w, ur.h, 12, 26, 96);
    Framebuffer::draw_rounded_rect(ur.x, ur.y, ur.w, ur.h, 12, theme.win_bg);
    Framebuffer::draw_rounded_rect_outline(ur.x, ur.y, ur.w, ur.h, 12, 2, theme.accent);

    draw_pill(ur.x + 24, ur.y + 22, 56, 26, 6, theme.accent, 0, 0xFFFFFFFFU, "TTFS", true);
    Font::draw_string(ur.x + 92, ur.y + 27, "Unlock Encrypted TTFS Volume", theme.text_primary, 1, true);
    Font::draw_string(ur.x + 24, ur.y + 62, "Cipher: ChaCha20-Poly1305 AEAD (4-KiB Blocks)", theme.text_secondary, 1, false);

    // Masked passphrase input box
    int bx = ur.x + 24;
    int by = ur.y + 94;
    int bw = ur.w - 48;
    Framebuffer::draw_rounded_rect(bx, by, bw, 36, 8, theme.surface_subtle);
    Framebuffer::draw_rounded_rect_outline(bx, by, bw, 36, 8, 1, unlock_error_ ? 0xFFFF3B30 : theme.accent);

    char masked[36];
    for (size_t i = 0; i < unlock_pw_len_ && i < 32; ++i) {
        masked[i] = '*';
    }
    size_t pos = unlock_pw_len_ < 32 ? unlock_pw_len_ : 32;
    if (blink_on_) {
        masked[pos++] = '_';
    }
    masked[pos] = '\0';

    if (unlock_pw_len_ == 0 && !blink_on_) {
        Font::draw_string(bx + 12, by + 10, "Passphrase (default: 'ttos', press Enter)", theme.text_secondary, 1, false);
    } else {
        Font::draw_string(bx + 12, by + 10, masked, theme.text_primary, 1, true);
    }

    if (unlock_error_) {
        Font::draw_string(bx, ur.y + 142, "Poly1305 Auth-Tag mismatch! Invalid passphrase.", 0xFFFF3B30, 1, true);
    } else {
        Font::draw_string(bx, ur.y + 142, "Default passphrase: 'ttos' (or click Quick Unlock)", theme.text_secondary, 1, false);
    }

    int btn_y = ur.y + ur.h - 52;
    draw_pill(ur.x + 24,  btn_y, 194, 32, 8, theme.accent, 0, 0xFFFFFFFFU, "Unlock Volume", true);
    draw_pill(ur.x + 230, btn_y, 206, 32, 8, theme.surface_subtle, theme.surface_border, theme.text_primary, "Quick Unlock ('ttos')", true);
}

void Compositor::render() {
    if (!dirty_ || !Framebuffer::is_ready()) {
        return;
    }

    int rx = dirty_x0_;
    int ry = dirty_y0_;
    int rw = dirty_x1_ - dirty_x0_;
    int rh = dirty_y1_ - dirty_y0_;

    const ThemePalette& theme = palette_for(theme_mode_);
    int top_app = top_visible_app();

    Framebuffer::reset_clip_rect();
    Cursor::hide();

    Framebuffer::set_clip_rect(rx, ry, rw, rh);
    draw_desktop_background(theme);

    for (int i = 0; i < APP_COUNT; ++i) {
        int idx = z_order_[i];
        const WindowState& win = windows_[idx];
        if (!win.open || win.minimized) {
            continue;
        }
        Rect wr = effective_window_rect(win);
        if (!rects_intersect(rx, ry, rw, rh,
                             wr.x - SHADOW_MARGIN, wr.y - SHADOW_MARGIN,
                             wr.w + SHADOW_MARGIN * 2, wr.h + SHADOW_MARGIN * 2 + 8)) {
            continue;
        }
        draw_window(win, theme, idx == top_app);
    }

    Rect dr = dock_rect();
    if (rects_intersect(rx, ry, rw, rh, dr.x - SHADOW_MARGIN, dr.y - 36,
                        dr.w + SHADOW_MARGIN * 2, dr.h + 36 + SHADOW_MARGIN)) {
        draw_dock(theme);
    }
    if (ry <= TOPBAR_HEIGHT) {
        draw_topbar(theme);
    }
    if (sysmenu_open_) {
        draw_sysmenu(theme);
    }
    if (spotlight_open_) {
        draw_spotlight(theme);
    }
    if (unlock_modal_open_) {
        draw_unlock_modal(theme);
    }

    Framebuffer::reset_clip_rect();
    Cursor::show();

    Framebuffer::present_rect(rx, ry, rw, rh);
    Framebuffer::present_rect(Cursor::x(), Cursor::y(), Cursor::WIDTH, Cursor::HEIGHT);

    dirty_ = false;
}

void Compositor::tick_and_render() {
    handle_mouse(Cursor::x(), Cursor::y(), Cursor::buttons());

    if (!Timer::consume_frame_tick()) {
        return;
    }

    uint64_t up_sec = Timer::uptime_seconds();
    uint64_t blink_phase = Timer::uptime_ms() / 500ULL;

    if (up_sec != last_uptime_sec_) {
        last_uptime_sec_ = up_sec;
        invalidate_rect(Framebuffer::width() - 96, 0, 96, TOPBAR_HEIGHT);
        int mon_idx = static_cast<int>(AppId::MONITOR);
        if (windows_[mon_idx].open && !windows_[mon_idx].minimized) {
            invalidate_window_bounds(effective_window_rect(windows_[mon_idx]));
        }
    }

    if (blink_phase != last_blink_phase_) {
        last_blink_phase_ = blink_phase;
        blink_on_ = (blink_phase & 1ULL) == 0;
        if (unlock_modal_open_) {
            Rect ur = unlock_modal_rect();
            invalidate_rect(ur.x - SHADOW_MARGIN, ur.y - SHADOW_MARGIN,
                            ur.w + SHADOW_MARGIN * 2, ur.h + SHADOW_MARGIN * 2);
        }
        int term_idx = static_cast<int>(AppId::TERM);
        if (windows_[term_idx].open && !windows_[term_idx].minimized && top_visible_app() == term_idx) {
            invalidate_window_bounds(effective_window_rect(windows_[term_idx]));
        }
    }

    if (Keyboard::consume_text_dirty()) {
        int term_idx = static_cast<int>(AppId::TERM);
        if (windows_[term_idx].open && !windows_[term_idx].minimized) {
            invalidate_window_bounds(effective_window_rect(windows_[term_idx]));
        }
    }

    render();
}

} // namespace ttos::gui
