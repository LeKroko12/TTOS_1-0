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

class Wm {
public:
    static constexpr size_t MAX_WINDOWS = 16;

    // ---- Built-in apps ------------------------------------------------------
    // Focuses the running instance (single instance per app id) or creates it
    // via the registry factory. If abs_path != nullptr calls App::on_open_path.
    // Logs "TTOS_APP_OPEN id=<id>". Returns false for unknown ids.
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
    // Queues a kernel-drawn modal "<app> (PID n) möchte: <description>"
    // [Ablehnen] [Erlauben]. Returns prompt id > 0 or TTOS_ERR_LIMIT.
    static int32_t prompt_open(uint32_t pid, const char* app_name, uint64_t cap);
    // 0 = pending, 1 = allowed, 2 = denied (also after TTOS_PROMPT_TIMEOUT_MS
    // or when the process died). Finished prompts are freed after being read once.
    static int32_t prompt_state(int32_t prompt_id);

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
    // Process exited: destroys all its windows & frees surfaces (address space
    // already destroyed by then) and denies its pending prompts.
    static void    proc_exited(uint32_t pid);
};

} // namespace ttos::gui
