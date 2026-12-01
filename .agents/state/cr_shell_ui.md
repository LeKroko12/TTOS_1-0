# Change Requests & Dependency Status - `shell_ui` (Spec Rev 9 / §13.5)

## 1. Change Request: `sys_kill` Capability Check vs. `tt_monitor/app.manifest`

- **Severity**: Blocker at runtime for `tt_monitor` process termination
- **Target Owner**: `sched_abi` (`kernel/syscall/syscall.cpp`) or Architecture Spec (`§4.12` / `§7.4` / `§9.11`)
- **Observed Code**:
  - `kernel/syscall/syscall.cpp` lines 166-191 (`sys_kill`):
    Line 167 checks `detail::require_cap(t, TTOS_CAP_PROC)` unconditionally before line 185 checks `detail::require_cap(t, TTOS_CAP_SYS_ADMIN)` for non-child processes (`target->parent_pid != t->pid`).
  - `userspace/apps/tt_monitor/app.manifest`:
    Follows Spec §7.4 and §9.11 Nr. 5 verbatim with `caps=gui,sysinfo,ai,sys_admin` (`0x442`), which omits `proc`.
- **Impact**:
  When `tt_monitor` invokes `ttos_kill(target_pid)` on another process (not its own child), `sys_kill` currently fails immediately at line 167 with `TTOS_ERR_PERM` because `TTOS_CAP_PROC` is not declared in `tt_monitor`'s manifest, even if `TTOS_CAP_SYS_ADMIN` is present/granted. `tt_monitor` handles `TTOS_ERR_PERM` cleanly via `ttos_desk_notify(TTOS_NOTIFY_WARN, "Beenden abgelehnt")`, so `tt_monitor` itself does not misbehave, but cross-process termination from TT-Monitor cannot succeed unless either:
  1. `sys_kill` requires `TTOS_CAP_PROC` for own children (`target->parent_pid == t->pid`) and accepts `TTOS_CAP_SYS_ADMIN` for foreign processes without also requiring `TTOS_CAP_PROC`, OR
  2. `proc` is added to `tt_monitor`'s manifest and `§7.4`/`§9.11`.

## 2. Foreign Package Status Observed During Self-Checks

### 2.1 Headers & `libttos` (resolved cleanly)
- `kernel/include/ttos/abi/sys.h` is present.
- `kernel/include/ttos/abi/caps.h` defines `NET_RAW` and `SYS_ADMIN`.
- `kernel/include/ttos/abi/kernel_rust.h` declares `ttnet_cap_acquire` and `ttnet_scan_acquire`.
- `userspace/libttos/include/ttos.h` and `userspace/libttos/src/*.{c,S}` + `src/math/*.c` compile and resolve 100% of `ttos_*` and math symbols used by `tt_monitor`, `tt_files`, `selftest`, and `nettest` (`nettest.elf` links against real `libttos` + `libm` with exit code 0).

### 2.2 Incomplete / Non-Compiling `userspace/tt_ui/src/` (`wm` package)
All four Ring-3 C11 targets compile with `0` errors and `0` `-Wall -Wextra` warnings against `userspace/tt_ui/include/tt_ui.h`, but `userspace/tt_ui/src/` in the workspace cannot currently be compiled/linked completely into `tt_monitor.elf`, `tt_files.elf`, or `selftest.elf` without `wm` fixes:
1. **Compile error in `userspace/tt_ui/src/ttui_draw.c` and `ttui_loop.c`**:
   - `userspace/tt_ui/src/ttui_internal.h` line 277 declares `ttui_textbox_thumb_rect` with 6 parameters (`const ttui_window_t* win, const ttui_widget_t* w, ...`).
   - `userspace/tt_ui/src/ttui_draw.c` line 343 defines `ttui_textbox_thumb_rect` with 5 parameters (missing `win`) and calls it with 5 arguments at line 391.
   - `userspace/tt_ui/src/ttui_loop.c` calls `ttui_textbox_thumb_rect` with 5 arguments at lines 96 and 309.
