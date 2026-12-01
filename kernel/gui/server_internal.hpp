#pragma once

/*
 * TTOS 1.0 - Internal window server definitions
 *
 * INTERNAL HEADER: included ONLY by kernel/gui/{compositor,ui,wm}.cpp.
 */

#include <stddef.h>
#include <stdint.h>
#include "gui/theme.hpp"
#include "gui/ui.hpp"
#include "gui/wm.hpp"
#include "ttos/abi/win.h"

namespace ttos::gui::detail {

constexpr int    MIN_BUILTIN_CW   = 320;
constexpr int    MIN_BUILTIN_CH   = 200;
constexpr int    RESIZE_GRIP_SIZE = 12;
constexpr int    CASCADE_START_X  = 120;
constexpr int    CASCADE_START_Y  = 80;
constexpr int    CASCADE_STEP     = 28;
constexpr size_t MAX_TOASTS       = 4;
constexpr size_t MAX_PENDING_PROMPTS = 8;
constexpr size_t PROMPT_SLOTS     = 16;
constexpr uint64_t TOAST_DURATION_MS      = 3000ULL;
constexpr uint64_t UWIN_CLOSE_TIMEOUT_MS  = 5000ULL;
constexpr uint64_t APP_TICK_INTERVAL_MS   = 100ULL;

class ServerCanvas final : public ttos::ui::Canvas {
public:
    ServerCanvas(int origin_x, int origin_y, int content_w, int content_h,
                 const ttos::ui::Rect& screen_damage,
                 const ThemePalette& theme, bool dark);
    ~ServerCanvas() override;

    int  width() const override;
    int  height() const override;
    const ThemePalette& theme() const override;
    bool dark() const override;

    void fill_rect(int x, int y, int w, int h, uint32_t argb) override;
    void fill_round_rect(int x, int y, int w, int h, int radius, uint32_t argb) override;
    void stroke_rect(int x, int y, int w, int h, int thickness, uint32_t argb) override;
    void stroke_round_rect(int x, int y, int w, int h, int radius, int thickness, uint32_t argb) override;
    void fill_circle(int cx, int cy, int radius, uint32_t argb) override;
    void hline(int x, int y, int w, uint32_t argb) override;
    void vline(int x, int y, int h, uint32_t argb) override;

    void text(int x, int y, const char* s, uint32_t argb, bool bold) override;
    void text_n(int x, int y, const char* s, size_t n, uint32_t argb, bool bold) override;
    void text_colored(int x, int y, const char* s, size_t n, const uint32_t* colors) override;
    int  text_width(const char* s, bool bold) const override;

    void blit(int x, int y, const uint32_t* pixels, int w, int h, int stride_px) override;

    void push_clip(int x, int y, int w, int h) override;
    void pop_clip() override;

private:
    void apply_top_clip();

    static constexpr int MAX_CLIP_DEPTH = 8;

    int                 ox_;
    int                 oy_;
    int                 cw_;
    int                 ch_;
    const ThemePalette& theme_;
    bool                dark_;
    ttos::ui::Rect      clips_[MAX_CLIP_DEPTH + 1];
    int                 clip_top_;
};

class ServerWindow final : public ttos::ui::Window {
public:
    explicit ServerWindow(uint32_t win_id);
    ~ServerWindow() override;

    uint32_t id() const override;
    void invalidate() override;
    void invalidate_rect(int x, int y, int w, int h) override;
    void set_title(const char* title) override;
    void close() override;
    int  content_width() const override;
    int  content_height() const override;
    bool focused() const override;
    void focus() override;

private:
    uint32_t win_id_;
};

struct WinSlot {
    bool          active;
    uint32_t      id;
    uint32_t      owner_pid;       // 0 = built-in app, >0 = ring-3 user window
    char          app_id[16];
    char          title[64];
    int           x;
    int           y;
    int           w;
    int           h;
    int           saved_x;
    int           saved_y;
    int           saved_w;
    int           saved_h;
    bool          minimized;
    bool          maximized;
    bool          pending_close;

    // Built-in window state
    ttos::ui::App* app;
    ServerWindow*  win_handle;

