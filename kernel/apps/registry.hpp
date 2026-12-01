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
    ttos::ui::App* (*create)();   // built-in: returns a new instance (operator new); nullptr for ring-3 apps
    const char* program;      // ring-3 app: absolute ELF path ("/bin/tt_files.elf"), create == nullptr;
                              // built-in: nullptr (spec rev 9 §7.21)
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

// ---- Spotlight inline answers (spec rev 8 §6.12, §7.19) --------------------
enum class AnswerState : uint8_t { IDLE = 0, RUNNING = 1, DONE = 2, ERROR = 3 };

// Starts an inline answer for an ASSISTANT target (cancels a previous one).
// Returns false if the text is empty or a TT-AI system command; the caller
// then uses launcher_activate() instead.
bool        launcher_answer_start(const char* text);
// Copies the answer so far (UTF-8, whole code points, at most cap-1 bytes,
// NUL-terminated; on ERROR the error message) and returns the state.
AnswerState launcher_answer_poll(char* out, size_t cap);
// One status line, e.g. "Lokal: stories260K" or "Host-KI: llama3.2". Returns length.
size_t      launcher_answer_status(char* out, size_t cap);
void        launcher_answer_cancel();
// Hands question, answer so far and a running request over to TT-AI and opens it.
void        launcher_answer_to_ai();

// ---- Handoffs to built-in apps (spec rev 10 §7.27), called by wm in pid 0 ----------
// "term" + TTOS_HANDOFF_TERM_LINE: input line prefilled, not executed.
// "sec"  + TTOS_HANDOFF_SEC_SCAN : scanner form filled, scan not started.
// Opens/focuses the app. Returns 0, TTOS_ERR_INVAL (kind not accepted) or TTOS_ERR_NOENT.
int32_t app_handoff(const char* app_id, uint32_t kind, const char* text, size_t len);

} // namespace ttos::apps
