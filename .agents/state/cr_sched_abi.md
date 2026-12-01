# CR / Notes sched_abi (M5c, spec rev 5 §13.2)

## Change requests to foreign files

1. **kernel_core (libttos): compiler runtime helper `__udivti3` missing.**
   QuickJS 2025-04-26 uses `JS_LIMB_BITS 64` on x86-64 (`quickjs.h:67`, because
   `__SIZEOF_INT128__` is defined) and divides `unsigned __int128` values in
   `js_bigint_to_string1` / `js_bigint_divrem`. clang lowers this to a call to
   `__udivti3` (compiler-rt builtin). With `-nostdlib` nothing provides it, so the
   `qjs.elf` test link fails with exactly this one undefined symbol.
   Request: libttos provides the compiler-rt division helpers `__udivti3` (and for
   completeness `__umodti3`, `__divti3`, `__modti3`) with standard compiler-rt
   semantics. sched_abi does not stub it (spec §0.4.2) and does not patch upstream.
   **Erledigt (2026-11-28):** `userspace/libttos/src/int128.c` stellt `__udivmodti4`,
   `__udivti3`, `__umodti3`, `__divmodti4`, `__divti3`, `__modti3` bereit (ohne
   128-Bit-`/`/`%`, Division durch 0 trappt). Host-Test 3 Mio. Faelle ohne Fehler,
   `qjs.elf` linkt, `build_iso.py --test` besteht.

2. **wm (`port/mod_tt_ui.c`): upstream header warnings.** `quickjs.h` (included via
   the FROZEN `qjs_port.h`) has static inline helpers that trigger
   `-Wunused-parameter` and `-Wcast-function-type-mismatch` under the QuickJS port
   flags. The sched_abi port files avoid this by including `quickjs.h` once inside
   `#pragma clang diagnostic push/ignored/pop` (in `port/qjs_internal.h`) before
   `qjs_port.h`. `mod_tt_ui.c` includes `qjs_port.h` directly and therefore still
   shows these 9 header warnings; wm can use the same pattern. (Alternative for the
   architect: put the pragma pair around `#include "quickjs.h"` in `qjs_port.h`.)

## Conservative interpretations (§0.4.6)

- The pragma pair above is not a `-Wno-...` flag; it is restricted to the upstream
  header, all port code stays checked with `-Wall -Wextra`.
- MicroPython port files show the pre-existing upstream header warnings from
  `py/pystack.h:88` and `py/bc.h:295` (`-Wunused-parameter`), unchanged since M5b
  (also in unmodified files such as `port/main.c`, `port/modtime.c`). Not changed
  to avoid any regression risk in the accepted M5b port.
- Vendoring ran offline: both archives were already in `build/downloads/`, hashes
  match `runtimes.lock` (MicroPython `a291173d...40ad`, QuickJS `2f20074c...83bf`).

---

# CR / Notes sched_abi (M6, spec rev 6 §13.2)

## Change requests to foreign files

- None new. Still open from M5c: item 2 above (wm, `port/mod_tt_ui.c` shows the
  9 upstream `quickjs.h` header warnings; all sched_abi port files are clean).

## Conservative interpretations (§0.4.6)

1. **JS module registration (§7.9 "in loader.c registrieren"):** `loader.c` knows
   the native name `"socket"` in the module normalizer (like `ttos`/`tt_ui`) and
   provides `qjs_loader_register_socket(ctx)` (creates the namespace via
   `qjs_socket_init`, registers it with `qjs_loader_register_native`). `main.c`
   calls it after `ttos`/`tt_ui`. No global `socket` is installed.
2. **JS `null` results:** `recv`, `recv_text`, `accept`, `recv_from` return `null`
   for `TIMEOUT` and also for `AGAIN` (a caller-supplied `timeout_ms = 0`).
3. **JS `close()`** is idempotent (second call is a no-op). Every other method /
   getter of a closed object throws `ttos.OSError` with `code === -14` (§7.13).
   The exported classes `TcpSocket`, `TcpServer`, `UdpSocket` exist for
   `instanceof`; calling them directly throws `TypeError`.
