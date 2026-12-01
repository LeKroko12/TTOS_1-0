# CR / Notes kernel_core (M5c, spec rev 5 §13.1)

No change requests to foreign or FROZEN files. The following conservative
interpretations were made (spec §0.4.6):

1. **exit() order (§10.7):** `exit` flushes all streams, runs the atexit
   handlers in reverse order, then flushes all streams **once more** (so data a
   handler writes into a stream is not lost) and calls `ttos_exit`. The second
   flush is a no-op when nothing is dirty.
2. **fetestexcept/feclearexcept (§10.5 "über MXCSR"):** flags are read from and
   cleared in MXCSR; additionally the x87 status word is OR-ed in / cleared
   (superset, glibc-compatible). Bits outside `FE_ALL_EXCEPT` are ignored.
3. **Initial position "a" vs. "a+":** `a` starts at the end (ftell = size), `a+`
   reads from position 0. Writes always go to the end (C semantics).
4. **fclose(stdin/stdout/stderr):** flushes only, the standard stream stays usable,
   returns 0/EOF.
5. **ungetc on file streams:** stores one push-back char without touching the
   buffer; `ftell` reports position-1, a following write/fseek drops it.
6. **Unknown TTOS_ERR_* code (< -22) → errno EIO.** strerror of an unknown positive
   errno → `ttos_strerror(-999)` ("Unbekannter Fehler"). `EPERM` maps back to PERM
   like `EACCES`.
7. **malloc/calloc/realloc** now set `errno = ENOMEM` on failure (POSIX).
8. **build_iso.py:** if `scripts/build_quickjs.py` cannot be imported, the build
   aborts with a RuntimeError message (Exit 1), same as a RuntimeError of
   `build_objects`.

Open (foreign, §0.4.9): `qjs.elf` test link in TEMP only misses `main`
(sched_abi `port/main.c` not yet present at the time of the check); every libc
symbol needed by QuickJS upstream + `mod_tt_ui.c` resolves.

---

# CR / Notes kernel_core (M6, spec rev 6 §13.1)

No change requests to foreign or FROZEN files (`ttos.h` changed only as in §10.8).
Conservative interpretations (spec §0.4.6):

1. **AI mock port (§11.2.1):** `ai_port` is chosen by binding port 0, but the socket
   is kept open as the listening socket of the mock (instead of closing and
   re-binding). QEMU connects as client (`-serial tcp:127.0.0.1:<ai_port>`), so this
   avoids a race in which another process takes the port. `in_port` is bound to 0
   and closed as specified (QEMU binds it for `hostfwd`).
2. **`make_test_limine_conf(base, stealth, echo_port)`:** new parameter `echo_port`.
   Tokens `selftest=1`, `nettest=...`, `aitest=1` already present in a base cmdline
   are removed before ` selftest=1 nettest=<p> aitest=1` is appended (no duplicates).
3. **`ttos_net_format_ipv4` with too small `cap`:** writes a truncated, still
   NUL-terminated prefix (snprintf-like) and returns the full length.
4. **E1000 TX:** besides "DD missing on a used descriptor" (`AGAIN`), `c_net_tx`
   also returns `AGAIN` if advancing TDT would make it equal to TDH (one descriptor
   always stays free, otherwise the NIC would see an empty ring).
5. **`ttai_host.BridgeSession`:** a cancelled question (`C <id>` or a newer `Q`)
   sends no further `T`/`E` frames. Reads use `select()` on a blocking socket, so
   the reader and the answer threads never change the socket timeout concurrently.
6. **errno without TTOS code** (`EAFNOSUPPORT`, `EADDRNOTAVAIL`, `ENETUNREACH`,
   `ECONNABORTED`): `strerror` returns `"Unbekannter Fehler"` (§10.5 "sonst").
7. **`nettest.elf` and new share files** are picked up by the existing generic loops
   (`userspace/apps/*`, `userspace/share/**`); `build_iso.py` only warns if
   `userspace/apps/nettest` is missing.

Open: none. All foreign files needed for the self-check (`abi/net.h`,
`kernel_rust.h` §8.4, `proc.hpp` `boot_selftest(const char*)`, Cargo workspace,
`vendor/`) were present; `cargo build --frozen` into TEMP succeeded.

---

# Post-pipeline fix (M6, 2026-11-29, applied by hand after the wave)

