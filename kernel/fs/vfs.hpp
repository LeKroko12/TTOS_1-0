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

/**
 * @brief Virtual File System (VFS) bridge over the Rust no_std TTFS engine.
 */
class Vfs {
public:
    static bool init(bool stealth_mode);
    static bool is_unlocked();
    static bool unlock(const char* password);
    static void lock();

    static TtfsStats stats();
    static uint64_t lookup_path(const char* path);
    static size_t list_dir(uint64_t dir_inode, VfsDirEntry* out_entries, size_t max_entries);
    static int64_t read_file(uint64_t inode_id, char* out_buf, size_t max_len);
    static uint64_t write_file(uint64_t dir_inode, const char* name, uint8_t file_type,
                               uint32_t perms, const char* data, size_t data_len);
};

} // namespace ttos::fs
