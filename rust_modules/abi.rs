// TTOS 1.0 - Shared Rust ABI definitions
// Single source of truth in Rust for kernel/include/ttos/abi/{types,fs,caps,kernel_rust}.h.

use core::cell::UnsafeCell;
use core::mem::{offset_of, size_of};
use core::sync::atomic::{compiler_fence, Ordering};

// =========================================================================
// Status & Error Codes (abi/types.h)
// =========================================================================

pub const TTOS_OK: i32 = 0;
pub const TTOS_ERR_PERM: i32 = -1;
pub const TTOS_ERR_NOENT: i32 = -2;
pub const TTOS_ERR_EXIST: i32 = -3;
pub const TTOS_ERR_NOTDIR: i32 = -4;
pub const TTOS_ERR_ISDIR: i32 = -5;
pub const TTOS_ERR_NOSPC: i32 = -6;
pub const TTOS_ERR_LOCKED: i32 = -7;
pub const TTOS_ERR_ROFS: i32 = -8;
pub const TTOS_ERR_INVAL: i32 = -9;
pub const TTOS_ERR_TOOBIG: i32 = -10;
pub const TTOS_ERR_NOTEMPTY: i32 = -11;
pub const TTOS_ERR_IO: i32 = -12;
pub const TTOS_ERR_NOMEM: i32 = -13;
pub const TTOS_ERR_BADF: i32 = -14;
pub const TTOS_ERR_FAULT: i32 = -15;
pub const TTOS_ERR_NOSYS: i32 = -16;
pub const TTOS_ERR_SRCH: i32 = -17;
pub const TTOS_ERR_LIMIT: i32 = -18;
pub const TTOS_ERR_AGAIN: i32 = -19;
pub const TTOS_ERR_TIMEOUT: i32 = -20;
pub const TTOS_ERR_NOEXEC: i32 = -21;
pub const TTOS_ERR_NAMETOOLONG: i32 = -22;

// =========================================================================
// Path & File Limits (abi/types.h)
// =========================================================================

pub const TTOS_PATH_MAX: usize = 256;
pub const TTOS_NAME_MAX: usize = 63;
pub const TTOS_FILE_MAX: usize = 48 * 1024;

// =========================================================================
// Capabilities & Sandbox Constants (abi/caps.h)
// =========================================================================

pub const TTOS_CAP_CONSOLE: u64 = 1u64 << 0;
pub const TTOS_CAP_GUI: u64 = 1u64 << 1;
pub const TTOS_CAP_FS_READ: u64 = 1u64 << 2;
pub const TTOS_CAP_FS_WRITE: u64 = 1u64 << 3;
pub const TTOS_CAP_FS_SYSTEM: u64 = 1u64 << 4;
pub const TTOS_CAP_PROC: u64 = 1u64 << 5;
pub const TTOS_CAP_SYSINFO: u64 = 1u64 << 6;
pub const TTOS_CAP_NET: u64 = 1u64 << 7;
pub const TTOS_CAP_VAULT: u64 = 1u64 << 8;

pub const TTOS_CAP_ALL_DEFINED: u64 = 0x1FF;
pub const TTOS_CAP_AUTO_GRANT: u64 = TTOS_CAP_CONSOLE | TTOS_CAP_GUI | TTOS_CAP_SYSINFO;

pub const TTSB_ALLOW: i32 = 0;
pub const TTSB_DENY: i32 = 1;
pub const TTSB_ASK: i32 = 2;

pub const TTOS_PROMPT_TIMEOUT_MS: u32 = 30_000;

// =========================================================================
// File Types & Permission Flags (abi/fs.h)
// =========================================================================

pub const TTOS_FT_NONE: u8 = 0;
pub const TTOS_FT_FILE: u8 = 1;
pub const TTOS_FT_DIR: u8 = 2;
pub const TTOS_FT_LINK: u8 = 3;
pub const TTOS_FT_APP: u8 = 4;

pub const TTOS_PERM_SYSTEM_ONLY: u32 = 0x0001;
pub const TTOS_PERM_USER_READ: u32 = 0x0002;
pub const TTOS_PERM_USER_WRITE: u32 = 0x0004;
pub const TTOS_PERM_VAULT_ENC: u32 = 0x0008;

// =========================================================================
// Shared FFI Structs (abi/kernel_rust.h)
// =========================================================================

#[repr(C)]
#[derive(Clone, Copy)]
pub struct TtfsStats {
    pub total_blocks: u64,
    pub used_blocks: u64,
    pub free_blocks: u64,
    pub inode_count: u64,
    pub used_inodes: u64,
    pub verified_reads: u64,
    pub encrypted_writes: u64,
    pub stealth_mode: bool,
    pub unlocked: bool,
    pub _pad: [u8; 6],
}

#[repr(C)]
#[derive(Clone, Copy)]
pub struct TtfsNode {
    pub inode_id: u64,
    pub parent_id: u64,
    pub file_type: u8,
    pub _pad: [u8; 3],
    pub permissions: u32,
    pub size_bytes: u64,
    pub name: [u8; 64],
}

// Compile-time ABI layout verification (size and field offsets)
const _: () = {
    assert!(size_of::<TtfsStats>() == 64);
    assert!(offset_of!(TtfsStats, total_blocks) == 0);
    assert!(offset_of!(TtfsStats, used_blocks) == 8);
    assert!(offset_of!(TtfsStats, free_blocks) == 16);
    assert!(offset_of!(TtfsStats, inode_count) == 24);
    assert!(offset_of!(TtfsStats, used_inodes) == 32);
    assert!(offset_of!(TtfsStats, verified_reads) == 40);
    assert!(offset_of!(TtfsStats, encrypted_writes) == 48);
    assert!(offset_of!(TtfsStats, stealth_mode) == 56);
    assert!(offset_of!(TtfsStats, unlocked) == 57);
    assert!(offset_of!(TtfsStats, _pad) == 58);

    assert!(size_of::<TtfsNode>() == 96);
    assert!(offset_of!(TtfsNode, inode_id) == 0);
    assert!(offset_of!(TtfsNode, parent_id) == 8);
    assert!(offset_of!(TtfsNode, file_type) == 16);
    assert!(offset_of!(TtfsNode, _pad) == 17);
    assert!(offset_of!(TtfsNode, permissions) == 20);
    assert!(offset_of!(TtfsNode, size_bytes) == 24);
    assert!(offset_of!(TtfsNode, name) == 32);
};

// =========================================================================
// Single-CPU Kernel State Container & Secure Zeroing (Rule R11)
// =========================================================================

pub struct SyncCell<T>(UnsafeCell<T>);

// Safety: TTOS M5a is single-CPU with strict mutual exclusion between pid 0
// and Ring-3 syscalls (spec §4.3 E5); IRQ handlers never call into Rust.
unsafe impl<T> Sync for SyncCell<T> {}

impl<T> SyncCell<T> {
    pub const fn new(val: T) -> Self {
        Self(UnsafeCell::new(val))
    }

    #[inline]
    pub unsafe fn get_mut(&self) -> &mut T {
        &mut *self.0.get()
    }
}

/// Overwrites sensitive key material with zeros using volatile writes so the
/// compiler cannot elide the wipe (spec §8.1 R11).
#[inline(never)]
pub fn zero_bytes(buf: &mut [u8]) {
    for byte in buf.iter_mut() {
        unsafe {
            core::ptr::write_volatile(byte, 0);
        }
    }
    compiler_fence(Ordering::SeqCst);
}
