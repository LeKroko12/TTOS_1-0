#pragma once

/*
 * TTOS 1.0 - Built-in app registry & Spotlight launcher
 *
 * FROZEN INTERFACE (owner of the implementation: shell_ui, kernel/apps/registry.cpp
 * and kernel/apps/launcher.cpp). Consumer: wm (dock, launch, spotlight overlay).
 *
 * Dock order = registry order (spec §7):
 *   0 term  1 code  2 files  3 sec  4 ai  5 monitor  6 settings
 */

#include <stddef.h>
#include <stdint.h>
#include "gui/ui.hpp"

namespace ttos::apps {

struct AppInfo {
    const char* id;           // "term", "code", "files", "sec", "ai", "monitor", "settings"
    const char* title;        // "TT-Term" ...
    const char* dock_glyph;   // 1..3 ASCII chars drawn on the dock icon, e.g. ">_"
    uint32_t    dock_color;   // icon background 0xFFRRGGBB
    int         default_w;    // window content size
    int         default_h;
    const char* extensions;   // space separated file extensions handled ("txt py"), or nullptr
    ttos::ui::App* (*create)();   // returns a new instance (operator new)
};

size_t         app_count();
const AppInfo* app_at(size_t index);
const AppInfo* app_find(const char* id);
const AppInfo* app_for_path(const char* abs_path);   // by extension, nullptr if none

// ---- Spotlight (Alt+Space) -------------------------------------------------
enum class LaunchKind : uint8_t {
    APP       = 1,   // target = app id
    FILE      = 2,   // target = absolute path (file or directory)
    PROGRAM   = 3,   // target = absolute path of a /bin/*.elf
    COMMAND   = 4,   // target = shell command line, executed in TT-Term
    ASSISTANT = 5,   // target = free text for TT-AI
};

struct LaunchResult {
    LaunchKind kind;
    uint8_t    _pad[7];
    char       title[48];
    char       subtitle[64];
    char       target[256];
};

// Ranked results for the query (apps, /bin programs, files below /home by
// name, "> cmd" as COMMAND, always one ASSISTANT fallback last). Returns count.
size_t launcher_query(const char* query, LaunchResult* out, size_t max);
void   launcher_activate(const LaunchResult& result);

} // namespace ttos::apps