2. **Unimplemented Rev 9 `ttui_*` functions in `userspace/tt_ui/src/`**:
   Declared in `userspace/tt_ui/include/tt_ui.h` and referenced by `tt_monitor`, `tt_files`, and/or `selftest`, but missing definitions in `userspace/tt_ui/src/*.c` (`ttui_font.c`, `ttui_widgets.c`, `ttui_window.c` compiled cleanly; `ttui_draw.c` and `ttui_loop.c` failed to compile):
   - `ttui_add_list`, `ttui_list_add_row`, `ttui_list_clear`, `ttui_list_free`, `ttui_list_get_data`, `ttui_list_on_context`, `ttui_list_select`, `ttui_list_selected`, `ttui_list_set_columns`, `ttui_list_sort`
   - `ttui_add_tabs`, `ttui_add_scroll`, `ttui_scroll_set_content`, `ttui_scroll_to`, `ttui_add_menu_button`
   - `ttui_confirm`, `ttui_input_dialog`, `ttui_popup_menu`
   - `ttui_set_anchor`, `ttui_set_parent`, `ttui_set_rect`, `ttui_get_selection`, `ttui_set_selection`, `ttui_poll_items`
   - `ttui_pump`, `ttui_render_window`, `ttui_widget_abs_rect`, `ttui_textbox_layout_info` (latter two live in `ttui_draw.c`/`ttui_loop.c`).
- For self-checking only, `%TEMP%\ttos_shell_ui\ttui_stub.c` stubbed those 28 `ttui_*` symbols in `%TEMP%` so `ld.lld` verified clean ELF linking for `tt_monitor.elf`, `tt_files.elf`, and `selftest.elf` with `user.ld` and `_start`. No foreign repo files were modified.

## 3. M7b hand fixes after integration (2026-11-30)

1. **`ready` lines never reached the serial log.** Spec §7.21 no. 3 asks for `[tt_<app>] ready` on
   `stdout` ("ohne Konsole landet sie im Serial-Log"), but `WRITE` on fd 1/2 needs `TTOS_CAP_CONSOLE`
   (Rev 5 §4.4, unchanged), and §9.11 no. 5 fixes the system grants without `console`
   (`tt_monitor` 0x442, `tt_files` 0x66e, also checked as markers). `printf` therefore got `PERM`
   and run A failed with `Missing mandatory line before TTOS_USER_OK: [tt_monitor] ready`.
   Fix: both apps write their status lines (`ready`, `FAIL window_create`) with `ttos_log()`
   (syscall `LOG`, no cap). The serial line is `[TTOS][USER] [pid N] [tt_monitor] ready`; the
   harness matches mandatory lines as substrings, so §11.3 is unchanged. Manifests and grant
   masks are unchanged.
2. Item 1 of this file (`sys_kill` for foreign processes) was resolved in sched_abi: foreign
   targets need only `SYS_ADMIN` (see `cr_sched_abi.md`, M7b).
3. Item 2.2 (tt_ui gaps) was resolved by wm later in the same pipeline run.

---

# M7c (Spec Rev 10, §13.5) – `shell_ui`

## Change Requests

None.

## Conservative Interpretations (§0.4.6)

1. **`apps::app_handoff` sender name in `TT-Term` (§7.2, §10.12):** FROZEN `kernel/apps/registry.hpp` declares `app_handoff(const char* app_id, uint32_t kind, const char* text, size_t len)` without a `from_pid` parameter. Before calling `Wm::launch_ex("term", nullptr)`, `app_handoff` queries `Wm::focused_pid()`: `0` maps to `"Desktop"`, and non-zero resolves via `Wm::list_windows` + `app_find(app_id)->title` (falling back to `ttos::proc::name_of(src_pid)`).
2. **`Launcher` empty `ASSISTANT` / `AI_ANSWER` edge cases (§7.2, §7.27):** If Spotlight activates `ASSISTANT` with an empty target (`text_len == 0`), `launcher_activate` calls `Wm::launch("ai", nullptr)` directly because `AI_QUERY` requires `text_len >= 1`. In `launcher_answer_to_ai()`, if the inline answer is still `RUNNING` with 0 received bytes (`split < text_len` would fail), it sends `TTOS_HANDOFF_AI_QUERY` so TT-AI re-asks the question cleanly; if `DONE` with 0 bytes, a single space is appended so `AI_ANSWER` satisfies `split < text_len`.
3. **`TT-AI` dynamic `Mehr` menu (§7.29):** Uses a regular button `"Mehr"` opening `ttui_popup_menu(...)` so `"Code in TT-Code oeffnen"` and `"Code kopieren"` can be dynamically prefixed with `'!'` (disabled) whenever no code block has been extracted.
4. **`TT-AI` local `AI_QUERY` handoff with `F_PARAMS` (§7.29):** When `TTOS_HANDOFF_F_PARAMS` is set, the query bypasses local keyword rules and goes directly to `ttos_ai_submit` with the caller's `ttos_ai_params_t`; without `F_PARAMS` (e.g. Spotlight), local system rules are checked first.
5. **Stack frames (§0.4.11):** All `ttos_desk_handoff_t` structs (4448 B) in `launcher.cpp`, `sec_app.cpp`, `tt_code`, `tt_ai`, and `selftest`, as well as large buffers (`WinListEntry[16]` in `registry.cpp`, file/chat/search buffers in `tt_code` and `tt_ai`), live in `.bss` (`static`), keeping kernel frames in modified functions well below 2 KiB and Ring-3 stacks clean.

