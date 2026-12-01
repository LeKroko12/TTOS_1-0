#pragma once

/*
 * TTOS 1.0 - Window server facade
 *
 * FROZEN INTERFACE (owner of the implementation: wm, kernel/gui/wm.cpp + compositor.*).
 * Consumers: shell_ui (apps, launcher), sched_abi (syscalls for user windows &
 *            permission prompts), kernel_core (nothing beyond Compositor::init /
 *            handle_key_event / tick_and_render, whose signatures stay unchanged).
 *
 * All functions are called from pid 0 (desktop) or from syscall context (IF=0);
 * they never block.
 */

#include <stddef.h>
#include <stdint.h>
#include "ttos/abi/win.h"
#include "ttos/abi/sys.h"

namespace ttos::gui {

enum class NotifyLevel : uint8_t {
    INFO  = 0,
    OK    = 1,
    WARN  = 2,
    ERROR = 3,
};

struct WinListEntry {
    uint32_t id;
    uint32_t owner_pid;      // 0 = built-in app
    char     title[64];
    char     app_id[16];     // registry id for built-ins, "user" otherwise
    bool     focused;
    bool     minimized;
    uint8_t  _pad[6];
};

// Frame statistics (spec rev 7 §6.11).
struct WmPerf {
    uint64_t frames;          // rendered frames since boot
    uint32_t fps;             // frames rendered during the last full second
    uint32_t frame_us_avg;    // average render time of the last 64 frames
    uint32_t frame_us_max;    // maximum render time since boot
    uint32_t idle_ticks;      // render ticks without damage during the last second
};

class Wm {
public:
    static constexpr size_t MAX_WINDOWS = 16;

    // ---- Built-in apps ------------------------------------------------------
    // Focuses the running instance (single instance per app id) or creates it
    // via the registry factory. If abs_path != nullptr calls App::on_open_path.
    // Logs "TTOS_APP_OPEN id=<id>". Returns false for unknown ids.
    // Ring-3 apps (AppInfo.program): single process per app id; a path is queued for the running process (TTOS_EV_OPEN_PATH), spec rev 9 §6.13.
    static bool launch(const char* app_id, const char* abs_path);

    // Opens a path with the right handler:
    //   directory               -> "files"
    //   *.elf                   -> proc::spawn(path, nullptr, nullptr, 0)
    //   *.ttapp (in /apps)      -> launch(<app id from file name>, nullptr)
    //   registry app_for_path() -> that app
    //   anything else           -> "code" (text editor)
    static bool open_path(const char* abs_path);

    // Toast in the top-right corner for 3 s (max 4 stacked).
    static void notify(NotifyLevel level, const char* text);

    // ---- Appearance / session ----------------------------------------------
    static bool is_dark();
    static void set_dark(bool dark);
    static void show_unlock_dialog();       // TTFS passphrase modal
    static void open_spotlight(const char* initial_query);   // nullptr = empty

    // ---- Introspection (TT-Monitor) -----------------------------------------
    static size_t list_windows(WinListEntry* out, size_t max);
    static bool   close_window(uint32_t win_id);   // built-in: on_close_request honoured

    // ---- Sandbox permission prompts (called by the syscall layer) -----------
    // Queues a kernel-drawn modal "<app> (PID n) moechte: <description>"
    // [Ablehnen] [Einmal erlauben] and, if ttsb_can_persist(pid, cap),
    // [Immer erlauben] (spec rev 7 §6.6). Returns prompt id > 0 or TTOS_ERR_LIMIT.
    static int32_t prompt_open(uint32_t pid, const char* app_name, uint64_t cap);
    // 0 = pending, 1 = allowed once, 2 = denied (also after TTOS_PROMPT_TIMEOUT_MS
    // or when the process died), 3 = allowed permanently. Finished prompts are
    // freed after being read once.
    // Also used for vault prompts: 1 = password ok / vault set up, 2 = denied.
    static int32_t prompt_state(int32_t prompt_id);

    // ---- Clipboard (spec rev 7 §4.7, §6.9) ----------------------------------
    static constexpr size_t CLIPBOARD_MAX = 16384;   // == TTOS_CLIP_MAX
    // Copies min(size, cap) bytes (no NUL appended), returns the full size.
    static size_t   clipboard_get(char* out, size_t cap);
    // Valid UTF-8 without NUL, len <= CLIPBOARD_MAX; len 0 clears.
    // Returns 0, TTOS_ERR_TOOBIG or TTOS_ERR_INVAL. owner_pid 0 = desktop.
    static int32_t  clipboard_set(const char* data, size_t len, uint32_t owner_pid);
    static void     clipboard_clear();               // zero-fills
    static size_t   clipboard_size();
    // Focused user window -> its owner; focused built-in window -> its
    // App::foreground_pid(); nothing focused -> 0.
    static uint32_t focused_pid();