4. **`local_port` of ephemeral sockets** (Python `getsockname`, JS `local_port`)
   is looked up lazily via `NET_CONNS` (unique match: same pid, protocol, peer).
   0 if it cannot be determined unambiguously. Bound/listening ports are known
   directly.
5. **Receive sizes:** JS `max < 1` -> `ttos.OSError(-6 INVAL)`, `max > 8192` is
   limited to 8192 (like Python `recv`). Non-number arguments -> `TypeError`.
6. **Build scripts:** both already compile every `port/*.c`. Added an explicit
   `REQUIRED_PORT_SOURCES` check (incl. `modsocket.c` / `mod_socket.c`) so a
   missing module fails with a one-line hint instead of a late link error.
   FROZEN `build_objects` signatures unchanged.
7. **AI_ASK status after a failed request:** kill switch active or bridge not
   connected -> `NETDOWN`, otherwise (host `E <id> ERR`) -> `IO` (§4.6).
8. Kernel parts (ABI headers §10.8, IDT §4.2, E6/E7/E8, `boot_selftest(args)`,
   pre-grant without NET exclusion, `sys_net.cpp` 29-44, dispatcher) were already
   present in the working tree from the start of this wave; they were reviewed
   against §4.2-§4.6/§9.4 and re-checked (see report), no functional change.

---

# Post-pipeline fix (M6, 2026-11-29, applied by hand after the wave)

- **`port/mod_socket.c` `new_uint8_array`:** `JS_NewTypedArray(ctx, 1, &ab, ...)`
  read past the 1-element argv: upstream `js_typed_array_constructor` reads
  `argv[1]` (offset) and `argv[2]` (length) unconditionally for an ArrayBuffer.
  Garbage offset -> `RangeError: invalid offset` in `UdpSocket.recv_from`
  (selftest 32 `js_socket`). Now passes `{ ab, JS_UNDEFINED, JS_UNDEFINED }`, argc 3.
- **Open item 2 (wm, `mod_tt_ui.c` header warnings) closed 2026-11-29:** `mod_tt_ui.c`
  now includes `quickjs.h` once inside the same `#pragma clang diagnostic` pair as
  `port/qjs_internal.h`, before `qjs_port.h`.

---

# CR / Notes sched_abi (M7a, spec rev 7 §13.2)

## Open dependencies on other workers (§0.4.9)

1. **kernel_core (libttos): `ttos_clipboard_get/set/clear` fehlen noch.** `ttos.h`
   deklariert sie (§10.9), aber `userspace/libttos/src/` definiert sie zum Zeitpunkt
   der sched_abi-Selbstpruefung noch nicht. Der echte Testlink von `python.elf` und
   `qjs.elf` scheitert deshalb nur an genau diesen drei Symbolen (auch TT-UI
   `ttui_widgets.c` referenziert sie). Mit einem reinen `<TEMP>`-Shim (drei
   `int 0x80`-Wrapper nach §10.9, nicht im Repo) linken beide ELFs fehlerfrei.
   Kein Handlungsbedarf bei sched_abi, sobald kernel_core Paket §13.1 Nr. 7 liefert.

## Conservative interpretations (§0.4.6)

1. **Clipboard-Fokusregel waehrend eines offenen Prompts:** Ist fuer den laufenden
   CLIPBOARD-Aufruf bereits ein Prompt offen (`restart.prompt_cap == CLIPBOARD`),
   wird er immer ueber `require_cap` zu Ende gefuehrt, auch wenn der Prozess
   inzwischen den Fokus hat. So bleibt kein Popup ohne wartenden Aufrufer stehen.
2. **Reihenfolge der Pruefungen in CLIPBOARD:** genau nach §4.7 (op -> Zugriffsregel
   -> Puffer/Laenge). Ein ungueltiger Puffer eines Hintergrundprozesses kann also
   erst nach der Prompt-Entscheidung `FAULT` liefern.
3. **GET mit `len > 0`:** der ganze Bereich `(buf, len)` wird nach §4.5 geprueft
   (auch bei leerer Ablage), kopiert werden `min(len, size)` Byte.
