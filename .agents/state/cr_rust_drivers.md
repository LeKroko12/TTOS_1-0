# Change Requests & Conservative Decisions – `rust_drivers`

## CR-1 (Important for Persistence §11.5): `kernel/drivers/ata.cpp` does not read from ATA disk on boot

- **File (Owner: `kernel_core`):** `kernel/drivers/ata.cpp`
- **Observation:** `Ata::init(bool stealth_mode)` allocates a zeroed PMM `ram_disk_` and detects `disk_present_` via `probe_primary_master()`, and `Ata::write_block()` mirrors writes to the ATA Primary Master via `ata_write_sectors()`. However, `Ata::read_block()` only reads from `ram_disk_`, and `Ata::init()` never loads existing blocks from the ATA disk into `ram_disk_` (`ATA_CMD_READ` / `0x20` is not implemented).
- **Impact:** On a first boot with a fresh `ttfs.img` (`--test`), TTFS v2 formats normally (`TTOS_TTFS_FORMAT reason=empty`). On subsequent reboots in normal mode (manual persistence check §11.5), `c_block_read(0, ...)` will return all zeros from the freshly allocated `ram_disk_`, causing TTFS v2 to see an empty block 0 and reformat instead of mounting the persisted volume.
- **Suggested Fix (`kernel_core`):** Implement `Ata::ata_read_sectors(uint32_t lba, uint8_t count, uint8_t* data)` (`ATA_CMD_READ = 0x20`) and preload all `BLOCK_COUNT` (256) blocks into `ram_disk_` during `Ata::init(false)` when `disk_present_` is true (never in stealth mode).

## Conservative Design Notes (§0.4.6)

1. **`ttfs_rust_change_password`:** Requires an unlocked, non-corrupt normal-mode volume (`TTOS_ERR_IO` if corrupt/uninitialized, `TTOS_ERR_PERM` in stealth mode, `TTOS_ERR_LOCKED` if locked), rejects an empty new password (`TTOS_ERR_INVAL`), verifies the old password against Block 0 and matches the unwrapped VMK against the active VMK (`TTOS_ERR_PERM` on mismatch), generates both a fresh random `kdf_salt` and fresh random `master_nonce`, and updates `sb_digest`.
2. **`ttfs_rust_lock`:** In normal mode zeroes `vmk` with volatile writes + `SeqCst` compiler fence and sets `unlocked = false`. In stealth mode remains a no-op (matching prior behavior), since stealth volumes use an ephemeral unwrapped VMK with no passphrase.
3. **`ttsb_resolve`:** Accepts both single capability bits (prompt / TT-Sec revoke) and multi-bit masks (in case `boot_selftest` grants `declared` in one call), while clamping `allow=true` to `declared & !(TTOS_CAP_NET | TTOS_CAP_FS_SYSTEM)` so `ttsb_granted()` stays a strict subset of grantable declared capabilities.
4. **TTFS v2 Superblock validation:** Rejects `kdf_iterations == 0` or `> 1_000_000`, mismatched `block_size`/`inode_count`/`kdf_id`/`tag_table_start`/`tag_table_blocks`/`data_start`, `version != 2`, or mismatched `sb_digest` as `TTOS_TTFS_CORRUPT` (without reformatting; all operations return `TTOS_ERR_IO`; `ttfs_rust_init` still returns `true`).
5. **Stack usage (§4.5.5):** All 4 KiB TTFS scratch buffers live in `.bss` inside `TtfsRuntime` (`SyncCell`), keeping Rust and `vfs.cpp` kernel stack usage well below 2 KiB per call (verified with `-Wframe-larger-than=2048`).

---

# Post-pipeline fix (M6, 2026-11-29, applied by hand after the wave)

## FIX-1: `ttnet_init` used a ~205 KiB stack frame (R13 violation) -> triple fault

- **Symptom:** `build_iso.py --test` stopped right after `TTOS_NET_OK nic=e1000 ...`;
  QEMU exited at once (`-no-reboot`). `-d int` showed #PF (write, not present) at
  `ttnet_init+0x7da` on `net_sec::STATE+0xfd8`, then #PF on the IDT -> triple fault.
- **Cause:** `st.core = NetCore::new();` materialised the ~110 KiB `NetCore`
  (capture ring 64 x 1514 B) as a stack temporary; together with the other
  temporaries the frame was `0x32000 + 0x5c8` bytes. `ttnet_init` runs on the
  64 KiB Limine boot stack (pid 0), so the inline stack probe (`movq $0,(%rsp)`
  per page) and the zero-initialisation wrote into the bootloader page tables
  below the stack and unmapped kernel pages.
- **Fix (`rust_modules/net_sec/mod.rs`):** `st.core = const { NetCore::new() };`
  (compile-time constant, copied from .rodata straight into STATE). Frame now 616 B.
- **Rule for future changes:** never assign/construct large structs (`NetCore`,
  `CaptureRing`, `Firewall`, `ScannerState`, socket buffers) by value at runtime;
  use `const { ... }` or in-place field resets. Check with
  `llvm-objdump -d libttos_rust.a` for `subq $0x...,%rsp`/`%r11` > 4 KiB.

---

# M7c (spec rev 10, package §13.3) – `rust_drivers`

