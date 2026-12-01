#pragma once

#include <stddef.h>
#include <stdint.h>

namespace ttos::fs {

enum : uint8_t {
    VFS_TYPE_NONE = 0,
    VFS_TYPE_FILE = 1,
    VFS_TYPE_DIR  = 2,
    VFS_TYPE_LINK = 3,
    VFS_TYPE_APP  = 4,
};

enum : uint32_t {
    VFS_PERM_SYSTEM_ONLY = 0x0001,
    VFS_PERM_USER_READ   = 0x0002,
    VFS_PERM_USER_WRITE  = 0x0004,
    VFS_PERM_VAULT_ENC   = 0x0008,
};

struct TtfsStats {
    uint64_t total_blocks;
    uint64_t used_blocks;
    uint64_t free_blocks;
    uint64_t inode_count;
    uint64_t used_inodes;
    uint64_t verified_reads;
    uint64_t encrypted_writes;
    bool     stealth_mode;
    bool     unlocked;
};

struct VfsDirEntry {
    uint64_t inode_id;
    uint64_t parent_id;
    uint8_t  file_type;
    uint8_t  _pad[3];
    uint32_t permissions;
    uint64_t size_bytes;
    char     name[64];
};

// Path-API metadata (architecture spec §5.4). FROZEN.
struct VfsStat {
    uint64_t inode_id;     // TTFS inode, 0 for initrd entries
    uint64_t size_bytes;
    uint32_t permissions;  // VFS_PERM_*
    uint8_t  file_type;    // VFS_TYPE_*
    bool     read_only;    // initrd entry or protected node
    bool     in_initrd;    // entry of a read-only boot module (initrd or models.tar)
    uint8_t  _pad;
};

/**
 * @brief Virtual File System (VFS) bridge over the Rust no_std TTFS engine.
 *
 * Owner of the implementation: rust_drivers (kernel/fs/vfs.cpp).
 * The inode-based legacy API below stays unchanged. The path API (FROZEN,
 * spec §5.4) is what apps and syscalls use:
 *   - all `path` arguments are absolute ("/home/x.txt"); use normalize() first
 *   - "/bin/...", "/share/..." (initrd) and "/models/..." (models.tar, spec rev 8 §5.13)
 *     are served read-only from boot modules, everything else from TTFS
 *   - int results are TTOS_OK or TTOS_ERR_* (ttos/abi/types.h)
 *   - TTFS access while locked -> TTOS_ERR_LOCKED (initrd stays readable)
 */
class Vfs {
public:
    static bool init(bool stealth_mode);
    static bool is_unlocked();
    // On success also calls Sbdb::on_unlock() (spec rev 7 §8.9).
    static bool unlock(const char* password);
    // Also locks the vault (spec rev 7 §5.11).
    static void lock();

    static TtfsStats stats();
    static uint64_t lookup_path(const char* path);
    static size_t list_dir(uint64_t dir_inode, VfsDirEntry* out_entries, size_t max_entries);
    static int64_t read_file(uint64_t inode_id, char* out_buf, size_t max_len);
    static uint64_t write_file(uint64_t dir_inode, const char* name, uint8_t file_type,
                               uint32_t perms, const char* data, size_t data_len);

    // ---- Path API (spec §5.4) -------------------------------------------
    static constexpr size_t PATH_MAX = 256;          // == TTOS_PATH_MAX
    static constexpr size_t NAME_MAX = 63;           // == TTOS_NAME_MAX
    static constexpr size_t FILE_MAX = 48 * 1024;    // == TTOS_FILE_MAX

    // Joins `path` onto `cwd` (if relative), resolves ".", ".." and "//".
    // Result is absolute without trailing '/' (except "/").
    static int normalize(const char* cwd, const char* path, char* out, size_t out_cap);

    static int stat(const char* path, VfsStat* out);

    // Directories first, then case-insensitive by name. "/" additionally lists
    // bin, share and models (once each).
    static int list(const char* path, VfsDirEntry* out, size_t max, size_t* out_count);

    // Returns bytes read or TTOS_ERR_*. NUL-terminates if cap > length.
    static int64_t read_all(const char* path, char* buf, size_t cap);

    // Creates the file (parent must exist) or replaces its whole content.
    static int write_all(const char* path, const char* data, size_t len);
    static int append(const char* path, const char* data, size_t len);
    static int mkdir(const char* path);
    // File or empty directory. "/" and the top-level dirs (/system /apps /home
    // /models /tmp) are protected -> TTOS_ERR_PERM.
    static int remove(const char* path);
    static int rename(const char* from, const char* to);
    static int copy(const char* from, const char* to);   // files only

    // Zero-copy access to an initrd file (ELF loader). false if not in initrd.
    static bool initrd_file(const char* path, const uint8_t** data, uint64_t* size);

    // Zero-copy access to a file of a read-only boot module: initrd (/bin,
    // /share) or models.tar (/models), spec rev 8 §4.8, §5.4. false for TTFS
    // paths, directories and missing files. *data is an HHDM address.
    static bool module_file(const char* path, const uint8_t** data, uint64_t* size);

    static int change_password(const char* old_pw, const char* new_pw);

    // ---- Vault /home/vault (spec rev 7 §5.11) ------------------------------
    static constexpr int VAULT_NONE     = 0;   // == TTFS_VAULT_NONE
    static constexpr int VAULT_LOCKED   = 1;   // == TTFS_VAULT_LOCKED
    static constexpr int VAULT_UNLOCKED = 2;   // == TTFS_VAULT_UNLOCKED
    // VAULT_* or TTOS_ERR_LOCKED while the TTFS volume itself is locked.
    static int  vault_state();
    static int  vault_setup(const char* password);              // NONE -> UNLOCKED
    static int  vault_unlock(const char* password);             // TTOS_ERR_PERM: wrong
    static void vault_lock();
    static int  vault_change_password(const char* old_pw, const char* new_pw);

    // German message for a TTOS_ERR_* code, never nullptr.
    static const char* strerror(int err);
};

} // namespace ttos::fs
