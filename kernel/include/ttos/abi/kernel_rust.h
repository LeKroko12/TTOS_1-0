/*
 * TTOS 1.0 - C++ <-> Rust FFI contract (kernel internal)
 *
 * FROZEN INTERFACE (owner: architect).
 *   Section A: implemented in Rust (rust_modules, owner rust_drivers), called from C++.
 *   Section B: implemented in C++ (owner kernel_core), callable from Rust.
 *
 * Rules (binding for both sides):
 *   R1  Every symbol below is defined exactly once by its owner. No weak fallbacks,
 *       no duplicate stubs in other files (a weak C++ definition would silently
 *       shadow the Rust archive member at link time).
 *   R2  Rust never receives user-space pointers. The syscall layer copies user data
 *       into kernel buffers first.
 *   R3  Strings are passed as (const uint8_t* ptr, size_t len), not NUL-terminated.
 *       Output strings are written into caller buffers (ptr, cap) and the written
 *       length is returned; Rust never NUL-terminates unless stated.
 *   R4  Rust functions never block, never allocate (no `alloc` crate) and are only
 *       called with interrupts disabled or from the single desktop thread, so no
 *       internal locking is required (single CPU, see spec §4.3).
 *   R5  Status results use the TTOS_ERR_* codes from abi/types.h (as int32_t).
 *   R6  Struct layouts below are mirrored 1:1 in rust_modules/abi.rs with
 *       #[repr(C)] and compile-time size assertions.
 */
#pragma once

#include "ttos/abi/types.h"

/* Layout-identical to ttos::fs::TtfsStats (kernel/fs/vfs.hpp). */
typedef struct ttfs_stats {
    uint64_t total_blocks;
    uint64_t used_blocks;
    uint64_t free_blocks;
    uint64_t inode_count;
    uint64_t used_inodes;
    uint64_t verified_reads;
    uint64_t encrypted_writes;
    bool     stealth_mode;
    bool     unlocked;
    uint8_t  _pad[6];
} ttfs_stats_t;
TTOS_STATIC_ASSERT(sizeof(ttfs_stats_t) == 64, "ttfs_stats_t must be 64 bytes");

/* Layout-identical to ttos::fs::VfsDirEntry (kernel/fs/vfs.hpp). */
typedef struct ttfs_node {
    uint64_t inode_id;
    uint64_t parent_id;
    uint8_t  file_type;      /* TTOS_FT_* */
    uint8_t  _pad[3];
    uint32_t permissions;    /* TTOS_PERM_* */
    uint64_t size_bytes;
    char     name[64];       /* NUL-terminated */
} ttfs_node_t;
TTOS_STATIC_ASSERT(sizeof(ttfs_node_t) == 96, "ttfs_node_t must be 96 bytes");

TTOS_EXTERN_C_BEGIN

/* ======================================================================
 * Section A - Rust exports
 * ====================================================================== */

/* --- A.1 TTFS (rust_modules/ttfs) - existing exports, signatures unchanged --- */
bool     ttfs_rust_init(bool stealth_mode, uint64_t total_blocks);
         /* NEW semantics: normal mode mounts an existing valid volume from the
          * block device (superblock magic ok) and only formats if none exists.
          * Stealth mode always formats a fresh RAM volume. */
bool     ttfs_rust_is_unlocked(void);
bool     ttfs_rust_unlock(const uint8_t* pw_ptr, size_t pw_len);
void     ttfs_rust_lock(void);
void     ttfs_rust_get_stats(ttfs_stats_t* out);
uint64_t ttfs_rust_lookup_path(const uint8_t* path_ptr, size_t path_len);   /* 0 = not found */
size_t   ttfs_rust_list_dir(uint64_t dir_inode, ttfs_node_t* out_entries, size_t max_entries);
int64_t  ttfs_rust_read_file(uint64_t inode_id, uint8_t* out_buf, size_t max_len); /* bytes or <0 */
uint64_t ttfs_rust_write_file(uint64_t dir_inode, const uint8_t* name_ptr, size_t name_len,
                              uint8_t file_type, uint32_t perms,
                              const uint8_t* data_ptr, size_t data_len);
         /* Creates a NEW node. NEW semantics: returns 0 if `name` already exists in
          * dir_inode, if dir_inode is not a directory, or on any error. */