## Change Requests & Foreign Dependencies

- None. All required Rev 10 ABI headers (`abi/sys.h`, `abi/syscall.h`, `userspace/libttos/include/ttos.h`) and implementations (`userspace/libttos/src/config.c`, `userspace/tt_ui/src/*.c`) were present and linked cleanly.
- FROZEN headers (`abi/kernel_rust.h`, `vfs.hpp`, `sbdb.hpp`), `Cargo.toml`, `Cargo.lock`, `.cargo/`, `vendor/` and `rust_modules/**` remain untouched.

## Rust Verification (§8 R22/R23, §13.3 Nr. 2)

1. **`ttnet_set_killswitch(false, pid)` (`rust_modules/net_sec/mod.rs:3221-3294`):** Sets `st.core.killswitch = on`, re-enables `ai_bridge` on `true -> false` transition, and unconditionally logs `TTOS_NET_KILLSWITCH on=0 by=<pid>` (and `on=1` for `true`). Matches R23 verbatim.
2. **`ttsb_resolve(pid, bit, false)` (`rust_modules/sandbox/mod.rs:454-515`):** Sets `entry.denied |= mask` and clears `entry.granted &= !mask`. Subsequent `ttsb_check(pid, bit)` skips Rule 6 (`granted`) and returns `TTSB_DENY` at Rule 7 (`denied`) for the remaining lifetime of the process without re-prompting.
3. **`ttfs_rust_change_password` & `ttfs_rust_vault_change_password` (`rust_modules/ttfs/mod.rs:1891-1987, 2216-2318`):**
   - `ttfs_rust_change_password` verifies old password + active `st.vmk`, re-wraps `st.vmk` with fresh random salt/nonce, updates `sb_digest`, zeroes key material, and keeps `st.unlocked`/`st.vmk` consistent (rejects stealth with `PERM`, locked with `LOCKED`).
   - `ttfs_rust_vault_change_password` ensures vault metadata is loaded (`check_vault_autolock` -> `ensure_vault_loaded`), unwraps vault key with `old_pw`, checks `ct_eq(&key, &st.vault_key)` if unlocked, re-wraps with fresh random salt/nonce, writes `BLOCK_JOURNAL`, zeroes key material, and preserves `st.vault_state` (works cleanly in both `LOCKED` and `UNLOCKED` states).
4. Result: No defect found in `rust_modules/`; no Rust modification or `cargo check` required.

## Conservative Design Notes (`userspace/apps/tt_settings/`)

1. **Widget budget (`TTUI_MAX_WIDGETS == 64`):** `tt_settings` creates exactly 63 widgets across the root `TTUI_TABS` and all 8 tabs, validating every `ttui_add_*` return value (`[tt_settings] FAIL widget_create` on failure).
2. **No large stack frames / no `console` cap:** All large structs (`ttos_desk_handoff_t` 4448 B, `ttos_sb_entry_t[32]` 11008 B, `ttos_ai_model_t[16]` 512 B, plus config/info structs) live in static `.bss`. All status/handoff/failure logs use `ttos_log()` exclusively (verified no `printf`/`puts`/`ttos_write` in `main.o`).
3. **1-second refresh & `Sicherheit` tab:** The 1 s `ttui_add_timer` only refreshes the active tab; on `Sicherheit`, `SB_DB_LIST` is called only on first tab activation and on `[ Aktualisieren ]` (plus after remove/clear), while the 1 s tick only polls TTFS lock state via `ttos_cfg_get` (`sysinfo`) so `sys_admin` is never re-prompted periodically.
4. **Form preservation:** On `Netzwerk` and `KI`, editable form state (IPv4 mode/inputs/checkbox and KI route selection/checkbox) is initialized once from `ttos_cfg_get()` / `ttos_ai_info()` and refreshed after successful `Uebernehmen`, not overwritten by the 1 s status timer. Model rows are only rebuilt when the `AI_MODELS` list actually changes.

## Self-Check (§2.5, §13.3 Nr. 3, `<TEMP>` = `%LOCALAPPDATA%\TTOS_1-0\hosttest\rust_drivers\m7c`)

- Compiled `userspace/apps/tt_settings/main.c` with `--target=x86_64-unknown-none-elf -std=c11 -O2 -Wall -Wextra -Werror -Wframe-larger-than=1024`: 0 warnings, 0 errors.
- Linked `tt_settings.elf` (779352 B) against real `libttos` + `libm` + `TT-UI` with `userspace/libttos/user.ld`: 0 errors; `llvm-nm` confirms `_start`, `main`, `ttos_sys_config`, `ttos_cfg_get`, `ttos_net_admin`, `ttos_desk_take_handoff`, `ttos_fs_ctl`, `ttos_sb_db_list`, `ttos_sb_db_remove`, `ttos_power`.
- Verified `main.o` has no undefined references to `printf`/`puts`/`putchar`/`ttos_write`/`fwrite`.
- Manifest Grant-Mask check (`userspace/apps/tt_settings/app.manifest`): `declared = 0x1542` (`gui|sysinfo|vault|ai|sys_admin`), `declared & 0x66f = 0x442` (exact match with §9.11 Nr. 5 & §11.3).
- Nothing written to `build/`.
