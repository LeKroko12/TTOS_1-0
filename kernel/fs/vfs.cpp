// TTOS 1.0 - Virtual File System (VFS) bridge over Initrd and Rust TTFS v2
// Spec §5.3, §5.4, §8.2. Sole C++ translation unit calling ttfs_rust_*.

#include "fs/vfs.hpp"
#include "fs/initrd.hpp"
#include "fs/sbdb.hpp"
#include "drivers/ata.hpp"
#include "mm/heap.hpp"
#include "ttos/abi/fs.h"
#include "ttos/abi/kernel_rust.h"
#include "ttos/abi/types.h"

static_assert(ttos::fs::Vfs::VAULT_NONE     == TTFS_VAULT_NONE,     "VAULT_NONE mismatch");
static_assert(ttos::fs::Vfs::VAULT_LOCKED   == TTFS_VAULT_LOCKED,   "VAULT_LOCKED mismatch");
static_assert(ttos::fs::Vfs::VAULT_UNLOCKED == TTFS_VAULT_UNLOCKED, "VAULT_UNLOCKED mismatch");

static_assert(ttos::fs::VFS_TYPE_NONE == TTOS_FT_NONE, "VFS_TYPE_NONE mismatch");
static_assert(ttos::fs::VFS_TYPE_FILE == TTOS_FT_FILE, "VFS_TYPE_FILE mismatch");
static_assert(ttos::fs::VFS_TYPE_DIR  == TTOS_FT_DIR,  "VFS_TYPE_DIR mismatch");
static_assert(ttos::fs::VFS_TYPE_LINK == TTOS_FT_LINK, "VFS_TYPE_LINK mismatch");
static_assert(ttos::fs::VFS_TYPE_APP  == TTOS_FT_APP,  "VFS_TYPE_APP mismatch");

static_assert(ttos::fs::VFS_PERM_SYSTEM_ONLY == TTOS_PERM_SYSTEM_ONLY, "PERM_SYSTEM_ONLY mismatch");
static_assert(ttos::fs::VFS_PERM_USER_READ   == TTOS_PERM_USER_READ,   "PERM_USER_READ mismatch");
static_assert(ttos::fs::VFS_PERM_USER_WRITE  == TTOS_PERM_USER_WRITE,  "PERM_USER_WRITE mismatch");
static_assert(ttos::fs::VFS_PERM_VAULT_ENC   == TTOS_PERM_VAULT_ENC,   "PERM_VAULT_ENC mismatch");

static_assert(sizeof(ttos::fs::TtfsStats)   == sizeof(ttfs_stats_t), "TtfsStats layout mismatch");
static_assert(sizeof(ttos::fs::VfsDirEntry) == sizeof(ttfs_node_t),  "VfsDirEntry layout mismatch");
static_assert(ttos::fs::Vfs::PATH_MAX == TTOS_PATH_MAX, "PATH_MAX mismatch");
static_assert(ttos::fs::Vfs::NAME_MAX == TTOS_NAME_MAX, "NAME_MAX mismatch");
static_assert(ttos::fs::Vfs::FILE_MAX == TTOS_FILE_MAX, "FILE_MAX mismatch");

