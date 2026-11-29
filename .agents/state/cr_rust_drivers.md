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