    // User window state
    int           u_content_w;
    int           u_content_h;
    int           u_stride_px;
    bool          u_resizable;
    uint64_t      surface_phys;
    size_t        surface_pages;
    ttos_event_t  ev_queue[TTOS_WIN_EVENT_QUEUE];
    size_t        ev_head;
    size_t        ev_count;
    bool          close_requested;
    uint64_t      close_req_ms;
};

struct ToastEntry {
    bool        active;
    NotifyLevel level;
    char        text[96];
    uint64_t    expires_ms;
};

struct PromptEntry {
    bool     in_use;
    int32_t  id;
    uint32_t pid;
    char     app_name[32];
    uint64_t cap;
    uint64_t created_ms;
    int32_t  state;        // 0 = pending, 1 = allowed once / vault ok, 2 = denied, 3 = allowed permanently
    bool     can_persist;
    bool     is_vault;
    uint32_t vault_mode;   // 1 = access, 2 = unlock, 3 = setup
    uint32_t vault_tries;
};

struct ProgramAppEntry {
    bool     active;
    char     app_id[16];
    uint32_t pid;
    bool     window_logged;
};

// Utility helpers (defined in compositor.cpp)
void   secure_zero(void* ptr, size_t len);
size_t str_len(const char* s);
bool   str_eq(const char* a, const char* b);
void   copy_ascii(char* dst, size_t dst_cap, const char* src, size_t max_src_len);
void   copy_ascii_cstr(char* dst, size_t dst_cap, const char* src);

// Window table & server operations (defined in compositor.cpp)
WinSlot*       find_slot_by_id(uint32_t id);
WinSlot*       find_builtin_by_app_id(const char* app_id);
WinSlot*       find_uwin(uint32_t pid, int64_t handle);
int            slot_index_of(const WinSlot* s);
size_t         count_uwin_for_pid(uint32_t pid);
int            alloc_slot_index();
WinSlot*       slot_at(int idx);
uint32_t       alloc_win_id();
void           next_cascade_pos(int w, int h, int* out_x, int* out_y);

ttos::ui::Rect effective_outer_rect(const WinSlot& s);
ttos::ui::Rect content_screen_rect(const WinSlot& s);
int            top_visible_slot();
uint32_t       focused_win_id();
void           focus_slot(int slot_idx);
void           z_push_front(int slot_idx);

void           invalidate_slot(const WinSlot& s);
void           invalidate_slot_content_rect(const WinSlot& s, int x, int y, int w, int h);
void           invalidate_topbar();
void           invalidate_dock();

void           set_slot_title(WinSlot& s, const char* title, size_t max_chars);
void           request_close_slot(int slot_idx);
void           mark_slot_pending_close(uint32_t win_id);
void           flush_pending_closes();
void           destroy_slot_now(int slot_idx);
void           push_user_event(WinSlot& s, const ttos_event_t& ev);

// Wm facade backing functions (defined in compositor.cpp)
bool    server_is_dark();
void    server_set_dark(bool dark);
void    server_notify(NotifyLevel level, const char* text);
void    server_show_unlock_dialog();
void    server_open_spotlight(const char* initial_query);
size_t  server_list_windows(WinListEntry* out, size_t max);
int32_t  server_prompt_open(uint32_t pid, const char* app_name, uint64_t cap);
int32_t  server_vault_prompt_open(uint32_t pid, const char* app_name, uint32_t mode);
int32_t  server_prompt_state(int32_t prompt_id);
void     server_proc_exited(uint32_t pid);
uint32_t server_focused_pid();
void     server_show_power_dialog(bool reboot);
void     server_shutdown_begin(bool reboot);
void     server_shutdown_final();
void     server_perf(WmPerf* out);

// Program-apps & desktop queue (spec rev 9 §4.13, §6.13)
ProgramAppEntry* find_prog_app_by_id(const char* app_id);
ProgramAppEntry* find_prog_app_by_pid(uint32_t pid);
void             register_prog_app(const char* app_id, uint32_t pid);
void             set_open_path_for_pid(uint32_t pid, const char* path);
size_t           server_take_open_path(uint32_t pid, char* out, size_t cap);
WinSlot*         find_first_uwin_for_pid(uint32_t pid);
int64_t          server_queue_launch(uint32_t from_pid, const char* app_id, const char* abs_path_or_null);
int64_t          server_queue_open_path(uint32_t from_pid, const char* abs_path);
int64_t          server_queue_close_window(uint32_t win_id);

// Rev 10: handoffs & session actions (spec rev 10 §6.16)
int64_t          server_set_handoff_for_pid(uint32_t pid, uint32_t from_pid, const ttos_desk_handoff_t& h);
int64_t          server_take_handoff(uint32_t pid, ttos_desk_handoff_t* out);
int64_t          server_queue_handoff(uint32_t from_pid, const ttos_desk_handoff_t& h);
int64_t          server_queue_session(uint32_t action, int64_t arg);

} // namespace ttos::gui::detail