4. **Initrd-Hash-Cache:** Schluessel ist der Datenzeiger + Groesse des
   Initrd-Eintrags (die Initrd ist unveraenderlich), statisch 256 Eintraege in
   `.bss` (Initrd-Grenze). Der Digest auf dem Stack von `spawn` wird nach
   `ttsb_proc_identity` genullt.
5. **`selftest_finished`:** liefert auch dann genau einmal `true`, wenn der Spawn
   des Selftests scheitert (`TTOS_USER_FAIL code=<err>` wurde geloggt, `*exit_code`
   = Fehlercode) oder der Zombie schon anderweitig abgeraeumt wurde. So schaltet
   Lauf A/B auch im Fehlerfall per `poweroff=1` aus statt zu haengen.
6. **`shutdown_all`:** kein eigener Log-Marker (nicht spezifiziert); jeder beendete
   Prozess loggt wie bisher `TTOS_PROC_EXIT pid=<n> code=-9`, ein laufender Selftest
   zusaetzlich `TTOS_USER_FAIL code=-9`.
7. **Python/JS `cap_request`:** kennt zusaetzlich das Keyword `clipboard` (Liste §9.2).
8. **JS `ttos.clipboard_set`:** akzeptiert nur Strings (sonst `TypeError`), wie die
   uebrigen String-Funktionen von `mod_ttos.c`. Python akzeptiert `str` oder Buffer
   (§7.7).
9. `spawn` hatte schon in M6 einen Stack-Frame von 2056 Byte (16-KiB-Kernel-Stack);
   durch den 32-Byte-Digest sind es jetzt 2104 Byte. Alle uebrigen geaenderten
   Funktionen bleiben unter 2 KiB (CLIPBOARD nutzt einen `kmalloc`-Puffer).

## Status 2026-11-29 (after the M7a wave)

- Open dependency 1 (`ttos_clipboard_get/set/clear` missing in libttos) is **closed**:
  kernel_core delivered `userspace/libttos/src/clipboard.c`; `python.elf`, `qjs.elf`
  and TT-UI link without shim. `build_iso.py --test` (runs A+B), `--test --stealth`
  and `--release` pass.

---

# CR / Notes sched_abi (M6b, spec rev 8 §13.2)

## Change requests to foreign files

- None. All consumers of the sched_abi headers (`main.cpp`, `vfs.cpp`, `fs_selftest.cpp`,
  libttos `ai.c`/`mapfile.c`) compile against them without changes.

## Open items

1. **Optional host test (§13.2 no. 8) not run:** there is no host C toolchain on this
   machine (clang finds no C headers, no Windows SDK, no MinGW). `python scripts/llm_ref.py
   --check` (kernel_core) passes (tokens=60 bytes=164, min_margin 0.0711). The float32 path
   is checked in the guest by `llm --selftest` (selftest 38) and `[llm-stream]` (39).

## Conservative interpretations (§0.4.6)

1. **MAP_FILE path:** normalised with `user_path` like every path syscall (relative to
   `/home`; there is no per-process cwd).
2. **AI_STREAM SUBMIT:** the timeout is validated up front (`-1` -> INVAL even if the slot
   is free), before copying the buffer.
3. **AI_ASK:** the route is fixed when the request is submitted (`RestartCtx.ai_route`); the
   `LIMIT` check (open AI_STREAM on the same route) runs only before the submit. Prompt and
   answer now always go through `kmalloc` buffers that are zero-filled before `kfree` (no
   stack staging). Route LOCAL error mapping: `ttai_request_error == NOENT` -> NOENT,
   everything else -> IO. Route HOST unchanged (kill switch / lost bridge -> NETDOWN, else IO).