/* --- A.2 TTFS - new exports --- */
int32_t  ttfs_rust_stat(uint64_t inode_id, ttfs_node_t* out);
uint64_t ttfs_rust_lookup_child(uint64_t dir_inode, const uint8_t* name_ptr, size_t name_len); /* 0 = none */
int32_t  ttfs_rust_overwrite(uint64_t inode_id, const uint8_t* data_ptr, size_t data_len);
         /* Replaces the whole content (frees old blocks, allocates new ones).
          * TTOS_ERR_ISDIR for directories, TTOS_ERR_TOOBIG > TTOS_FILE_MAX. */
int32_t  ttfs_rust_unlink(uint64_t inode_id);
         /* Files or EMPTY directories. Root (inode 1) -> TTOS_ERR_PERM. Freed blocks
          * are zero-filled (secure delete) before being released. */
int32_t  ttfs_rust_rename(uint64_t inode_id, uint64_t new_parent_dir,
                          const uint8_t* new_name_ptr, size_t new_name_len);
         /* Move and/or rename. TTOS_ERR_EXIST if target name exists, TTOS_ERR_INVAL
          * when moving a directory into its own subtree. */
int32_t  ttfs_rust_change_password(const uint8_t* old_ptr, size_t old_len,
                                   const uint8_t* new_ptr, size_t new_len);
         /* Re-wraps the volume master key. TTOS_ERR_PERM on wrong old password. */
bool     ttfs_rust_was_formatted(void);
         /* true if the last ttfs_rust_init created a fresh volume. */

/* --- A.3 Sandbox policy engine (rust_modules/sandbox) --- */
void     ttsb_init(void);
uint64_t ttsb_proc_register(uint32_t pid, const uint8_t* name_ptr, size_t name_len,
                            const uint8_t* manifest_ptr, size_t manifest_len);
         /* Parses the manifest (may be NULL/0 -> console only). Returns the DECLARED
          * capability mask. Auto-grant caps (abi/caps.h) are granted immediately. */
void     ttsb_proc_unregister(uint32_t pid);
int32_t  ttsb_check(uint32_t pid, uint64_t cap);        /* TTSB_ALLOW / TTSB_DENY / TTSB_ASK */
void     ttsb_resolve(uint32_t pid, uint64_t cap, bool allow);
         /* Records a user decision (prompt answer, or revoke from TT-Sec with allow=false). */
uint64_t ttsb_granted(uint32_t pid);
uint64_t ttsb_declared(uint32_t pid);
uint64_t ttsb_cap_for_path(const uint8_t* abs_path_ptr, size_t len, bool write);
         /* Required capability for a normalized absolute path:
          *   /home/vault...            -> TTOS_CAP_VAULT
          *   /system... or /models...  -> TTOS_CAP_FS_SYSTEM
          *   otherwise write           -> TTOS_CAP_FS_WRITE
          *   otherwise read            -> TTOS_CAP_FS_READ                   */
size_t   ttsb_cap_describe(uint64_t cap, uint8_t* out, size_t cap_len);
         /* Human readable German description, e.g. "Dateien in /home schreiben". */
size_t   ttsb_cap_keyword(uint64_t cap, uint8_t* out, size_t cap_len);
         /* Manifest keyword, e.g. "fs_write". */

/* --- A.4 Crypto helpers (rust_modules/crypto) --- */
void     ttcrypto_sha256(const uint8_t* data, size_t len, uint8_t out_digest[32]);

/* ======================================================================
 * Section B - C++ exports callable from Rust (owner kernel_core)
 * ====================================================================== */
bool     c_block_read(uint64_t block_idx, uint8_t* buf_4k);         /* existing (drivers/ata.cpp) */
bool     c_block_write(uint64_t block_idx, const uint8_t* buf_4k);  /* existing (drivers/ata.cpp) */
void     ttos_k_log(const uint8_t* msg_ptr, size_t msg_len);         /* serial log line "[RUST] ..." */
uint64_t ttos_k_uptime_ms(void);

TTOS_EXTERN_C_END