- **`scripts/build_iso.py` Cargo target dir:** on this Windows host an anti-virus
  folder shield (Trend Micro, protects `Documents`) denies freshly compiled Cargo
  build scripts write access (smoltcp `build.rs` -> `OUT_DIR/config.rs`:
  "Zugriff verweigert", os error 5). New helper `rust_target_dir()`: Windows ->
  `%LOCALAPPDATA%\TTOS_1-0\rust-target`, otherwise `<build>/rust` (spec §2.4);
  `TTOS_RUST_TARGET_DIR` overrides. The staticlib is still copied to
  `<build>/libttos_rust.a`.

---

# M7a wave (spec rev 7, package §13.1) - kernel_core

No change requests to foreign or FROZEN files. `ttos.h` changed only as in §10.9,
`kernel/power/power.hpp` created verbatim from §10.9.

Conservative interpretations (spec §0.4.6):

1. **NIC failure logging:** `E1000::init` / `VirtioNet::init` log their failures as
   plain warnings (`e1000: ...`, `virtio-net: ...`) without `TTOS_NET_NONE`;
   `Nic::init` logs `TTOS_NET_NONE (no supported NIC)` once when no driver came up.
   Otherwise run B (virtio only) would contain the forbidden `TTOS_NET_NONE` from
   the failed E1000 probe.
2. **IRQ sharing with the SCI:** `Idt` keeps one handler per IRQ. New internal
   `Acpi::share_sci_line(line, fn)`: if a NIC's INTx line equals `FADT.SCI_INT`,
   the NIC handler is chained behind the SCI handler instead of replacing it.
   (QEMU `pc`: SCI 9, NICs 10/11, so normally unused.)
3. **GPE0:** `Acpi::init` clears the GPE0 status bytes and disables all GPE0
   enable bits, so stray GPE sources cannot keep the level-triggered SCI asserted
   (only `PWRBTN_EN` is enabled, as specified).
4. **Shutdown step 5:** `power` calls `Sbdb::flush_if_dirty(~0ULL)` (only if TTFS is
   unlocked) instead of `Sbdb::flush()`. `flush_if_dirty` checks "DB loaded AND
   dirty (or last write failed)"; the huge `now` bypasses its 1000 ms rate limit.
   A bare `flush()` would overwrite a never-loaded DB with an empty one.
5. **Shutdown mode** (`mode=normal|stealth` in `TTOS_SHUTDOWN`, `ramdisk=` in
   `TTOS_ZERO_TRACE`) comes from `Ata::is_write_blocked()` (== stealth).
6. **E1000 method names:** `receive/transmit` renamed to `rx/tx` (spec §5.8);
   no other user existed. `c_net_*` behaviour unchanged; without a driver
   `c_net_tx` returns `INVAL` for an invalid frame, else `AGAIN` (as before).
7. **`c_net_driver(out, cap)`:** returns the number of bytes copied (== name
   length whenever `cap >= len`), with `out == NULL` the full length.
8. **Release test tokens:** a token counts as present by prefix (`selftest=0`
   also triggers `TTOS_TESTTOKEN ignored=selftest`); one warning per name.
   Test-code calls (`Vfs::unlock("ttos")`, `Sbdb::boot_selftest`,
   `proc::boot_selftest`, selftest-end check) are compiled out with
   `#if !TTOS_RELEASE` (verified with llvm-nm on the release main.o).
9. **`ip=` without a NIC** (`ttnet_set_ipcfg` -> `NETDOWN`): warning
   `Static IPv4 from cmdline not applied (err=<n>)`; `INVAL` or a syntax error ->
   `TTOS_NET_STATIC invalid ...`.
10. **TSC calibration:** PIT channel 2 one-shot (mode 0) for 10 ms, gate via port
    0x61, bounded spin; fallback `uptime_ms()*1000` without TSC / on implausible
    results. `uptime_us` avoids 128-bit division (no compiler-rt).
11. **Release smoke image:** `TTFS_IMG_SIZE` (1 MiB, = `Ata::BLOCK_COUNT` 256 x 4 KiB)
    like the other test images; §11.7 says "16 MiB wie die anderen Images", but the
    other images are 1 MiB.
12. **Release ISO** is always built with the Python ISO builder
    (`build_iso(..., force_python=True)`, §2.9 step 5), dev/test ISOs unchanged.
13. **RELEASE.txt** lines: `TTOS 1.0.0`, `kind=release`, `spec=7`,
    `build_time=<UTC ISO-8601 Z>`, `git=<hash|unknown>`, `size <file>=<bytes>` x3.