4. **llm_service "STARTING at exit":** `ttai_proc_exited` already reset `local_state`, so the
   state observed on the previous poll decides. An engine reaped elsewhere (only
   `proc::shutdown_all()`) is logged as `TTOS_LLM_SERVICE exit pid=<n> code=-9`.
   Start timeout: `proc::kill` first (exit path -> `ttai_proc_exited`), then
   `ttai_local_start_failed(TIMEOUT)`; the zombie is reaped and logged on the next poll.
   After `shutdown_all()` a failed spawn is not logged (`detail::shutting_down()`).
5. **Engine MAP_FILE cache:** `llm_map` maps each file once per process (16-mapping limit,
   no unmap), so model switches in `--serve` cannot exhaust the slots. `--selftest` calls
   `ttos_map_file` directly as written in §11.4 (4 mappings in total).
6. **Engine limits beyond §7.18 no. 3:** run state budget 256 MiB and the int KV-cache size of
   upstream `malloc_run_state` (< 2^31 floats) are checked before loading ("Modell zu gross").
   Encoded token ids must lie in `[0, vocab)` (no `" "` token -> IO / "Engine-Fehler").
7. **Default model:** if `/models/default` names a model without `model.bin`, the
   alphabetical scan (case-insensitive, ties by byte order) is used.
8. **`--serve`:** `ttos_ai_serve_done(id, NULL)` is also sent after EMIT returned NOENT/TOOBIG,
   so ai_bridge returns to READY (otherwise the next TAKE would see BUSY). A failed model
   switch answers `Modell nicht gefunden`, a generation error `Engine-Fehler`. Missing
   params are resolved defensively (§7.20 defaults) although the kernel sends them resolved.
9. **CLI:** `-n` 1..1024, `-t` 0..2, `-p` 0..1 (else usage, exit 2); `-s 0` -> clock seed.
10. **Compat:** `llm_sscanf` accepts upper- and lower-case hex digits; `open` only accepts
    `O_RDONLY` and an existing non-directory path.
11. Vendoring had already been downloaded by the first (interrupted) run of this wave;
    `fetch_runtimes.py --only llama2c` / `--only models` were re-run from the cache, all
    SHA-256 values match §0.1.

---

# CR / Notes sched_abi (M7b, spec rev 9 §13.2)

## Decision (coordination with shell_ui, `cr_shell_ui.md` no. 1)

1. **`KILL` (17) deviates from §4.12 ("Cap PROC wie bisher"):** `tt_monitor` declares only
   `caps=gui,sysinfo,ai,sys_admin` (§7.4/§9.11, marker `app=tt_monitor caps=0x442` unchanged,
   no `proc`). `sys_kill` therefore checks in this order: `pid` 0 -> `PERM`, unknown -> `SRCH`,
   own child -> cap `PROC` (prompt flow, unchanged), foreign process -> **only** cap `SYS_ADMIN`
   (prompt, never stored), `PROC` is **not** required in addition; then `proc::kill` and log
   `TTOS_PROC_KILL pid=<ziel> by=<pid>`. Without a declared `sys_admin` the result stays `PERM`.
   Side effect: the pid checks now run before any cap check (a program without `proc` gets
   `SRCH` for an unknown pid instead of `PERM`).

## Change requests / notes to other workers

1. **wm (`quickjs/port/mod_tt_ui.c`, `Window.run()`):** the blocking `run()` loop waits in
   `ttui_pump()` and runs JS timers/jobs, but not the event sources of `qjs_port.h`. Promise
   sockets therefore only make progress in the main loop (`qjs_loop_run`) or after `run()`
   returns. Not a blocker for M7b (`net_async.js` and the examples use the main loop). If
   wanted later: call an equivalent of one `qjs_loop_run` step there.

## Conservative interpretations (§0.4.6)

1. **Async socket API errors:** argument errors (`TypeError`, `OSError(-9)` for `max < 1` or a
   timeout outside `-1..600000`) and calls on a closed socket (`OSError(-14)`) **throw
   synchronously** like the blocking methods ("wie recv", "danach wie bisher"). A second pending
   operation of the same direction, kernel errors, the deadline (`-20`) and `close()` (`-14`)
   **reject** the promise. `connect_async`: resolve or socket creation errors reject as well.