    // ---- Power & performance (spec rev 7 §5.12, §6.7, §6.11) ----------------
    // Modal confirmation; on confirm calls ttos::power::request(...).
    static void show_power_dialog(bool reboot);
    // Called only by ttos::power: shutdown screen, destroys all built-in apps
    // without asking, clears the clipboard, logs TTOS_WM_PERF.
    static void shutdown_begin(bool reboot);
    // Called only by ttos::power after the wipe: zero-fills back buffer and
    // framebuffer. Nothing is drawn afterwards.
    static void shutdown_final();
    static void perf(WmPerf* out);

    // ---- User (ring-3) windows (called by the syscall layer) ----------------
    // Allocates a physically contiguous ARGB8888 surface (zeroed), creates the
    // window and fills info (surface = 0; the caller maps the surface into the
    // process and stores the user VA in info->surface). Returns handle >= 1.
    static int64_t uwin_create(uint32_t pid, const ttos_win_desc_t& desc,
                               uint64_t* surface_phys, size_t* surface_pages,
                               ttos_win_info_t* info);
    static int64_t uwin_present(uint32_t pid, int64_t handle, const ttos_rect_t* dirty);
    static int64_t uwin_poll(uint32_t pid, int64_t handle, ttos_event_t* out);   // 1 / 0
    static int64_t uwin_set_title(uint32_t pid, int64_t handle, const char* title, size_t len);
    // Removes the window and frees the surface. The caller must have unmapped
    // the surface from the process before.
    static int64_t uwin_destroy(uint32_t pid, int64_t handle);
    // Surface physical address/page count of a handle (for unmapping), false if invalid.
    static bool    uwin_surface(uint32_t pid, int64_t handle, uint64_t* phys, size_t* pages);
    // ---- Ring-3 apps & desktop requests (spec rev 9 §4.13, §6.13) ------------
    // Like launch(), returns the pid for ring-3 apps, 0 for built-ins, TTOS_ERR_*.
    static int64_t launch_ex(const char* app_id, const char* abs_path);
    // Queued for pid 0 (tick_and_render). 0, TTOS_ERR_LIMIT (8 pending) or
    // TTOS_ERR_NOENT (queue_launch: no registry app with this id).
    static int64_t queue_launch(uint32_t from_pid, const char* app_id, const char* abs_path_or_null);
    static int64_t queue_open_path(uint32_t from_pid, const char* abs_path);
    static int64_t queue_close_window(uint32_t win_id);          // TTOS_ERR_NOENT if unknown
    // Copies the pending open path of pid (NUL-terminated), returns its length, 0 if none.
    static size_t  take_open_path(uint32_t pid, char* out, size_t cap);
    // 1 if the event queue of the window is not empty, 0 if empty, TTOS_ERR_BADF.
    static int64_t uwin_pending(uint32_t pid, int64_t handle);
    // Kernel-drawn vault/password popup (spec rev 9 §6.14, rev 10 §6.15). mode: 1 access, 2 unlock, 3 setup, 4 vault password change, 5 TTFS password change.
    // Returns prompt id > 0 (state via prompt_state) or TTOS_ERR_LIMIT.
    static int32_t vault_prompt_open(uint32_t pid, const char* app_name, uint32_t mode);
    // ---- Rev 10: handoffs & session actions (spec rev 10 §4.13, §4.15, §6.16, §7.27) ----
    // pid 0 only. Built-in target -> apps::app_handoff(); ring-3 target -> stored for its
    // process (started if needed, one slot, newest wins), TTOS_EV_HANDOFF to its first
    // window, window focused. 0, TTOS_ERR_NOENT (unknown app), TTOS_ERR_INVAL (kind not
    // accepted by the app) or the error of launch_ex.
    static int64_t handoff(uint32_t from_pid, const ttos_desk_handoff_t& h);
    // Syscall side: copies h into the desktop queue (max 4 handoffs). 0 or TTOS_ERR_LIMIT.
    static int64_t queue_handoff(uint32_t from_pid, const ttos_desk_handoff_t& h);
    // Copies and clears the stored handoff of pid. 1 = copied, 0 = none.
    static int64_t take_handoff(uint32_t pid, ttos_desk_handoff_t* out);
    // Session actions of TTOS_SYS_SYS_CONFIG, executed by pid 0 in tick_and_render.
    static constexpr uint32_t SESSION_THEME     = 1;   // arg 0 light / 1 dark, REDRAW to user windows
    static constexpr uint32_t SESSION_TTFS_LOCK = 2;   // Vfs::lock() + show_unlock_dialog()
    static int64_t queue_session(uint32_t action, int64_t arg);   // 0 or TTOS_ERR_LIMIT
    // pid of the running process of a ring-3 app, 0 if none or built-in.
    static uint32_t app_pid(const char* app_id);
    // Process exited: destroys all its windows & frees surfaces (address space
    // already destroyed by then) and denies its pending prompts.
    static void    proc_exited(uint32_t pid);
};

} // namespace ttos::gui
