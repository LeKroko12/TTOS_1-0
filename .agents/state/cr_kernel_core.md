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