2. **Mixing:** a blocking `recv`/`recv_text`/`accept`/`recv_from` while a receive promise is
   pending, or `send`/`send_all` while `send_async` is pending, throws `OSError(-18)` (§7.25
   "solange nicht gleichzeitig dieselbe Richtung ansteht").
3. **`send_async`** copies the bytes when it is called (the caller may reuse the buffer); the copy
   is zeroed before `free`. Result = total byte count. **`recv*_async`** use the limits of `recv`
   (`max > 8192` is limited to 8192). EOF -> `null`.
4. **Pending operations** hold a reference to their socket object, so the finalizer never closes a
   socket under a pending promise. `close()` calls `qjs_cancel_event_sources_for(h)` before
   `NET_CLOSE`.
5. **Event sources:** ids grow monotonically (wrap to 1, never reused while in use); `kind` may be
   `SOCKET`, `WINDOW` or `AI`, `events` is masked to `IN|OUT`. `qjs_cancel_event_sources_for`
   cancels every source with that handle (literal header text). The context for cancel callbacks
   is bound once after `JS_NewContext` (`qjs_loop_bind_context`, internal, `qjs_internal.h`).
6. **Loop (`qjs_loop_run`):** before waiting, open TT-UI windows are pumped once without waiting
   (presents dirty windows, handles queued events; if anything ran, the poll does not wait). The
   wait is the minimum of the next JS timer, `ttui_next_timer_ms()`, the earliest source deadline
   and 0 if jobs are pending, capped at 600000 ms (the loop polls again). Windows (max 4) + sources
   (max 24) always fit into one `NET_POLL` (32). A failing `NET_POLL` (cannot happen with a valid
   list) sleeps 1 ms instead of spinning.
7. **REPL:** after each input line the event sources are polled once without waiting, so promise
   sockets also settle in the REPL (between lines).
8. **`cap_request` (JS and Python)** additionally knows `ai` (keyword list §9.2), besides
   `net_raw` and `sys_admin`.
9. **Python `tt_ui` key events:** `ch` is the UTF-8 string of `ev.ch`; 0, surrogates and values
   above U+10FFFF give `""`.
10. **`proc::spawn` stack frame:** the TTFS manifest buffer (1 KiB) is now a `kmalloc` buffer (freed
    right after `ttsb_proc_register`); the frame dropped from 2136 to below 2048 bytes, so every
    sched_abi function passes `-Wframe-larger-than=2048` (M7a note 9 is resolved).
11. Parts already present from the interrupted first run (FROZEN headers, `sys_netraw.cpp`,
    `sys_admin.cpp`, dispatcher 48-63, vault flow in `require_path_cap` used by every path syscall
    incl. `MAP_FILE` and `DESKTOP OPEN_PATH/LAUNCH`, `ttsb_proc_system_grant` + reduced pre-grant)
    were reviewed against §4.10-§4.14, §9.4, §9.11, §10.11 and kept unchanged. `net.h`/`sys.h`
    were compared byte by byte with the spec blocks.

## Self-check (§2.5, §13.2 no. 7), all in `%LOCALAPPDATA%\TTOS_1-0\hosttest\sched_abi\m7b`

- Headers `syscall.h`, `caps.h`, `net.h`, `sys.h`, `ai.h` alone: C11 (`-Wpedantic`) and C++20, clean.
- Kernel: every `kernel/syscall/*.cpp`, `kernel/proc/*.cpp`, `fs/initrd.cpp`, `idt.cpp` with
  `-DTTOS_RELEASE=0/1` and `-Wframe-larger-than=2048`: no warnings. Additionally a full kernel
  compile + link (`build_iso.build_kernel` into the scratch dir, incl. Rust): linked, no warnings.
- Userspace: `build_iso.build_userspace` into the scratch dir: all programs incl. `qjs.elf`,
  `python.elf`, `llm.elf`, `tt_monitor.elf`, `tt_files.elf` link. QuickJS port files
  (`loop.c`, `mod_socket.c`, `mod_ttos.c`, `main.c`) compile without warnings; MicroPython only
  shows the known upstream header warnings (`py/pystack.h:88`, `py/bc.h:295`, since M5b).