## Self-Checks (§2.5, §13.5 Nr. 6)

All build artifacts placed under `%LOCALAPPDATA%\TTOS_1-0\hosttest\shell_ui\m7c` (nothing written to `build/`):
- **Kernel C++ (`kernel/apps/**/*.cpp`, `-Wall -Wextra -Wframe-larger-than=2048`, `-DTTOS_RELEASE=0` and `1`):** `launcher.cpp`, `registry.cpp`, `queues.cpp`, `sec_app.cpp` compiled cleanly with 0 warnings; `term_app.cpp` compiled cleanly (only the 3 pre-existing frame-size warnings in unmodified `cmd_ps`, `cmd_sysinfo`, `handle_tab_complete`). `kernel/apps/{code,ai,settings}/**` removed after verifying `ttui_highlight_line` in `userspace/tt_ui/src/ttui_highlight.c` (backup of `code_app.cpp` also saved in `%LOCALAPPDATA%\TTOS_1-0\hosttest\shell_ui\m7c\code_app_backup.cpp`).
- **Ring-3 C11 + link (`-Wall -Wextra`, against real `libttos`, `libm`, `tt_ui`, `user.ld`):** `tt_code.elf`, `tt_ai.elf`, `admintest.elf`, `selftest.elf` (plus `tt_monitor.elf`, `tt_files.elf`, `nettest.elf`) compiled with 0 warnings and linked cleanly.
- **Grant masks (`declared & 0x66f`):** `tt_code` = `0x34e & 0x66f = 0x24e`; `tt_ai` = `0x16ce & 0x66f = 0x64e`.
- **Python & JS (`userspace/share/`):** `python -m py_compile` passed on `ui_ext_test.py` and `ui_liste.py`; pure ASCII and absence of Rev 5 §7.10.5 constructs verified for `ui_ext_test.js` and `ui_liste.js`; pure ASCII verified for `README.txt`.


## M7c hand fixes after integration (2026-11-30)

1. **Selftest 41 `sys_m7b` regressed:** check 41 a) still expected `ttos_syscall0(64) = NOSYS`
   (Rev 9 §11.4), but Rev 10 assigns 64 to `SYS_CONFIG` and 65 to `NET_ADMIN`; Rev 10 §11.4 did
   not adapt check 41 (only check 49 probes 66). 41 a) now probes `TTOS_SYS_COUNT` (66), so it
   follows the syscall table automatically in later revisions.
2. **Selftest 54 `tt_code FAIL run_wait` (race, third run):** step d) polls `ttos_proc_list` every
   200 ms (§11.4 no. 54) and needs to see `python` appear and disappear. The run itself worked
   (`[m7c] run ok`, exit 0), but the script finished between two polls. The run script is now
   `import ttos, time` / `ttos.log("[m7c] run ok")` / `time.sleep_ms(1500)` (expected content
   adjusted the same way), so python lives far longer than one poll interval. The harness only
   checks the `[tt_code] ...` and `[m7c] run ok` markers, not the script bytes.
3. **Selftest 40 in stealth** accepted only `source=DEFAULT`, but selftest 52 (`admintest allow`)
   runs first and sets `SET_AI_ROUTE(LOCAL)` (`source=USER`). Stealth branch now: route must be
   `LOCAL` and the source must not be `DB` (see `cr_kernel_core.md` M7c hand fixes).