14. **CLI rules:** `--release` cannot be combined with `--run`/`--test`;
    `--no-smoke` requires `--release`; `--virtio` requires `--run`.
15. **Stop logic:** the total timeout (A 330 s / B 150 s) applies until
    `TTOS_USER_OK`/`_FAIL`; after it the 45 s power-off window applies. A QEMU exit
    whose final log already contains the trigger counts as power-off.
16. **`boot/limine.conf`** keeps its leading comment line; the three entries match
    §3.2. Test configs strip all dev tokens from base cmdlines (run B also `ip=`).

Open: none.

---

# Post-pipeline fix (M7a, 2026-11-29, applied by hand after the wave)

- **`scripts/build_iso.py` `send_monitor_powerdown`:** the release smoke failed with
  `acpi shutdown: QEMU did not power off` although the kernel path works (a manual
  QEMU run with `system_powerdown` logs `TTOS_SHUTDOWN ... reason=button` and powers
  off in ~1 s). Cause: after `sendall(b"system_powerdown\n")` the harness read one
  1 KiB chunk of the readline echo and closed the socket. On Windows, closing a TCP
  socket with unread receive data sends an RST, and QEMU dropped the rest of the
  command line before parsing it. Now the harness drains the reply until the next
  `(qemu)` prompt (= command executed, 5 s cap, a reset counts as QEMU powering off)
  and then calls `shutdown(SHUT_WR)`. Rule for future monitor/socket helpers: never
  close a socket with unread data you still depend on the peer processing.

---

# M6b wave (spec rev 8, package §13.1) - kernel_core

No change requests to foreign or FROZEN files. `ttos.h` changed verbatim per §10.10.
Conservative interpretations (§0.4.6):

1. **`ttos_ai_submit`** checks two cases on the client side before the syscall:
   `prompt == NULL && len > 0` -> `FAULT` (would crash in user space), `len >
   TTOS_AI_PROMPT_MAX` -> `TOOBIG` (same code the kernel returns). The prompt copy
   in the `malloc` buffer is wiped before `free`. `len == 0` goes to the kernel (-> `INVAL`).
2. **`ttos_ai_serve_take`** with `prompt == NULL` returns `TOOBIG` (job counts as
   taken, like `cap <= prompt_len`); the static TAKE buffer is wiped after the copy.
3. **Reference check output:** `[TTOS][PASS] llm reference: tokens=60 bytes=164
   sha256=e4e11d5c... min_margin=0.0711` (ASCII `...` instead of `…`, Windows console).
4. **Guest LLM check** runs on the log before `TTOS_USER_OK`, takes the first
   `[llm] ids=` / `[llm] text=` / `[llm-stream]` line. Text is compared only if all
   reference margins are >= 1e-3 (always the case for the pinned test).
5. **Seed line** `TTOS_AI_ROUTE route=local source=user persist=1` is checked in
   both run A modes as an ordered marker between `TTOS_USER_OK` and
   `TTOS_SBDB_SAVE ok grants=2 rules=1` (§11.3 names no mode restriction).
6. **Stealth host check:** `ai` must be 0 (there is no mock, the counter is fixed 0).
7. **Release:** `RELEASE.txt` keeps the three `size` lines of rev 7 (iso, kernel,
   initrd); `SHA256SUMS` order iso, ttos.elf, initrd.tar, models.tar, THIRD_PARTY.txt.
   "models.tar in der ISO" is verified as one sector-aligned extent with identical bytes.
8. **Models are verified first** (before any compile step) in every mode, so a hash
   mismatch aborts the build immediately; `models.tar` is built for dev, test and release.
9. **`Makefile clean`** also removes `build/models.tar`.

Self-check (nothing written to `build/`, no network):
- `clang++ -fsyntax-only kernel/main.cpp` dev and `-DTTOS_RELEASE=1`: ok, no warnings;
  also `kernel/mm/*.cpp`, `kernel/drivers/*.cpp` (without framebuffer), `kernel/power/*.cpp`.
- libttos (all `src/*.c`, `src/math/*.c`, `*.S`) compiled in `%TEMP%\ttos_kc` without
  warnings, test program calling all ten new wrappers linked with `user.ld`
  (`llvm-nm`: all `ttos_map_file`/`ttos_ai_*` present).
- `python -m py_compile scripts/build_iso.py scripts/llm_ref.py`: ok.
- `python scripts/llm_ref.py --check`: PASS (tokens=60 bytes=164 sha256=e4e11d5c,
  min_margin 0.0711, plausibility 40 tokens), < 1 s.