- Not run here: QEMU (`build_iso.py --test`), waits for the integration after all workers.

## M7b hand fixes after integration (2026-11-30)

1. **`sys_win_create` rejected `TTOS_WIN_F_RESIZABLE`** (`kernel/syscall/sys_win.cpp`): the old
   check `desc.flags != 0 -> INVAL` was still there, so `ttui_window_create_ex(..., TTUI_WIN_RESIZABLE)`
   failed and `tt_monitor`/`tt_files` exited with code 1 right after `TTOS_APP_OPEN` (selftest 47
   `ring3_apps FAIL`, first `--test` run). Now `(desc.flags & ~TTOS_WIN_F_RESIZABLE) != 0 -> INVAL`
   as in §6.13 no. 6; `Wm::uwin_create` already handled the flag. A 1024 x 680 x 4 surface fits
   the 16 MiB `USER_SURFACE_SLOT`.

---

# CR / Notes sched_abi (M7c, spec rev 10 §13.2)

## Delivered

- FROZEN headers verbatim after §10.12: `abi/syscall.h` (64 `SYS_CONFIG`, 65 `NET_ADMIN`,
  `COUNT` 66, header comment), `abi/sys.h` (`#include "ttos/abi/ai.h"`, rev-10 block appended
  byte for byte from the spec), `quickjs/port/qjs_port.h` (`qjs_loop_step`).
- `kernel/syscall/sys_config.cpp` (new): `sys_sys_config` (64) and `sys_net_admin` (65), wired in
  the dispatcher; `static_assert(TTOS_SYS_COUNT == 66)`, field-by-field layout asserts
  `ttos_ipcfg_t` <-> `ttnet_ipcfg_t`. The `COUNT == 64` asserts in `sys_ai.cpp`, `sys_net.cpp`,
  `sys_netraw.cpp`, `sys_admin.cpp` and `syscall.cpp` now read 66.
- `kernel/syscall/sys_admin.cpp`: `DESKTOP` ops 9-11 (`desk_list_apps`, `desk_handoff`,
  `desk_take_handoff`) with a static handoff table (§7.27).
- `syscall.hpp`/`syscall.cpp`: `VAULT_MODE_VAULT_CHANGE` (4) / `VAULT_MODE_TTFS_CHANGE` (5);
  `vault_popup` grants `VAULT` only for ACCESS/SETUP and denies it only for ACCESS, so the
  password-change modes never touch caps.
- QuickJS `loop.c`: `qjs_loop_step(ctx, max_wait_ms)`; `qjs_loop_run` is now a loop over it.
- MicroPython `modtt_ui.c`: everything of §7.31 (constants, `Window(..., resizable=False)`,
  `on_resize`, `add_list/add_tabs/add_scroll/add_menu_button/add_editor`, `popup_menu`,
  `file_dialog`, `confirm`, `input_dialog`, `Widget.set_rect/set_anchor/set_parent/
  get_selection/set_selection`, list, scroll and editor methods). New types `List`, `Scroll`,
  `Editor` (subclasses of `Widget`, exported in the module); tabs and menu buttons are plain
  `Widget`s.

## Conservative interpretations (§0.4.6)

1. **Cap order.** Always op -> arguments (incl. `copy_from_user`, FAULT) -> cap. State checks
   without arguments come after the cap: `TTFS_LOCK` asks for `sys_admin` first, then stealth
   (`PERM`) / already locked (0). `NET_ADMIN REVOKE`/`PROC_CAPS` treat the pid as an argument:
   pid 0 -> `PERM`, unknown or zombie -> `SRCH` **before** the prompt, and again after it (the
   target may have exited while the popup was open). `DESKTOP HANDOFF` checks the whole struct
   (NOENT/INVAL) before the `gui` cap.
2. **Password ops** (`TTFS_PASSWORD`, `VAULT_PASSWORD`): a popup of this syscall (restart context
   `prompt_id` + `vault_mode` 5/4) is resumed first, then the checks of §4.15 run. `LIMIT` from
   `vault_prompt_open` waits and retries (E7). Logs only after result 1.