namespace ttos::fs {

namespace {

constexpr size_t MAX_TTFS_INODES = 64;

size_t cstr_len(const char* s) {
    if (!s) return 0;
    size_t len = 0;
    while (s[len] != '\0') {
        ++len;
    }
    return len;
}

bool cstr_eq(const char* a, const char* b) {
    if (!a || !b) return false;
    size_t i = 0;
    while (a[i] != '\0' && b[i] != '\0') {
        if (a[i] != b[i]) return false;
        ++i;
    }
    return a[i] == b[i];
}

void copy_bytes(void* dst, const void* src, size_t n) {
    auto* d = static_cast<uint8_t*>(dst);
    const auto* s = static_cast<const uint8_t*>(src);
    for (size_t i = 0; i < n; ++i) {
        d[i] = s[i];
    }
}

void wipe_bytes(void* dst, size_t n) {
    volatile uint8_t* p = static_cast<volatile uint8_t*>(dst);
    for (size_t i = 0; i < n; ++i) {
        p[i] = 0;
    }
}

void copy_name_64(char (&dst)[64], const char* src) {
    size_t i = 0;
    if (src) {
        while (i < Vfs::NAME_MAX && src[i] != '\0') {
            dst[i] = src[i];
            ++i;
        }
    }
    while (i < 64) {
        dst[i] = '\0';
        ++i;
    }
}

bool str_has_slash(const char* s) {
    if (!s) return false;
    for (size_t i = 0; s[i] != '\0'; ++i) {
        if (s[i] == '/') return true;
    }
    return false;
}

char to_lower_ascii(char c) {
    if (c >= 'A' && c <= 'Z') {
        return static_cast<char>(c - 'A' + 'a');
    }
    return c;
}

int compare_name_ci(const char* a, const char* b) {
    size_t i = 0;
    while (a[i] != '\0' && b[i] != '\0') {
        char la = to_lower_ascii(a[i]);
        char lb = to_lower_ascii(b[i]);
        if (la != lb) {
            return (static_cast<unsigned char>(la) < static_cast<unsigned char>(lb)) ? -1 : 1;
        }
        ++i;
    }
    if (a[i] != b[i]) {
        return (a[i] == '\0') ? -1 : 1;
    }
    // Deterministic case-sensitive tie-breaker
    i = 0;
    while (a[i] != '\0' && b[i] != '\0') {
        if (a[i] != b[i]) {
            return (static_cast<unsigned char>(a[i]) < static_cast<unsigned char>(b[i])) ? -1 : 1;
        }
        ++i;
    }
    return 0;
}

// Directories first, then ASCII case-insensitive lexicographical order.
bool dirent_less(const VfsDirEntry& a, const VfsDirEntry& b) {
    bool a_dir = (a.file_type == VFS_TYPE_DIR);
    bool b_dir = (b.file_type == VFS_TYPE_DIR);
    if (a_dir != b_dir) {
        return a_dir;
    }
    return compare_name_ci(a.name, b.name) < 0;
}

void sort_dirents(VfsDirEntry* entries, size_t count) {
    for (size_t i = 1; i < count; ++i) {
        VfsDirEntry key = entries[i];
        size_t j = i;
        while (j > 0 && dirent_less(key, entries[j - 1])) {
            entries[j] = entries[j - 1];
            --j;
        }
        entries[j] = key;
    }
}

VfsDirEntry node_to_dirent(const ttfs_node_t& n) {
    VfsDirEntry e{};
    e.inode_id = n.inode_id;
    e.parent_id = n.parent_id;
    e.file_type = n.file_type;
    e._pad[0] = 0;
    e._pad[1] = 0;
    e._pad[2] = 0;
    e.permissions = n.permissions;
    e.size_bytes = n.size_bytes;
    copy_bytes(e.name, n.name, 64);
    e.name[63] = '\0';
    return e;
}

// Component-aware prefix match for normalized absolute paths.
bool path_matches_prefix(const char* norm_path, const char* prefix) {
    size_t plen = cstr_len(prefix);
    size_t len = cstr_len(norm_path);
    if (len < plen) return false;
    for (size_t i = 0; i < plen; ++i) {
        if (norm_path[i] != prefix[i]) return false;
    }
    return (len == plen) || (norm_path[plen] == '/');
}

// True for any normalized path strictly below /home/vault.
bool is_vault_subpath(const char* norm) {
    return path_matches_prefix(norm, "/home/vault") && !cstr_eq(norm, "/home/vault");
}

// Spec §5.3 protected paths (neither remove nor rename allowed).
bool is_protected_path(const char* norm) {
    return cstr_eq(norm, "/")
        || cstr_eq(norm, "/system")
        || cstr_eq(norm, "/apps")
        || cstr_eq(norm, "/home")
        || cstr_eq(norm, "/models")
        || cstr_eq(norm, "/tmp")
        || cstr_eq(norm, "/home/vault");
}

// Spec §5.4.2: true if first path component is a top-level initrd directory.
bool is_initrd_path(const char* norm) {
    if (!Initrd::ready() || !norm || norm[0] != '/' || norm[1] == '\0') {
        return false;
    }
    char top[Vfs::NAME_MAX + 1];
    size_t i = 0;
    while (norm[1 + i] != '\0' && norm[1 + i] != '/') {
        if (i >= Vfs::NAME_MAX) return false;
        top[i] = norm[1 + i];
        ++i;
    }
    top[i] = '\0';
    const InitrdEntry* entry = Initrd::find(top);
    return (entry != nullptr) && entry->is_dir;
}

// Spec rev 8 §5.4 Nr. 21: "/models" and everything below is served exclusively
// from ModelStore (never from TTFS), even when no models.tar module is loaded.
bool is_models_path(const char* norm) {
    return path_matches_prefix(norm, "/models");
}

// Normalizes an expected-absolute path argument for Path-API methods.
int normalize_abs(const char* path, char (&out)[Vfs::PATH_MAX]) {
    if (!path || path[0] != '/') {
        return TTOS_ERR_INVAL;
    }
    return Vfs::normalize("/", path, out, Vfs::PATH_MAX);
}

// Splits a normalized non-root absolute path into parent path and final component.
bool split_parent_base(const char* norm, char (&parent_out)[Vfs::PATH_MAX],
                       const char** base_out, size_t* base_len_out) {
    if (!norm || norm[0] != '/' || norm[1] == '\0') {
        return false;
    }
    size_t len = cstr_len(norm);
    size_t last_slash = 0;
    for (size_t i = 0; i < len; ++i) {
        if (norm[i] == '/') {
            last_slash = i;
        }
    }
    if (last_slash == 0) {
        parent_out[0] = '/';
        parent_out[1] = '\0';
    } else {
        copy_bytes(parent_out, norm, last_slash);
        parent_out[last_slash] = '\0';
    }
    *base_out = norm + last_slash + 1;
    *base_len_out = len - last_slash - 1;
    return (*base_len_out > 0) && (*base_len_out <= Vfs::NAME_MAX);
}

// Returns TTOS_OK if TTFS is unlocked, TTOS_ERR_LOCKED if locked, TTOS_ERR_IO if corrupt/unavailable.
int ttfs_ready_status() {
    if (ttfs_rust_is_unlocked()) {
        return TTOS_OK;
    }
    ttfs_node_t dummy{};
    int32_t rc = ttfs_rust_stat(1, &dummy);
    return (rc == TTOS_OK) ? TTOS_OK : static_cast<int>(rc);
}

// Walks a normalized absolute TTFS path component by component to preserve
// accurate TTOS_ERR_NOTDIR vs TTOS_ERR_NOENT vs TTOS_ERR_IO error codes.
int resolve_ttfs_path(const char* norm, uint64_t* out_ino) {
    if (!norm || norm[0] != '/') {
        return TTOS_ERR_INVAL;
    }
    int ready = ttfs_ready_status();
    if (ready != TTOS_OK) {
        return ready;
    }
    if (norm[1] == '\0') {
        *out_ino = 1;
        return TTOS_OK;
    }

    uint64_t cur = 1;
    size_t pos = 1;
    while (norm[pos] != '\0') {
        size_t start = pos;
        while (norm[pos] != '\0' && norm[pos] != '/') {
            ++pos;
        }
        size_t seg_len = pos - start;
        uint64_t next = ttfs_rust_lookup_child(
            cur, reinterpret_cast<const uint8_t*>(norm + start), seg_len);
        if (next == 0) {
            return TTOS_ERR_NOENT;
        }
        cur = next;

        if (norm[pos] == '/') {
            ++pos;
            ttfs_node_t st{};
            int32_t rc = ttfs_rust_stat(cur, &st);
            if (rc != TTOS_OK) {
                return static_cast<int>(rc);
            }
            if (st.file_type != VFS_TYPE_DIR) {
                return TTOS_ERR_NOTDIR;
            }
        }
    }

    *out_ino = cur;
    return TTOS_OK;
}

} // namespace

// =========================================================================
// Legacy Inode-Based API (unchanged signatures, TTFS v2 semantics)
// =========================================================================

bool Vfs::init(bool stealth_mode) {
    return ttfs_rust_init(stealth_mode, ttos::drivers::Ata::BLOCK_COUNT);
}

bool Vfs::is_unlocked() {
    return ttfs_rust_is_unlocked();
}

bool Vfs::unlock(const char* password) {
    size_t len = cstr_len(password);
    bool ok = ttfs_rust_unlock(reinterpret_cast<const uint8_t*>(password ? password : ""), len);
    if (ok) {
        Sbdb::on_unlock();
    }
    return ok;
}

void Vfs::lock() {
    ttfs_rust_lock();
}

TtfsStats Vfs::stats() {
    ttfs_stats_t raw{};
    ttfs_rust_get_stats(&raw);
    TtfsStats st{};
    st.total_blocks = raw.total_blocks;
    st.used_blocks = raw.used_blocks;
    st.free_blocks = raw.free_blocks;
    st.inode_count = raw.inode_count;
    st.used_inodes = raw.used_inodes;
    st.verified_reads = raw.verified_reads;
    st.encrypted_writes = raw.encrypted_writes;
    st.stealth_mode = raw.stealth_mode;
    st.unlocked = raw.unlocked;
    return st;
}

uint64_t Vfs::lookup_path(const char* path) {
    if (!path) return 0;
    size_t len = cstr_len(path);
    return ttfs_rust_lookup_path(reinterpret_cast<const uint8_t*>(path), len);
}

size_t Vfs::list_dir(uint64_t dir_inode, VfsDirEntry* out_entries, size_t max_entries) {
    if (!out_entries || max_entries == 0) {
        return 0;
    }
    size_t cap = (max_entries < MAX_TTFS_INODES) ? max_entries : MAX_TTFS_INODES;
    auto* tmp = static_cast<ttfs_node_t*>(kmalloc(cap * sizeof(ttfs_node_t)));
    if (!tmp) {
        return 0;
    }
    size_t n = ttfs_rust_list_dir(dir_inode, tmp, cap);
    for (size_t i = 0; i < n; ++i) {
        out_entries[i] = node_to_dirent(tmp[i]);
    }
    kfree(tmp);
    return n;
}

int64_t Vfs::read_file(uint64_t inode_id, char* out_buf, size_t max_len) {
    return ttfs_rust_read_file(inode_id, reinterpret_cast<uint8_t*>(out_buf), max_len);
}

uint64_t Vfs::write_file(uint64_t dir_inode, const char* name, uint8_t file_type,
                         uint32_t perms, const char* data, size_t data_len) {
    if (!name) return 0;
    size_t nlen = cstr_len(name);
    return ttfs_rust_write_file(dir_inode, reinterpret_cast<const uint8_t*>(name), nlen,
                                file_type, perms,
                                reinterpret_cast<const uint8_t*>(data), data_len);
}

// =========================================================================
// Path API (spec §5.4)
// =========================================================================

int Vfs::normalize(const char* cwd, const char* path, char* out, size_t out_cap) {
    if (!path || !out || out_cap == 0 || path[0] == '\0') {
        return TTOS_ERR_INVAL;
    }

    bool is_abs = (path[0] == '/');
    if (!is_abs && (!cwd || cwd[0] != '/')) {
        return TTOS_ERR_INVAL;
    }

    // Compact segment table (128 * 4 B = 512 B on stack)
    struct SegRef {
        uint16_t start;
        uint8_t  len;
        uint8_t  from_cwd;
    };
    constexpr size_t MAX_SEGS = 128;
    SegRef segs[MAX_SEGS];
    size_t depth = 0;

    auto push_from = [&](const char* src, uint8_t from_cwd) -> int {
        size_t pos = 0;
        while (src[pos] != '\0') {
            while (src[pos] == '/') {
                ++pos;
            }
            if (src[pos] == '\0') {
                break;
            }
            size_t start = pos;
            while (src[pos] != '\0' && src[pos] != '/') {
                ++pos;
            }
            size_t seg_len = pos - start;
            if (seg_len == 1 && src[start] == '.') {
                continue;
            }
            if (seg_len == 2 && src[start] == '.' && src[start + 1] == '.') {
                if (depth > 0) {
                    --depth;
                }
                continue;
            }
            if (seg_len > NAME_MAX) {
                return TTOS_ERR_NAMETOOLONG;
            }
            if (depth >= MAX_SEGS || start > 0xFFFFu) {
                return TTOS_ERR_NAMETOOLONG;
            }
            segs[depth].start = static_cast<uint16_t>(start);
            segs[depth].len = static_cast<uint8_t>(seg_len);
            segs[depth].from_cwd = from_cwd;
            ++depth;
        }
        return TTOS_OK;
    };

    if (!is_abs) {
        int rc = push_from(cwd, 1);
        if (rc != TTOS_OK) return rc;
    }
    {
        int rc = push_from(path, 0);
        if (rc != TTOS_OK) return rc;
    }

    // Build into temporary buffer first so out may alias cwd or path safely
    char tmp[PATH_MAX];
    size_t total_len = 0;
    if (depth == 0) {
        tmp[0] = '/';
        tmp[1] = '\0';
        total_len = 1;
    } else {
        for (size_t i = 0; i < depth; ++i) {
            if (total_len + 1 + segs[i].len >= PATH_MAX) {
                return TTOS_ERR_NAMETOOLONG;
            }
            tmp[total_len++] = '/';
            const char* base = segs[i].from_cwd ? cwd : path;
            copy_bytes(tmp + total_len, base + segs[i].start, segs[i].len);
            total_len += segs[i].len;
        }
        tmp[total_len] = '\0';
    }

    if (total_len + 1 > out_cap) {
        return TTOS_ERR_NAMETOOLONG;
    }
    copy_bytes(out, tmp, total_len + 1);
    return TTOS_OK;
}

int Vfs::stat(const char* path, VfsStat* out) {
    if (!out) {
        return TTOS_ERR_INVAL;
    }
    char norm[PATH_MAX];
    int rc = normalize_abs(path, norm);
    if (rc != TTOS_OK) {
        return rc;
    }

    // Spec §5.4.4: stat("/") always succeeds, even while TTFS is locked
    if (cstr_eq(norm, "/")) {
        out->inode_id = 1;
        out->size_bytes = 0;
        out->permissions = VFS_PERM_USER_READ;
        out->file_type = VFS_TYPE_DIR;
        out->read_only = true;
        out->in_initrd = false;
        out->_pad = 0;
        return TTOS_OK;
    }

    if (is_initrd_path(norm)) {
        const InitrdEntry* entry = Initrd::find(norm + 1);
        if (!entry) {
            return TTOS_ERR_NOENT;
        }
        out->inode_id = 0;
        out->size_bytes = entry->is_dir ? 0 : entry->size;
        out->permissions = VFS_PERM_USER_READ;
        out->file_type = entry->is_dir ? VFS_TYPE_DIR : VFS_TYPE_FILE;
        out->read_only = true;
        out->in_initrd = true;
        out->_pad = 0;
        return TTOS_OK;
    }

    if (is_models_path(norm)) {
        if (cstr_eq(norm, "/models")) {
            out->inode_id = 0;
            out->size_bytes = 0;
            out->permissions = VFS_PERM_USER_READ;
            out->file_type = VFS_TYPE_DIR;
            out->read_only = true;
            out->in_initrd = true;
            out->_pad = 0;
            return TTOS_OK;
        }
        if (!ModelStore::ready()) {
            return TTOS_ERR_NOENT;
        }
        const InitrdEntry* entry = ModelStore::find(norm + 8);
        if (!entry) {
            return TTOS_ERR_NOENT;
        }
        out->inode_id = 0;
        out->size_bytes = entry->is_dir ? 0 : entry->size;
        out->permissions = VFS_PERM_USER_READ;
        out->file_type = entry->is_dir ? VFS_TYPE_DIR : VFS_TYPE_FILE;
        out->read_only = true;
        out->in_initrd = true;
        out->_pad = 0;
        return TTOS_OK;
    }

    uint64_t ino = 0;
    rc = resolve_ttfs_path(norm, &ino);
    if (rc != TTOS_OK) {
        return rc;
    }

    ttfs_node_t node{};
    int32_t s_rc = ttfs_rust_stat(ino, &node);
    if (s_rc != TTOS_OK) {
        return static_cast<int>(s_rc);
    }

    out->inode_id = node.inode_id;
    out->size_bytes = node.size_bytes;
    out->permissions = node.permissions;
    out->file_type = node.file_type;
    out->read_only = is_protected_path(norm) || ((node.permissions & VFS_PERM_SYSTEM_ONLY) != 0);
    out->in_initrd = false;
    out->_pad = 0;
    return TTOS_OK;
}

int Vfs::list(const char* path, VfsDirEntry* out, size_t max, size_t* out_count) {
    if (!out_count || (!out && max > 0)) {
        return TTOS_ERR_INVAL;
    }
    *out_count = 0;

    char norm[PATH_MAX];
    int rc = normalize_abs(path, norm);
    if (rc != TTOS_OK) {
        return rc;
    }

    // Case 1: Root "/" -> union of top-level initrd dirs and TTFS root (initrd wins)
    if (cstr_eq(norm, "/")) {
        size_t initrd_top_count = 0;
        if (Initrd::ready()) {
            size_t cnt = Initrd::count();
            for (size_t i = 0; i < cnt; ++i) {
                const InitrdEntry* e = Initrd::at(i);
                if (e && e->path && e->path[0] != '\0' && e->is_dir && !str_has_slash(e->path)) {
                    ++initrd_top_count;
                }
            }
        }

        bool ttfs_open = ttfs_rust_is_unlocked();
        size_t cap = initrd_top_count + 1 + (ttfs_open ? MAX_TTFS_INODES : 0);

        auto* all = static_cast<VfsDirEntry*>(kmalloc(cap * sizeof(VfsDirEntry)));
        if (!all) {
            return TTOS_ERR_NOMEM;
        }

        size_t total = 0;
        if (Initrd::ready()) {
            size_t cnt = Initrd::count();
            for (size_t i = 0; i < cnt; ++i) {
                const InitrdEntry* e = Initrd::at(i);
                if (!e || !e->path || e->path[0] == '\0' || !e->is_dir || str_has_slash(e->path)) {
                    continue;
                }
                // Deduplicate just in case initrd has duplicate dir records
                bool dup = false;
                for (size_t k = 0; k < total; ++k) {
                    if (cstr_eq(all[k].name, e->path)) {
                        dup = true;
                        break;
                    }
                }
                if (dup || total >= cap) continue;

                VfsDirEntry item{};
                item.inode_id = 0;
                item.parent_id = 1;
                item.file_type = VFS_TYPE_DIR;
                item.permissions = VFS_PERM_USER_READ;
                item.size_bytes = 0;
                copy_name_64(item.name, e->path);
                all[total++] = item;
            }
        }

        // Spec rev 8 §5.4 Nr. 23: "/" always lists "models" once (shadowing TTFS /models)
        {
            bool has_models = false;
            for (size_t k = 0; k < total; ++k) {
                if (cstr_eq(all[k].name, "models")) {
                    has_models = true;
                    break;
                }
            }
            if (!has_models && total < cap) {
                VfsDirEntry item{};
                item.inode_id = 0;
                item.parent_id = 1;
                item.file_type = VFS_TYPE_DIR;
                item.permissions = VFS_PERM_USER_READ;
                item.size_bytes = 0;
                copy_name_64(item.name, "models");
                all[total++] = item;
            }
        }

        if (ttfs_open) {
            auto* nodes = static_cast<ttfs_node_t*>(kmalloc(MAX_TTFS_INODES * sizeof(ttfs_node_t)));
            if (!nodes) {
                kfree(all);
                return TTOS_ERR_NOMEM;
            }
            size_t ttfs_n = ttfs_rust_list_dir(1, nodes, MAX_TTFS_INODES);
            for (size_t i = 0; i < ttfs_n; ++i) {
                VfsDirEntry item = node_to_dirent(nodes[i]);
                // Initrd takes precedence on name collision
                bool shadowed = false;
                for (size_t k = 0; k < total; ++k) {
                    if (cstr_eq(all[k].name, item.name)) {
                        shadowed = true;
                        break;
                    }
                }
                if (!shadowed && total < cap) {
                    all[total++] = item;
                }
            }
            kfree(nodes);
        }

        sort_dirents(all, total);
        size_t to_copy = (total < max) ? total : max;
        for (size_t i = 0; i < to_copy; ++i) {
            out[i] = all[i];
        }
        *out_count = to_copy;
        kfree(all);
        return TTOS_OK;
    }

    // Case 2: Initrd directory
    if (is_initrd_path(norm)) {
        const char* rel = norm + 1;
        const InitrdEntry* dir = Initrd::find(rel);
        if (!dir) {
            return TTOS_ERR_NOENT;
        }
        if (!dir->is_dir) {
            return TTOS_ERR_NOTDIR;
        }

        size_t rel_len = cstr_len(rel);
        size_t cnt = Initrd::count();
        size_t child_count = 0;
        for (size_t i = 0; i < cnt; ++i) {
            const InitrdEntry* e = Initrd::at(i);
            if (!e || !e->path) continue;
            size_t elen = cstr_len(e->path);
            if (elen <= rel_len + 1 || e->path[rel_len] != '/') continue;
            bool match = true;
            for (size_t k = 0; k < rel_len; ++k) {
                if (e->path[k] != rel[k]) {
                    match = false;
                    break;
                }
            }
            if (!match) continue;
            const char* child_name = e->path + rel_len + 1;
            if (child_name[0] != '\0' && !str_has_slash(child_name)) {
                ++child_count;
            }
        }

        if (child_count == 0) {
            *out_count = 0;
            return TTOS_OK;
        }

        auto* all = static_cast<VfsDirEntry*>(kmalloc(child_count * sizeof(VfsDirEntry)));
        if (!all) {
            return TTOS_ERR_NOMEM;
        }

        size_t total = 0;
        for (size_t i = 0; i < cnt && total < child_count; ++i) {
            const InitrdEntry* e = Initrd::at(i);
            if (!e || !e->path) continue;
            size_t elen = cstr_len(e->path);
            if (elen <= rel_len + 1 || e->path[rel_len] != '/') continue;
            bool match = true;
            for (size_t k = 0; k < rel_len; ++k) {
                if (e->path[k] != rel[k]) {
                    match = false;
                    break;
                }
            }
            if (!match) continue;
            const char* child_name = e->path + rel_len + 1;
            if (child_name[0] == '\0' || str_has_slash(child_name)) continue;

            VfsDirEntry item{};
            item.inode_id = 0;
            item.parent_id = 0;
            item.file_type = e->is_dir ? VFS_TYPE_DIR : VFS_TYPE_FILE;
            item.permissions = VFS_PERM_USER_READ;
            item.size_bytes = e->is_dir ? 0 : e->size;
            copy_name_64(item.name, child_name);
            all[total++] = item;
        }

        sort_dirents(all, total);
        size_t to_copy = (total < max) ? total : max;
        for (size_t i = 0; i < to_copy; ++i) {
            out[i] = all[i];
        }
        *out_count = to_copy;
        kfree(all);
        return TTOS_OK;
    }

    // Case 2b: ModelStore directory ("/models" or "/models/...")
    if (is_models_path(norm)) {
        const bool is_models_root = cstr_eq(norm, "/models");
        if (!ModelStore::ready()) {
            if (is_models_root) {
                *out_count = 0;
                return TTOS_OK;
            }
            return TTOS_ERR_NOENT;
        }

        const char* rel = is_models_root ? "" : (norm + 8);
        size_t rel_len = cstr_len(rel);
        if (!is_models_root) {
            const InitrdEntry* dir = ModelStore::find(rel);
            if (!dir) {
                return TTOS_ERR_NOENT;
            }
            if (!dir->is_dir) {
                return TTOS_ERR_NOTDIR;
            }
        }

        size_t cnt = ModelStore::count();
        size_t child_count = 0;
        for (size_t i = 0; i < cnt; ++i) {
            const InitrdEntry* e = ModelStore::at(i);
            if (!e || !e->path || e->path[0] == '\0') continue;
            const char* child_name = nullptr;
            if (is_models_root) {
                if (!str_has_slash(e->path)) {
                    child_name = e->path;
                }
            } else {
                size_t elen = cstr_len(e->path);
                if (elen > rel_len + 1 && e->path[rel_len] == '/') {
                    bool match = true;
                    for (size_t k = 0; k < rel_len; ++k) {
                        if (e->path[k] != rel[k]) {
                            match = false;
                            break;
                        }
                    }
                    if (match) {
                        const char* cand = e->path + rel_len + 1;
                        if (cand[0] != '\0' && !str_has_slash(cand)) {
                            child_name = cand;
                        }
                    }
                }
            }
            if (child_name) {
                ++child_count;
            }
        }

        if (child_count == 0) {
            *out_count = 0;
            return TTOS_OK;
        }

        auto* all = static_cast<VfsDirEntry*>(kmalloc(child_count * sizeof(VfsDirEntry)));
        if (!all) {
            return TTOS_ERR_NOMEM;
        }

        size_t total = 0;
        for (size_t i = 0; i < cnt && total < child_count; ++i) {
            const InitrdEntry* e = ModelStore::at(i);
            if (!e || !e->path || e->path[0] == '\0') continue;
            const char* child_name = nullptr;
            if (is_models_root) {
                if (!str_has_slash(e->path)) {
                    child_name = e->path;
                }
            } else {
                size_t elen = cstr_len(e->path);
                if (elen > rel_len + 1 && e->path[rel_len] == '/') {
                    bool match = true;
                    for (size_t k = 0; k < rel_len; ++k) {
                        if (e->path[k] != rel[k]) {
                            match = false;
                            break;
                        }
                    }
                    if (match) {
                        const char* cand = e->path + rel_len + 1;
                        if (cand[0] != '\0' && !str_has_slash(cand)) {
                            child_name = cand;
                        }
                    }
                }
            }
            if (!child_name) continue;

            bool dup = false;
            for (size_t k = 0; k < total; ++k) {
                if (cstr_eq(all[k].name, child_name)) {
                    dup = true;
                    break;
                }
            }
            if (dup) continue;

            VfsDirEntry item{};
            item.inode_id = 0;
            item.parent_id = 0;
            item.file_type = e->is_dir ? VFS_TYPE_DIR : VFS_TYPE_FILE;
            item.permissions = VFS_PERM_USER_READ;
            item.size_bytes = e->is_dir ? 0 : e->size;
            copy_name_64(item.name, child_name);
            all[total++] = item;
        }

        sort_dirents(all, total);
        size_t to_copy = (total < max) ? total : max;
        for (size_t i = 0; i < to_copy; ++i) {
            out[i] = all[i];
        }
        *out_count = to_copy;
        kfree(all);
        return TTOS_OK;
    }

    // Case 3: TTFS directory
    uint64_t ino = 0;
    rc = resolve_ttfs_path(norm, &ino);
    if (rc != TTOS_OK) {
        return rc;
    }

    ttfs_node_t dir_node{};
    int32_t s_rc = ttfs_rust_stat(ino, &dir_node);
    if (s_rc != TTOS_OK) {
        return static_cast<int>(s_rc);
    }
    if (dir_node.file_type != VFS_TYPE_DIR) {
        return TTOS_ERR_NOTDIR;
    }

    auto* nodes = static_cast<ttfs_node_t*>(kmalloc(MAX_TTFS_INODES * sizeof(ttfs_node_t)));
    if (!nodes) {
        return TTOS_ERR_NOMEM;
    }
    size_t n = ttfs_rust_list_dir(ino, nodes, MAX_TTFS_INODES);
    if (n == 0) {
        kfree(nodes);
        *out_count = 0;
        return TTOS_OK;
    }

    auto* all = static_cast<VfsDirEntry*>(kmalloc(n * sizeof(VfsDirEntry)));
    if (!all) {
        kfree(nodes);
        return TTOS_ERR_NOMEM;
    }
    for (size_t i = 0; i < n; ++i) {
        all[i] = node_to_dirent(nodes[i]);
    }
    kfree(nodes);

    sort_dirents(all, n);
    size_t to_copy = (n < max) ? n : max;
    for (size_t i = 0; i < to_copy; ++i) {
        out[i] = all[i];
    }
    *out_count = to_copy;
    kfree(all);
    return TTOS_OK;
}

int64_t Vfs::read_all(const char* path, char* buf, size_t cap) {
    if (!buf && cap > 0) {
        return TTOS_ERR_INVAL;
    }
    char norm[PATH_MAX];
    int rc = normalize_abs(path, norm);
    if (rc != TTOS_OK) {
        return rc;
    }
    if (cstr_eq(norm, "/")) {
        return TTOS_ERR_ISDIR;
    }

    if (is_initrd_path(norm)) {
        const InitrdEntry* entry = Initrd::find(norm + 1);
        if (!entry) {
            return TTOS_ERR_NOENT;
        }
        if (entry->is_dir) {
            return TTOS_ERR_ISDIR;
        }
        if (entry->size > cap) {
            return TTOS_ERR_TOOBIG;
        }
        if (entry->size > 0 && entry->data) {
            copy_bytes(buf, entry->data, static_cast<size_t>(entry->size));
        }
        if (cap > entry->size) {
            buf[entry->size] = '\0';
        }
        return static_cast<int64_t>(entry->size);
    }

    if (is_models_path(norm)) {
        if (cstr_eq(norm, "/models")) {
            return TTOS_ERR_ISDIR;
        }
        if (!ModelStore::ready()) {
            return TTOS_ERR_NOENT;
        }
        const InitrdEntry* entry = ModelStore::find(norm + 8);
        if (!entry) {
            return TTOS_ERR_NOENT;
        }
        if (entry->is_dir) {
            return TTOS_ERR_ISDIR;
        }
        if (entry->size > cap) {
            return TTOS_ERR_TOOBIG;
        }
        if (entry->size > 0 && entry->data) {
            copy_bytes(buf, entry->data, static_cast<size_t>(entry->size));
        }
        if (cap > entry->size) {
            buf[entry->size] = '\0';
        }
        return static_cast<int64_t>(entry->size);
    }

    uint64_t ino = 0;
    rc = resolve_ttfs_path(norm, &ino);
    if (rc != TTOS_OK) {
        return rc;
    }

    ttfs_node_t node{};
    int32_t s_rc = ttfs_rust_stat(ino, &node);
    if (s_rc != TTOS_OK) {
        return s_rc;
    }
    if (node.file_type == VFS_TYPE_DIR) {
        return TTOS_ERR_ISDIR;
    }
    // Spec rev 7 §5.4 Nr. 20: locked vault blocks read_all for vault files
    if (((node.permissions & VFS_PERM_VAULT_ENC) != 0 || is_vault_subpath(norm))
        && ttfs_rust_vault_state() == TTFS_VAULT_LOCKED) {
        return TTOS_ERR_LOCKED;
    }
    if (node.size_bytes > cap) {
        return TTOS_ERR_TOOBIG;
    }
    if (node.size_bytes == 0) {
        if (cap > 0) {
            buf[0] = '\0';
        }
        return 0;
    }

    int64_t rd = ttfs_rust_read_file(
        ino, reinterpret_cast<uint8_t*>(buf), static_cast<size_t>(node.size_bytes));
    if (rd < 0) {
        return rd;
    }
    if (cap > static_cast<size_t>(rd)) {
        buf[rd] = '\0';
    }
    return rd;
}

int Vfs::write_all(const char* path, const char* data, size_t len) {
    if (!data && len > 0) {
        return TTOS_ERR_INVAL;
    }
    if (len > FILE_MAX) {
        return TTOS_ERR_TOOBIG;
    }

    char norm[PATH_MAX];
    int rc = normalize_abs(path, norm);
    if (rc != TTOS_OK) {
        return rc;
    }
    if (cstr_eq(norm, "/")) {
        return TTOS_ERR_ISDIR;
    }
    if (is_initrd_path(norm) || is_models_path(norm)) {
        return TTOS_ERR_ROFS;
    }

    int ready = ttfs_ready_status();
    if (ready != TTOS_OK) {
        return ready;
    }

    // Spec rev 7 §5.4 Nr. 20: locked vault blocks write_all for files below /home/vault
    if (is_vault_subpath(norm)) {
        int32_t vstate = ttfs_rust_vault_state();
        if (vstate == TTFS_VAULT_LOCKED) {
            return TTOS_ERR_LOCKED;
        }
        if (vstate == TTFS_VAULT_UNLOCKED && len > FILE_MAX - TTFS_VAULT_SEAL_OVERHEAD) {
            return TTOS_ERR_TOOBIG;
        }
    }

    char parent_path[PATH_MAX];
    const char* base = nullptr;
    size_t base_len = 0;
    if (!split_parent_base(norm, parent_path, &base, &base_len)) {
        return TTOS_ERR_INVAL;
    }

    uint64_t parent_ino = 0;
    rc = resolve_ttfs_path(parent_path, &parent_ino);
    if (rc != TTOS_OK) {
        return rc;
    }

    ttfs_node_t parent_node{};
    int32_t s_rc = ttfs_rust_stat(parent_ino, &parent_node);
    if (s_rc != TTOS_OK) {
        return static_cast<int>(s_rc);
    }
    if (parent_node.file_type != VFS_TYPE_DIR) {
        return TTOS_ERR_NOTDIR;
    }

    uint64_t existing = ttfs_rust_lookup_child(
        parent_ino, reinterpret_cast<const uint8_t*>(base), base_len);
    if (existing != 0) {
        return static_cast<int>(
            ttfs_rust_overwrite(existing, reinterpret_cast<const uint8_t*>(data), len));
    }

    uint32_t perms = VFS_PERM_USER_READ | VFS_PERM_USER_WRITE;
    if (path_matches_prefix(norm, "/home/vault")) {
        perms |= VFS_PERM_VAULT_ENC;
    }

    uint64_t created = ttfs_rust_write_file(
        parent_ino,
        reinterpret_cast<const uint8_t*>(base),
        base_len,
        VFS_TYPE_FILE,
        perms,
        reinterpret_cast<const uint8_t*>(data),
        len);
    if (created == 0) {
        int post = ttfs_ready_status();
        return (post != TTOS_OK) ? post : TTOS_ERR_NOSPC;
    }
    return TTOS_OK;
}

int Vfs::append(const char* path, const char* data, size_t len) {
    if (!data && len > 0) {
        return TTOS_ERR_INVAL;
    }
    if (len > FILE_MAX) {
        return TTOS_ERR_TOOBIG;
    }

    char norm[PATH_MAX];
    int rc = normalize_abs(path, norm);
    if (rc != TTOS_OK) {
        return rc;
    }
    if (cstr_eq(norm, "/")) {
        return TTOS_ERR_ISDIR;
    }
    if (is_initrd_path(norm) || is_models_path(norm)) {
        return TTOS_ERR_ROFS;
    }

    int ready = ttfs_ready_status();
    if (ready != TTOS_OK) {
        return ready;
    }

    // Spec rev 7 §5.4 Nr. 20: locked vault blocks append for files below /home/vault
    if (is_vault_subpath(norm) && ttfs_rust_vault_state() == TTFS_VAULT_LOCKED) {
        return TTOS_ERR_LOCKED;
    }

    VfsStat st{};
    int s_rc = Vfs::stat(norm, &st);
    if (s_rc == TTOS_ERR_NOENT) {
        return Vfs::write_all(norm, data, len);
    }
    if (s_rc != TTOS_OK) {
        return s_rc;
    }
    if (st.file_type == VFS_TYPE_DIR) {
        return TTOS_ERR_ISDIR;
    }
    if (st.size_bytes > FILE_MAX || len > FILE_MAX - st.size_bytes) {
        return TTOS_ERR_TOOBIG;
    }

    size_t existing_len = static_cast<size_t>(st.size_bytes);
    size_t total = existing_len + len;
    if (total == 0) {
        return TTOS_OK;
    }

    auto* buf = static_cast<char*>(kmalloc(total));
    if (!buf) {
        return TTOS_ERR_NOMEM;
    }

    if (existing_len > 0) {
        int64_t rd = Vfs::read_all(norm, buf, existing_len);
        if (rd < 0) {
            kfree(buf);
            return static_cast<int>(rd);
        }
    }
    if (len > 0) {
        copy_bytes(buf + existing_len, data, len);
    }

    int wr = Vfs::write_all(norm, buf, total);
    if (is_vault_subpath(norm)) {
        wipe_bytes(buf, total);
    }
    kfree(buf);
    return wr;
}

int Vfs::mkdir(const char* path) {
    char norm[PATH_MAX];
    int rc = normalize_abs(path, norm);
    if (rc != TTOS_OK) {
        return rc;
    }
    if (cstr_eq(norm, "/")) {
        return TTOS_ERR_EXIST;
    }
    if (is_initrd_path(norm) || is_models_path(norm)) {
        return TTOS_ERR_ROFS;
    }

    int ready = ttfs_ready_status();
    if (ready != TTOS_OK) {
        return ready;
    }

    char parent_path[PATH_MAX];
    const char* base = nullptr;
    size_t base_len = 0;
    if (!split_parent_base(norm, parent_path, &base, &base_len)) {
        return TTOS_ERR_INVAL;
    }

    uint64_t parent_ino = 0;
    rc = resolve_ttfs_path(parent_path, &parent_ino);
    if (rc != TTOS_OK) {
        return rc;
    }

    ttfs_node_t parent_node{};
    int32_t s_rc = ttfs_rust_stat(parent_ino, &parent_node);
    if (s_rc != TTOS_OK) {
        return static_cast<int>(s_rc);
    }
    if (parent_node.file_type != VFS_TYPE_DIR) {
        return TTOS_ERR_NOTDIR;
    }

    if (ttfs_rust_lookup_child(parent_ino, reinterpret_cast<const uint8_t*>(base), base_len) != 0) {
        return TTOS_ERR_EXIST;
    }

    uint32_t perms = VFS_PERM_USER_READ | VFS_PERM_USER_WRITE;
    if (path_matches_prefix(norm, "/home/vault")) {
        perms |= VFS_PERM_VAULT_ENC;
    }

    uint64_t created = ttfs_rust_write_file(
        parent_ino,
        reinterpret_cast<const uint8_t*>(base),
        base_len,
        VFS_TYPE_DIR,
        perms,
        nullptr,
        0);
    if (created == 0) {
        int post = ttfs_ready_status();
        return (post != TTOS_OK) ? post : TTOS_ERR_NOSPC;
    }
    return TTOS_OK;
}

int Vfs::remove(const char* path) {
    char norm[PATH_MAX];
    int rc = normalize_abs(path, norm);
    if (rc != TTOS_OK) {
        return rc;
    }
    if (is_protected_path(norm)) {
        return TTOS_ERR_PERM;
    }
    if (is_initrd_path(norm) || is_models_path(norm)) {
        return TTOS_ERR_ROFS;
    }

    uint64_t ino = 0;
    rc = resolve_ttfs_path(norm, &ino);
    if (rc != TTOS_OK) {
        return rc;
    }

    return static_cast<int>(ttfs_rust_unlink(ino));
}

int Vfs::rename(const char* from, const char* to) {
    char norm_from[PATH_MAX];
    char norm_to[PATH_MAX];
    int rc = normalize_abs(from, norm_from);
    if (rc != TTOS_OK) {
        return rc;
    }
    rc = normalize_abs(to, norm_to);
    if (rc != TTOS_OK) {
        return rc;
    }

    if (is_initrd_path(norm_from) || is_initrd_path(norm_to)
        || is_models_path(norm_from) || is_models_path(norm_to)) {
        return TTOS_ERR_ROFS;
    }
    if (is_protected_path(norm_from) || is_protected_path(norm_to)) {
        return TTOS_ERR_PERM;
    }

    uint64_t src_ino = 0;
    rc = resolve_ttfs_path(norm_from, &src_ino);
    if (rc != TTOS_OK) {
        return rc;
    }

    char dst_parent_path[PATH_MAX];
    const char* dst_name = nullptr;
    size_t dst_name_len = 0;
    if (!split_parent_base(norm_to, dst_parent_path, &dst_name, &dst_name_len)) {
        return TTOS_ERR_INVAL;
    }

    uint64_t dst_parent_ino = 0;
    rc = resolve_ttfs_path(dst_parent_path, &dst_parent_ino);
    if (rc != TTOS_OK) {
        return rc;
    }

    ttfs_node_t parent_node{};
    int32_t s_rc = ttfs_rust_stat(dst_parent_ino, &parent_node);
    if (s_rc != TTOS_OK) {
        return static_cast<int>(s_rc);
    }
    if (parent_node.file_type != VFS_TYPE_DIR) {
        return TTOS_ERR_NOTDIR;
    }

    return static_cast<int>(ttfs_rust_rename(
        src_ino, dst_parent_ino, reinterpret_cast<const uint8_t*>(dst_name), dst_name_len));
}

int Vfs::copy(const char* from, const char* to) {
    char norm_from[PATH_MAX];
    char norm_to[PATH_MAX];
    int rc = normalize_abs(from, norm_from);
    if (rc != TTOS_OK) {
        return rc;
    }
    rc = normalize_abs(to, norm_to);
    if (rc != TTOS_OK) {
        return rc;
    }

    if (is_initrd_path(norm_to) || is_models_path(norm_to)) {
        return TTOS_ERR_ROFS;
    }

    VfsStat src_st{};
    rc = Vfs::stat(norm_from, &src_st);
    if (rc != TTOS_OK) {
        return rc;
    }
    if (src_st.file_type == VFS_TYPE_DIR) {
        return TTOS_ERR_ISDIR;
    }
    if (src_st.size_bytes > FILE_MAX) {
        return TTOS_ERR_TOOBIG;
    }

    int ready = ttfs_ready_status();
    if (ready != TTOS_OK) {
        return ready;
    }

    // Spec rev 7 §5.4 Nr. 20: locked vault blocks copy as source or destination
    bool vault_involved = is_vault_subpath(norm_from)
                       || is_vault_subpath(norm_to)
                       || ((src_st.permissions & VFS_PERM_VAULT_ENC) != 0);
    if (vault_involved && ttfs_rust_vault_state() == TTFS_VAULT_LOCKED) {
        return TTOS_ERR_LOCKED;
    }

    if (src_st.size_bytes == 0) {
        return Vfs::write_all(norm_to, "", 0);
    }

    size_t sz = static_cast<size_t>(src_st.size_bytes);
    auto* buf = static_cast<char*>(kmalloc(sz));
    if (!buf) {
        return TTOS_ERR_NOMEM;
    }

    int64_t rd = Vfs::read_all(norm_from, buf, sz);
    if (rd < 0) {
        if (vault_involved) {
            wipe_bytes(buf, sz);
        }
        kfree(buf);
        return static_cast<int>(rd);
    }

    int wr = Vfs::write_all(norm_to, buf, static_cast<size_t>(rd));
    if (vault_involved) {
        wipe_bytes(buf, sz);
    }
    kfree(buf);
    return wr;
}

bool Vfs::initrd_file(const char* path, const uint8_t** data, uint64_t* size) {
    if (!path || !data || !size) {
        return false;
    }
    *data = nullptr;
    *size = 0;

    char norm[PATH_MAX];
    if (normalize_abs(path, norm) != TTOS_OK || cstr_eq(norm, "/")) {
        return false;
    }
    if (!is_initrd_path(norm)) {
        return false;
    }

    const InitrdEntry* entry = Initrd::find(norm + 1);
    if (!entry || entry->is_dir) {
        return false;
    }
    *data = entry->data;
    *size = entry->size;
    return true;
}

bool Vfs::module_file(const char* path, const uint8_t** data, uint64_t* size) {
    if (!path || !data || !size) {
        return false;
    }
    *data = nullptr;
    *size = 0;

    char norm[PATH_MAX];
    if (normalize_abs(path, norm) != TTOS_OK || cstr_eq(norm, "/")) {
        return false;
    }
    if (is_initrd_path(norm)) {
        const InitrdEntry* entry = Initrd::find(norm + 1);
        if (!entry || entry->is_dir) {
            return false;
        }
        *data = entry->data;
        *size = entry->size;
        return true;
    }
    if (is_models_path(norm)) {
        if (cstr_eq(norm, "/models") || !ModelStore::ready()) {
            return false;
        }
        const InitrdEntry* entry = ModelStore::find(norm + 8);
        if (!entry || entry->is_dir) {
            return false;
        }
        *data = entry->data;
        *size = entry->size;
        return true;
    }
    return false;
}

int Vfs::change_password(const char* old_pw, const char* new_pw) {
    if (!old_pw || !new_pw) {
        return TTOS_ERR_INVAL;
    }
    return static_cast<int>(ttfs_rust_change_password(
        reinterpret_cast<const uint8_t*>(old_pw), cstr_len(old_pw),
        reinterpret_cast<const uint8_t*>(new_pw), cstr_len(new_pw)));
}

int Vfs::vault_state() {
    return static_cast<int>(ttfs_rust_vault_state());
}

int Vfs::vault_setup(const char* password) {
    if (!password) {
        return TTOS_ERR_INVAL;
    }
    return static_cast<int>(ttfs_rust_vault_setup(
        reinterpret_cast<const uint8_t*>(password), cstr_len(password)));
}

int Vfs::vault_unlock(const char* password) {
    if (!password) {
        return TTOS_ERR_INVAL;
    }
    return static_cast<int>(ttfs_rust_vault_unlock(
        reinterpret_cast<const uint8_t*>(password), cstr_len(password)));
}

void Vfs::vault_lock() {
    ttfs_rust_vault_lock();
}

int Vfs::vault_change_password(const char* old_pw, const char* new_pw) {
    if (!old_pw || !new_pw) {
        return TTOS_ERR_INVAL;
    }
    return static_cast<int>(ttfs_rust_vault_change_password(
        reinterpret_cast<const uint8_t*>(old_pw), cstr_len(old_pw),
        reinterpret_cast<const uint8_t*>(new_pw), cstr_len(new_pw)));
}

const char* Vfs::strerror(int err) {
    switch (err) {
        case TTOS_OK:              return "OK";
        case TTOS_ERR_PERM:        return "Zugriff verweigert";
        case TTOS_ERR_NOENT:       return "Datei existiert nicht";
        case TTOS_ERR_EXIST:       return "Datei existiert bereits";
        case TTOS_ERR_NOTDIR:      return "Kein Verzeichnis";
        case TTOS_ERR_ISDIR:       return "Ist ein Verzeichnis";
        case TTOS_ERR_NOSPC:       return "Kein Speicherplatz verfuegbar";
        case TTOS_ERR_LOCKED:      return "Dateisystem ist gesperrt";
        case TTOS_ERR_ROFS:        return "Dateisystem ist schreibgeschuetzt";
        case TTOS_ERR_INVAL:       return "Ungueltiges Argument";
        case TTOS_ERR_TOOBIG:      return "Datei oder Puffer zu gross";
        case TTOS_ERR_NOTEMPTY:    return "Verzeichnis ist nicht leer";
        case TTOS_ERR_IO:          return "Ein-/Ausgabefehler";
        case TTOS_ERR_NOMEM:       return "Nicht genug Arbeitsspeicher";
        case TTOS_ERR_BADF:        return "Ungueltiger Dateideskriptor";
        case TTOS_ERR_FAULT:       return "Ungueltiger Speicherzeiger";
        case TTOS_ERR_NOSYS:       return "Unbekannter Systemaufruf";
        case TTOS_ERR_SRCH:        return "Prozess nicht gefunden";
        case TTOS_ERR_LIMIT:       return "Ressourcenlimit erreicht";
        case TTOS_ERR_AGAIN:       return "Vorgang wuerde blockieren";
        case TTOS_ERR_TIMEOUT:     return "Zeitueberschreitung";
        case TTOS_ERR_NOEXEC:      return "Ungueltiges Programmformat";
        case TTOS_ERR_NAMETOOLONG: return "Pfad oder Name zu lang";
        case TTOS_ERR_NETDOWN:     return "Netzwerk nicht verfuegbar";
        case TTOS_ERR_CONNREFUSED: return "Verbindung abgelehnt";
        case TTOS_ERR_CONNRESET:   return "Verbindung zurueckgesetzt";
        case TTOS_ERR_NOTCONN:     return "Nicht verbunden";
        case TTOS_ERR_ADDRINUSE:   return "Port bereits belegt";
        case TTOS_ERR_UNREACH:     return "Ziel nicht erreichbar";
        case TTOS_ERR_BLOCKED:     return "Von der Firewall blockiert";
        default:                   return "Unbekannter Fehler";
    }
}

} // namespace ttos::fs
