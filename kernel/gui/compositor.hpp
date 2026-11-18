#pragma once

#include <stdint.h>
#include "drivers/keyboard.hpp"
#include "fs/vfs.hpp"
#include "gui/theme.hpp"

namespace ttos::gui {

enum class AppId : int {
    TERM     = 0,
    CODE     = 1,
    FILES    = 2,
    SEC      = 3,
    AI       = 4,
    MONITOR  = 5,
    SETTINGS = 6,
    COUNT    = 7,
};

struct Rect {
    int x;
    int y;
    int w;
    int h;
};

struct WindowState {
    AppId       id;
    const char* title;
    const char* dock_glyph;
    uint32_t    dock_color;
    int         x;
    int         y;
    int         w;
    int         h;
    int         saved_x;
    int         saved_y;
    int         saved_w;
    int         saved_h;
    bool        open;
    bool        minimized;
    bool        maximized;
};

/**
 * @brief Double-buffered Dirty-Rectangle Desktop Compositor & Window Manager.
 */
class Compositor {
public:
    static constexpr int APP_COUNT     = static_cast<int>(AppId::COUNT);
    static constexpr int TOPBAR_HEIGHT = 28;
    static constexpr int DOCK_HEIGHT   = 56;
    static constexpr int DOCK_MARGIN   = 12;
    static constexpr int TITLEBAR_H    = 36;
    static constexpr int SHADOW_MARGIN = 26;

    static void init(bool stealth_mode, bool heap_ok);
    static void handle_key_event(const ttos::drivers::KeyEvent& ev);
    static void tick_and_render();

    static void toggle_theme();
    static void invalidate_rect(int x, int y, int w, int h);
    static void invalidate_all();

private:
    static void init_windows();
    static Rect effective_window_rect(const WindowState& win);
    static Rect dock_rect();
    static void bring_to_front(int app_idx);
    static int top_visible_app();

    static void handle_mouse(int mx, int my, uint8_t btns);
    static bool handle_unlock_click(int mx, int my);
    static void submit_unlock(const char* pw);
    static bool handle_spotlight_click(int mx, int my);
    static bool handle_sysmenu_click(int mx, int my);
    static bool handle_topbar_click(int mx, int my);
    static bool handle_dock_click(int mx, int my);
    static void handle_window_click(int app_idx, int mx, int my);
    static void handle_window_body_click(int app_idx, const Rect& wr, int mx, int my);

    static void navigate_files_path(const char* path, int sidebar_idx);
    static void refresh_files_listing();

    static void update_dock_hover(int mx, int my);
    static void invalidate_window_bounds(const Rect& r);
    static void invalidate_dock();

    static void render();
    static void draw_desktop_background(const ThemePalette& theme);
    static void draw_window(const WindowState& win, const ThemePalette& theme, bool is_focused);
    static void draw_window_content(const WindowState& win, const Rect& wr, const ThemePalette& theme);
    static void draw_dock(const ThemePalette& theme);
    static void draw_topbar(const ThemePalette& theme);
    static void draw_sysmenu(const ThemePalette& theme);
    static void draw_spotlight(const ThemePalette& theme);
    static void draw_unlock_modal(const ThemePalette& theme);

    static WindowState windows_[APP_COUNT];
    static int z_order_[APP_COUNT];

    static ThemeMode theme_mode_;
    static bool stealth_mode_;
    static bool heap_ok_;
    static bool firewall_active_;
    static bool code_ran_;
    static int  files_section_;

    static bool unlock_modal_open_;
    static bool unlock_error_;
    static char unlock_pw_buf_[33];
    static size_t unlock_pw_len_;

    static uint64_t files_cur_inode_;
    static char files_cur_path_[64];
    static ttos::fs::VfsDirEntry files_entries_[16];
    static size_t files_entry_count_;
    static int files_selected_idx_;
    static char files_preview_[256];
    static bool files_preview_verified_;
    static uint32_t files_new_counter_;

    static bool sysmenu_open_;
    static bool spotlight_open_;
    static int  hovered_dock_idx_;

    static int  dragging_app_;
    static int  drag_off_x_;
    static int  drag_off_y_;
    static uint8_t prev_buttons_;

    static uint64_t last_uptime_sec_;
    static uint64_t last_blink_phase_;
    static bool blink_on_;

    static bool dirty_;
    static int  dirty_x0_;
    static int  dirty_y0_;
    static int  dirty_x1_;
    static int  dirty_y1_;
};

} // namespace ttos::gui