3. **`SET_IPCFG` DHCP:** `prefix_len`/`ip`/`gateway`/`dns` are not checked for DHCP and passed to
   `ttnet_set_ipcfg` unchanged (Rust ignores them). `source` is overwritten with `SRC_USER`.
4. **`AI_MODELS`** reads `ModelStore` directly (no VFS): entries `<name>/model.bin` directly below
   `/models`, names that do not fit `ttos_ai_model_t.name` (>= 24 bytes) are skipped. Sorting and
   default as in M6b note 7 (case-insensitive, ties by byte order; `/models/default` naming a model
   without `model.bin` falls back to the first one). `LOADED` compares with
   `ttai_get_info().local_model`.
5. **`GET`:** `release` comes from the compile-time `TTOS_RELEASE` (0 if undefined).
6. **Handoff text rules:** `TERM_LINE` valid UTF-8 without bytes < 0x20; `AI_QUERY`/`AI_ANSWER`
   valid UTF-8 without NUL (newlines allowed); `SEC_SCAN` printable ASCII, no leading/trailing
   space, at most one space (`<ziel> <ports>`); `SETTINGS_TAB` exact match of the 8 names
   (case-sensitive). `AI_ANSWER.split` must additionally fall on a code point boundary
   (`text[split]` is no continuation byte). Normalisation also zeroes `_pad` and the bytes after
   the NUL of `app_id`. `params` is not validated (§7.27: checked at `AI_STREAM SUBMIT`).
7. **`LIST_APPS`:** at most `app_count()` entries (7); `RUNNING` for built-ins = a window with
   `owner_pid == 0` and the same `app_id` in `Wm::list_windows`.
8. **`TAKE_HANDOFF`:** the user range is checked before `Wm::take_handoff`, so a bad buffer never
   empties the slot. A copy fault after a successful take returns `FAULT` (handoff lost).
9. **`qjs_loop_step`:** if step 1 ran jobs or JS timers, the wait is 0 (the step returns 1 at once),
   so `Window.run()` sees windows closed by a timer/job without waiting for the next event. After
   source callbacks, newly queued jobs run in the same step. A rejected main promise ends the step
   without waiting. `max_wait_ms = -1` is still capped at `TTOS_NET_TIMEOUT_MAX` per poll (the step
   then returns 0). A nested call (from a loop callback) returns -1 without doing anything.
10. **Python `tt_ui` callbacks:** tabs `on_change(index)`, editor `on_change()` (no argument, the
    text can be 48 KiB), list/menu callbacks `fn(row|index)` (-1 = cancelled), dialogs as in
    §7.31. One-shot holders (popup menu, dialogs) live in `Window.extras` until their callback ran.
    While a window is destroyed by the finaliser (`__del__`, inside the GC sweep), by
    `mp_ttui_cleanup_all` or by a SystemExit, **no** Python callback runs (dialogs would otherwise
    call into the VM during GC/shutdown). `close()` itself runs the dialog callback (`-1`/`None`).
11. **Python selections:** code point indices are converted with the current widget text
    (input 255 B, textbox 8 KiB, editor 48 KiB); negative indices -> `OSError(-9)`, indices past
    the end are clamped. `set_parent(None|0)` = window; a parent of another window -> `OSError(-9)`.
    `add_list(columns=...)` is validated before the widget is created; `editor.get_text()` and
    `list.get_cell()` decode lossily (U+FFFD).

## Notes to other workers

1. **wm:** `kernel/gui/compositor.cpp` currently does not compile (`ttos::mm::kmalloc`/`kfree` at
   lines 3364, 3556, 3572, 3597, 3611, 4266 — the heap functions are global). Because of that the
   full kernel link of this self-check could not run (see below). Not a sched_abi file.
2. **wm (`mod_tt_ui.c`):** `qjs_loop_step` is available; `Window.run()` can switch to
   `while (open) { qjs_loop_step(ctx, -1); prune_closed_windows(); }` (§7.32). The current file
   still shows unused-function warnings for the new JS callbacks (work in progress).

