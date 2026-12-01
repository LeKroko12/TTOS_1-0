# CR / Notes wm (M7c, spec rev 10 §13.4)

## M7c

### Changed / added files (all within wm ownership §12.1, §12.2)

- **FROZEN headers (verbatim per §10.12):**
  - `kernel/include/ttos/abi/win.h` (`TTOS_EV_HANDOFF = 12` + header comment)
  - `kernel/gui/wm.hpp` (`#include "ttos/abi/sys.h"`, updated `vault_prompt_open` comment, `handoff`, `queue_handoff`, `take_handoff`, `SESSION_THEME`, `SESSION_TTFS_LOCK`, `queue_session`, `app_pid`)
  - `userspace/tt_ui/include/tt_ui.h` (updated header & `ttui_focus`/`ttui_append_text` comments, Rev 10 block: `TTUI_EDITOR`, `TTUI_EDITOR_MAX`, `TTUI_ED_*`, `TTUI_LANG_*`, `TTUI_HL_*`, `TTUI_WATCH_MAX`, `ttui_highlight_fn`, `ttui_watch_fn`, `ttui_add_editor`, `ttui_editor_*`, `ttui_highlight_line`, `ttui_watch`, `ttui_unwatch`)
- **TT-UI (`userspace/tt_ui/src/`):**
  - New `ttui_highlight.c`: `ttui_highlight_line` with rules copied verbatim from `kernel/apps/code/code_app.cpp` (`highlight_line_impl`), outputting `TTUI_HL_*` classes per byte (`TTUI_LANG_NONE` and unknown languages fill `TTUI_HL_TEXT` and return 0).
  - New `ttui_editor.c`: `TTUI_EDITOR` widget up to 48 KiB (`malloc`, freed in `ttui_window_destroy`), 8x16 font, 18 px line height, gutter (`TTUI_ED_NO_GUTTER`), current-line highlight (`ACCENT` 8%), 2-px cursor bar, selection (`ACCENT` 30%), 12-px draggable scrollbar, horizontal scroll or word-wrap (`TTUI_ED_WRAP` only with `TTUI_ED_READONLY`, else `INVAL`), keyboard & mouse editing/navigation, unconsumed shortcuts forwarded to `ttui_on_key`, `TOOBIG` on overflow, all `ttui_editor_*` APIs and syntax highlighting with theme colours + custom highlighter callback.
  - Updated `ttui_internal.h`, `ttui_window.c`, `ttui_widgets.c`, `ttui_draw.c`, `ttui_loop.c`: integrated `TTUI_EDITOR` into `ttui_set_text`/`get_text`/`append_text`/`get_selection`/`set_selection`/`copy`/`cut`/`paste`/`focus`/anchors/resize; implemented `ttui_watch`/`ttui_unwatch` (max 8, level-triggered in `ttui_pump`/`ttui_run`, `NVAL` invokes callback once and auto-removes, `ttui_poll_items` still returns windows only); parent window close (`ttui_close`/`ttui_window_destroy`) closes any open modal dialog and invokes its callback with `NULL` / `-1` (§7.26 no. 13).
- **Kernel WM (`kernel/gui/`):**
  - Updated `server_internal.hpp`, `wm.cpp`, `compositor.cpp`: `Wm::handoff`, `Wm::queue_handoff` (separate 4-slot queue, `kmalloc`-backed, zeroed before `kfree`), `Wm::take_handoff` (zeroed & freed, also cleaned in `proc_exited`), `Wm::queue_session` (`SESSION_THEME`, `SESSION_TTFS_LOCK`), `Wm::app_pid`, `TTOS_EV_HANDOFF`, `set_dark` always queues `TTOS_EV_REDRAW` to all user windows, `.ttsh` rule from Ring 3 (`from_pid != 0` on `LAUNCH("term", *.ttsh)` / `OPEN_PATH(*.ttsh)` -> `apps::app_handoff("term", TTOS_HANDOFF_TERM_LINE, "run <path>", ...)`; spaces -> toast), and password-change popups modes 4 (`vault_change`) and 5 (`ttfs_change`) in `Wm::vault_prompt_open` (3 secret `LineEdit`s, `Tab`/`Enter`/`Esc`, 60 s timeout, 3 tries, `Vfs::vault_change_password`/`Vfs::change_password` in pid 0, buffers zeroed, toasts & logs per §6.15).