- Host self-test script in `%TEMP%\ttos_kc` (69 checks, 0 failures): limine.conf
  with two modules (base, test A/A-stealth/B, release), stealth tokens without
  `aitest=1`, `models.tar` built twice -> identical SHA-256, entries/modes/mtime,
  `info.txt` fields, header check (dim 0, vocab 70000 rejected), lock mismatch
  rejected, `THIRD_PARTY.txt` section order + required lines, release initrd with
  `share/THIRD_PARTY.txt` and `bin/llm.elf`, reference check from `models.tar`,
  guest check (match + 4 negative cases), marker/mandatory/forbidden lists, QEMU
  command lines (stealth without COM2), `SHA256SUMS`/`RELEASE.txt`, ISO containment.

Open (foreign, link-time dependencies §12.3): a full `build_iso.py` run needs
sched_abi's `scripts/build_llm.py`, `userspace/runtimes/llama2c/port/**` and
`app.manifest` (not present at the time of this check), `ModelStore`/`llm_service_poll`
(sched_abi) and `ttai_local_init` (rust_drivers) for the kernel link.

## M7b (spec rev 9, package §13.1) – kernel_core

Changed files: `kernel/drivers/keyboard.hpp` (FROZEN, §10.11 verbatim: `KeyEvent.cp` + comment),
`kernel/power/power.hpp` (FROZEN, comment only), `userspace/libttos/include/ttos.h` (FROZEN,
§10.11 verbatim), `kernel/drivers/keyboard.cpp`, `kernel/main.cpp` (`spec=9`),
new `userspace/libttos/src/netraw.c` (syscalls 48-61) and `src/desk.c` (62, 63),
`scripts/build_iso.py`.

Decisions / clarifications:
1. **`cp` with Ctrl:** `cp = 0` while Ctrl is held although `ch` keeps the lowercase letter
   (§5.14 "Ctrl" row wins over the `ch == cp` rule). AltGr ignores Shift (as before), Ctrl+AltGr
   behaves like Ctrl. Release (break) events carry the same `cp` as the make event.
2. The DE Latin-1 layer is computed in `emit()` (FROZEN private signatures unchanged): only when
   the ASCII translation is 0, no special key and no Ctrl (main-block keys only).
3. **`-monitor tcp:127.0.0.1:<port>,server,nowait`** verbatim as in §11.2 (QEMU 11.1 accepts the
   short form without a warning). The release smoke keeps `server=on,wait=off` (unchanged).
4. Keyboard script: `MonitorKeys` sends keys in a worker thread (the 250 ms log poll is never
   blocked); triggers only match complete serial lines; the trigger for the popups needs
   `TTOS_PROMPT_OPEN` **and** `cap=net_raw` on the same line. The result line is exactly
   `[TTOS][PASS] keys: <n> triggers fired` / `[TTOS][FAIL] keys: trigger <k> not fired`
   (`[TTOS][FAIL] monitor: <reason>` without connection); on failure extra `[TTOS]   trigger ...`
   detail lines follow. A keys FAIL fails the run after the session verdict is printed.
5. `verify_key_scripts()` runs at the start of `--test` (host model of §5.14: QEMU key ->
   scancode -> DE code point) and raises `RuntimeError` if the [kbd] keys do not produce
   `e4,f6,fc,df,c4,d6,dc,20ac,a7,b0,61,31` or the run-B keys do not type `tresor-test`.
6. Release: `RELEASE_INITRD_REQUIRED` (llm, tt_monitor, tt_files elf+manifest, THIRD_PARTY.txt)
   -> `RuntimeError` if missing; `share/js/net_async.js` excluded; `RELEASE.txt` `spec=9`.
7. `ttos_desk_take_path` with `cap < 256`: internal 256-byte buffer, truncated copy with NUL
   (also for `r <= 0`: `buf[0] = 0` if `cap > 0`), returns the raw result. `ttos_desk_launch`
   with `app_id == NULL` sends an empty id (kernel answers `NOENT`).