## Self-check (§2.5), all in `%LOCALAPPDATA%\TTOS_1-0\hosttest\sched_abi\m7c`

- Headers `syscall.h`, `sys.h`, `ai.h`, `types.h`, `caps.h`, `net.h`, `win.h`, `proc.h`, `fs.h`
  alone: C11 `-Wpedantic` and C++20, clean.
- Kernel: all `kernel/syscall/*.cpp`, `kernel/proc/*.cpp`, `fs/initrd.cpp`, `idt.cpp` with
  `-DTTOS_RELEASE=0` and `=1`, `-Wall -Wextra -Wframe-larger-than=2048`: no warnings
  (incl. `sys_config.cpp`, `sys_admin.cpp`, `syscall.cpp`). All other kernel files that include
  `abi/sys.h` or `wm.hpp` still compile (only pre-existing frame warnings in `term_app.cpp` and
  `compositor.cpp`, not sched_abi). Full kernel link: blocked by wm note 1.
- Userspace: `build_iso.build_userspace` into the scratch dir: all 20 programs incl. `python.elf`
  and `qjs.elf` link (`llvm-nm`: `qjs_loop_step`, `qjs_loop_run` present). `modtt_ui.c` and
  `loop.c` compile without warnings; MicroPython shows only the known upstream header warnings.
  All new qstrs are in `qstrdefs.generated.h`.
- Python `tt_ui` against §7.31 (`check_pyui.py`): module constants (32), Window (16), Widget,
  List (13), Tabs, Scroll, Editor (14) methods, `resizable=False` and the keyword signatures of
  `add_list`, `add_tabs`, `add_menu_button`, `add_editor`, `sort`: all PASS.
- Not run here: QEMU (`build_iso.py --test`), waits for the integration after all workers.

## M7c hand fixes after integration (2026-11-30)

1. **Python `tt_ui` rejected keyword arguments** (`userspace/runtimes/micropython/port/modtt_ui.c`):
   `List.add_row(cells, data=0)` and `Widget.set_parent(parent, page=0)` were bound with
   `MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN` (positional only), so `lst.add_row([...], data=i)` from
   §7.31 / `ui_ext_test.py` raised `TypeError("function doesn't take keyword arguments")`
   (selftest 51 `ui_ext FAIL`, `[pyui] FAIL list`). Both now use `MP_DEFINE_CONST_FUN_OBJ_KW` +
   `mp_arg_parse_all` like `sort()`; `data=None` counts as 0. All other §7.31 methods with
   defaults (`add_list`, `add_tabs`, `add_editor`, `sort`, `Window(resizable=)`) were already KW.
2. **Python `tt_ui` subtypes did not inherit Widget methods** (`modtt_ui.c`): `Canvas`, `List`,
   `Scroll` and `Editor` set `parent = Widget`, but MicroPython's `mp_load_method_maybe`
   (py/runtime.c) searches a native type's own `locals_dict` only and walks no parents. So
   `scroll.get_value()` raised `AttributeError` (selftest 51 `[pyui] FAIL scroll`, second run);
   `editor.set_text()` etc. would have failed the same way. The bug dates back to `Canvas` (M5)
   but was never exercised. Fix: new `widget_sub_attr` attr slot on all four subtypes, looks up
   the subtype's own table first, then `ttui_py_widget_locals_dict`; stores stay unsupported.
   `parent` stays for `isinstance`/`mp_obj_is_subclass_fast`.
3. **Observation (not fixed, watch in M7d):** second `--test` run, selftest 45 `[jsasync] 3
   parallel FAIL: OSError: Zeitueberschreitung`, preceded by five `TTOS_FW_BLOCK dir=in
   proto=tcp ... src=10.0.2.2:<echo port> reason=no_socket` to five different guest ports.
   Passed in M7c run 1 and in all M7b runs. Kernel `sys_net_connect` (`to = 0` -> `AGAIN`, no
   reset) and Rust `ttnet_connect` (continuation while `Connecting`) look correct.