- **QuickJS `tt_ui` (`userspace/runtimes/quickjs/port/mod_tt_ui.c`):**
  - Added all Rev 10 constants, `Window(..., resizable)`, `on_resize`, `add_list`, `add_tabs`, `add_scroll`, `add_menu_button`, `add_editor`, `popup_menu`, `file_dialog`, `confirm`, `input_dialog`, and all Widget/List/Scroll/Editor methods per §7.31 (with UTF-8 codepoint index conversion for `get_selection`/`set_selection`), and updated `Window.run()` to drive `qjs_loop_step(ctx, -1)` per §7.32.

### Change requests to foreign files

- None. All foreign headers required (`kernel/include/ttos/abi/sys.h`, `kernel/apps/registry.hpp`, `userspace/runtimes/quickjs/port/qjs_port.h`) were already updated to Rev 10.

### Conservative interpretations (§0.4.6)

1. **`Tab` key in `TTUI_EDITOR`:** While a writable `TTUI_EDITOR` has focus, bare `Tab` (without `Shift`/`Ctrl`/`Alt`) inserts 4 spaces instead of cycling widget focus; `Shift+Tab` or `Tab` in readonly mode still cycles focus.
2. **`ttui_cut` on `TTUI_EDITOR` with empty selection:** Returns `TTOS_OK` without deleting the entire buffer (unlike single-line `TTUI_INPUT`); with a selection, copies and deletes the selected range and triggers `on_change`. On a readonly editor, `ttui_cut`/`ttui_paste` return `TTOS_ERR_INVAL`.
3. **Password-change popups (modes 4/5) on `TTOS_ERR_PERM`:** Clears and zeroes the old-password field (`g_vault_pw1`) and refocuses it so the user can retry without re-typing the new password twice; all three password buffers are zeroed on success, deny, cancel, or timeout.
4. **Stack frame size (`-Wframe-larger-than=2048`):** All newly added kernel functions (`process_desktop_queues`, `server_set_handoff_for_pid`, `server_take_handoff`, `server_queue_handoff`, `server_queue_session`, `Wm::handoff`, etc.) stay well below 2048 bytes (handoff structs live in `kmalloc` buffers). The three pre-existing frame-size warnings in `compositor.cpp` (`tick_and_render`, `render_damage_region`, `handle_dock_click`) were untouched.

### Self-check (§2.5, §13.4 no. 5), all in `%LOCALAPPDATA%\TTOS_1-0\hosttest\wm\m7c`

- Standalone header checks (`win.h`, `wm.hpp`, `tt_ui.h`): C11 (`-Wpedantic -Wall -Wextra`) and C++20 (`-Wall -Wextra`): **PASS** (0 warnings).
- Kernel `kernel/gui/*.cpp` (`-DTTOS_RELEASE=0` and `-DTTOS_RELEASE=1`, `-Wall -Wextra -Wframe-larger-than=2048`): **PASS** (0 errors, 0 new warnings). `llvm-nm --demangle k_0_wm.o` confirms all 6 `Wm::*` symbols.
- TT-UI (`userspace/tt_ui/src/*.c`, 9 files, `-Wall -Wextra`): **PASS** (0 warnings).
- Test-link (`test_ttui_m7c.elf` calling all 16 new `ttui_*` functions, linked against TT-UI + `libttos` with `user.ld`): **PASS**, all symbols confirmed via `llvm-nm`.
- QuickJS `userspace/runtimes/quickjs/port/mod_tt_ui.c` (`-Wall -Wextra`, pragma pattern around `quickjs.h`): **PASS** (0 warnings).
- Nothing written to `build/`.