Self-check (nothing written to `build/`):
- `clang++ -fsyntax-only -Wall -Wextra -Wframe-larger-than=2048` `keyboard.cpp`, `main.cpp`, dev
  and `-DTTOS_RELEASE=1`: ok, no warnings (with sched_abi's new `sys.h`/`net.h`/`syscall.h`).
- libttos (`src/*.c`, `src/math/*.c`, `*.S`) compiled in
  `%LOCALAPPDATA%\TTOS_1-0\hosttest\kernel_core\m7b` without warnings; test program calling all
  23 new wrappers linked with `user.ld`, `llvm-nm`: 23/23 present.
- `python -m py_compile scripts/build_iso.py`: ok.
- Host self-test `harness_selftest.py` (same directory, no QEMU): key lists vs. §5.14, trigger
  logic on a synthetic log (order, occurrence, once, partial lines, `cap=net` ignored),
  `MonitorKeys` against a fake QEMU monitor (command order, `(qemu)` handshake, SHUT_WR, PASS
  line, missing monitor -> `FAIL monitor:`), QEMU command lines A/A-stealth/B with `-monitor`,
  timeouts 540/260, mandatory/forbidden lists of §11.3 (incl. cross-check that no mandatory line
  hits a forbidden pattern, vault popup lines allowed in run B), release exclusion and
  `RELEASE.txt spec=9`: ok.

## M7c (spec rev 10, package §13.1) – kernel_core

Changed files: `userspace/libttos/include/ttos.h` (FROZEN, §10.12 verbatim: header comment
`spec rev 10 §10`, six declarations after `ttos_fs_ctl`), new `userspace/libttos/src/config.c`,
`kernel/main.cpp` (`TTOS_BUILD kind=<dev|release> version=1.0.0 spec=10`), `scripts/build_iso.py`.
No change requests to foreign or FROZEN files.

Decisions / clarifications:
1. **Wrappers (§10.12):** `ttos_sys_config`/`ttos_net_admin` pass `op, arg, buf, len` unchanged to
   64/65. `ttos_cfg_get(out)` = `ttos_sys_config(TTOS_CFG_GET, 0, out, 48)` (a NULL `out` goes to
   the kernel, which answers `FAULT`). `ttos_desk_list_apps(out, max)` passes `len = max * 64`
   without own checks (`max = 0` -> kernel `INVAL`). `ttos_desk_handoff(NULL)` -> `TTOS_ERR_FAULT`
   without a syscall; `take_handoff` passes `len = 4448`. All return the raw result. `config.c`
   has `_Static_assert`s on 48/64/4448 bytes.
2. **`KeyTrigger`** now takes `needles: tuple[str, ...]` (a single `str` is accepted and wrapped);
   a line matches only if it contains **all** substrings, occurrence k counts only such lines. The
   old `also=` parameter is gone (no other user). `key_triggers_for_run(run, stealth)` selects
   run A normal (1-10), run A stealth (1-4, 7-10) or run B (1-4); `HostHarness` stores `stealth`.
3. **Key lists** are built from the passwords (`_password_keys`, fields separated by `tab`, final
   `ret`) and are checked verbatim against the §11.9 tables in the self-test.
4. **Host keyboard model (`de_key_cp`)** extended: modifier `ctrl` (cp = 0, §5.14), special keys
   `tab`, `f5`, `home`, `end` (cp = 0), DE `#`/`'` on 0x2B, and the full DE digit row 4-0 (the
   model knew only 1-3; `7` in `ttos-m7c`/`tresor-m7c` typed nothing; found by the self-test).
   `typed_text()` models `ret` -> `\n`, `tab` -> field separator, Ctrl/special -> nothing.
   `verify_key_scripts()` additionally checks: triggers 5/6 type `ttos`/`ttos-m7c`/`ttos-m7c` and
   `ttos-m7c`/`ttos`/`ttos`, run-B triggers 1/3/4 `tresor-test`, `tresor-test`/`tresor-m7c`/
   `tresor-m7c`, `tresor-m7c`; trigger 8 types `\n# äö`; counts 10/8/4; Esc/Alt+E/F5 positions;
   stealth list without `mode=ttfs_change`.
5. **TT-AI stream check** (`check_tt_ai_stream`, run A normal and stealth, after the LLM guest
   check): first serial line containing `[tt_ai] answer `; `error=` -> FAIL with the code; else
   strict format `route=<r> chunks=<n> bytes=<b> fnv=<8 lowercase hex>` (uppercase hex = malformed).
   Reference bytes = `ref.text` of `run_llm_reference` (= `llm_ref.REF_TEXT`, 164 bytes),
   FNV-1a-32 = `1f7c8488`. Output `[TTOS][PASS] tt_ai stream: bytes=164 fnv=1f7c8488 chunks=<n>` /
   `[TTOS][FAIL] tt_ai stream: <reason>`.
6. **Lists (§11.3):** M7c lines for both modes appended to `RUN_A_MANDATORY`, normal-only to
   `RUN_A_MANDATORY_NORMAL`, stealth-only to `RUN_A_MANDATORY_STEALTH` (`[admintest] ttfs ok` in
   both modes is a prefix of both variants), run B lines to `RUN_B_MANDATORY`, the 8 new
   forbidden strings to `FORBIDDEN_ALL`. `TTOS_PROC_EXIT … code=-9` and `TTOS_APP_EXIT id=` are not
   matched by any check (allowed). `TTOS_PROMPT ` stays forbidden in run B (the vault/password
   popups log `TTOS_VAULT_PROMPT…`).
7. Timeouts 660 s (run A, both modes) / 300 s (run B). Release: `spec=10`, required
   `bin/tt_{code,ai,settings}.{elf,manifest}`, excluded `bin/admintest.{elf,manifest}`,
   `share/python/ui_ext_test.py`, `share/js/ui_ext_test.js`.

Self-check (nothing written to `build/`, `<TEMP>` = `%LOCALAPPDATA%\TTOS_1-0\hosttest\kernel_core\m7c`):
- `clang++ -fsyntax-only -Wall -Wextra -Wframe-larger-than=2048` `kernel/main.cpp`,
  `-DTTOS_RELEASE=0` and `=1`: ok, no warnings (with sched_abi's new `syscall.h`/`sys.h`).
- libttos (`src/*.c`, `src/*.S`, `src/math/*.c`, 30 files) compiled into `<TEMP>` without warnings;
  test program `cfgtest.c` calling all six wrappers (handoff struct in `.bss`) linked with
  `user.ld`, `llvm-nm`: 6/6 present; disassembly: `ttos_desk_handoff` checks NULL, then
  syscall 62 op 10 len 0x1160 (4448).
- `python -m py_compile scripts/build_iso.py`: ok.
- `<TEMP>\harness_selftest.py` (no QEMU): multi-substring triggers (occurrence, lines with only some
  substrings, partial last line), trigger tables verbatim vs. §11.9, key texts, a broken key list
  is rejected, `MonitorKeys` against a fake QEMU monitor with a synthetic run-A-normal log
  (`[TTOS][PASS] keys: 10 triggers fired`, 68 `sendkey` in order), mandatory/forbidden lists per
  mode (all new entries, no mandatory line hits a forbidden pattern, `[tt_ai] answer route=local`
  passes, `[tt_ai] answer error=` fails, `PROC_EXIT code=-9` allowed), FNV-1a-32 test vectors,
  stream check hit + 7 negative cases (wrong fnv, bytes, route, chunks, error line, missing,
  uppercase hex), release exclusion/required lists, `RELEASE.txt spec=10`: 0 failures.

Open (foreign, §0.4.9): the full `--test`/`--release` run needs the other packages
(Selftest 49-56, `admintest`, `tt_code`/`tt_ai`/`tt_settings`, wm popups modes 4/5).

## M7c hand fixes after integration (2026-11-30)

1. **Run A normal: mandatory line `[ai-route] route=host source=default stealth=0` can never
   appear.** Rev 10 §11.4 runs selftest 52 (`admintest allow`) before 40, and `admintest allow`
   calls `SET_AI_ROUTE(g.ai_route)` without `PERSIST` (meant as a no-op restore), which sets the
   same route but `source=user`. Check 40 then logs `route=host source=user stealth=0`
   (its own assertions do not constrain `user`). There is no SYS_CONFIG op to go back to
   `source=default`, and moving 40 before 52 would mix up the kill-switch / host-bridge / LLM
   service order. Fix in `RUN_A_MANDATORY_NORMAL`: expect `source=user`. The default choice
   is still checked by the existing boot marker `TTOS_AI_ROUTE route=host source=default`.
2. **Same in stealth:** `admintest allow` sets `route=local source=user` there too, and selftest
   40 required `source=default` in stealth (`[selftest] 40 ai_route FAIL`). Selftest 40 (shell_ui,
   see `cr_shell_ui.md`) now accepts `DEFAULT` or `USER` in stealth (route must be `LOCAL`, never
   `DB`); `RUN_A_MANDATORY_STEALTH` expects `[ai-route] route=local source=user stealth=1`. The
   boot default stays covered by the stealth marker `TTOS_AI_ROUTE route=local source=default`.
