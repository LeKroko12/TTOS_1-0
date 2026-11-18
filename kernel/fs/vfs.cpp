#include "fs/vfs.hpp"
#include "drivers/ata.hpp"

extern "C" {
bool ttfs_rust_init(bool stealth_mode, uint64_t total_blocks);
bool ttfs_rust_is_unlocked();
bool ttfs_rust_unlock(const uint8_t* pw_ptr, size_t pw_len);
void ttfs_rust_lock();
void ttfs_rust_get_stats(ttos::fs::TtfsStats* out);
uint64_t ttfs_rust_lookup_path(const uint8_t* path_ptr, size_t path_len);
size_t ttfs_rust_list_dir(uint64_t dir_inode, ttos::fs::VfsDirEntry* out_entries, size_t max_entries);
int64_t ttfs_rust_read_file(uint64_t inode_id, uint8_t* out_buf, size_t max_len);
uint64_t ttfs_rust_write_file(uint64_t dir_inode, const uint8_t* name_ptr, size_t name_len,
                              uint8_t file_type, uint32_t perms,
                              const uint8_t* data_ptr, size_t data_len);
}

namespace ttos::fs {

namespace {

size_t cstr_len(const char* s) {
    if (!s) return 0;
    size_t len = 0;
    while (s[len] != '\0') {
        ++len;
    }
    return len;
}

} // namespace

bool Vfs::init(bool stealth_mode) {
    return ttfs_rust_init(stealth_mode, ttos::drivers::Ata::BLOCK_COUNT);
}

bool Vfs::is_unlocked() {
    return ttfs_rust_is_unlocked();
}

bool Vfs::unlock(const char* password) {
    size_t len = cstr_len(password);
    return ttfs_rust_unlock(reinterpret_cast<const uint8_t*>(password ? password : ""), len);
}

void Vfs::lock() {
    ttfs_rust_lock();
}

TtfsStats Vfs::stats() {
    TtfsStats st{};
    ttfs_rust_get_stats(&st);
    return st;
}

uint64_t Vfs::lookup_path(const char* path) {
    size_t len = cstr_len(path);
    return ttfs_rust_lookup_path(reinterpret_cast<const uint8_t*>(path), len);
}

size_t Vfs::list_dir(uint64_t dir_inode, VfsDirEntry* out_entries, size_t max_entries) {
    return ttfs_rust_list_dir(dir_inode, out_entries, max_entries);
}

int64_t Vfs::read_file(uint64_t inode_id, char* out_buf, size_t max_len) {
    return ttfs_rust_read_file(inode_id, reinterpret_cast<uint8_t*>(out_buf), max_len);
}

uint64_t Vfs::write_file(uint64_t dir_inode, const char* name, uint8_t file_type,
                         uint32_t perms, const char* data, size_t data_len) {
    size_t nlen = cstr_len(name);
    return ttfs_rust_write_file(dir_inode, reinterpret_cast<const uint8_t*>(name), nlen,
                                file_type, perms,
                                reinterpret_cast<const uint8_t*>(data), data_len);
}

} // namespace ttos::fs
