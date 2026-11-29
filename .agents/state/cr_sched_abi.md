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
