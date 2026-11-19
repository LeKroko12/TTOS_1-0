#include "syscall/syscall.hpp"
#include "drivers/serial.hpp"
#include "fs/vfs.hpp"
#include "mm/heap.hpp"
#include "ttos/abi/caps.h"
#include "ttos/abi/fs.h"

/*
 * TTOS 1.0 - File, directory & console syscalls (spec §4.4, §4.5, §5.4).
 */

namespace ttos::sys {

namespace {

using ttos::drivers::Serial;
using ttos::fs::Vfs;
using ttos::proc::detail::FdEntry;
using ttos::proc::detail::Task;

constexpr size_t IO_CHUNK         = 512;
constexpr size_t READDIR_MAX_CALL = 64;
constexpr size_t READDIR_LIST_CAP = 256;
constexpr uint32_t VALID_OPEN_FLAGS =
    TTOS_O_READ | TTOS_O_WRITE | TTOS_O_CREATE | TTOS_O_TRUNC | TTOS_O_APPEND;

void emit_serial_line(Task* t) {
    if (!t || t->line_len == 0) {
        return;
    }
    Serial::printf("[pid %u] ", t->pid);
    for (size_t i = 0; i < t->line_len; ++i) {
        const uint8_t c = static_cast<uint8_t>(t->line_buf[i]);
        Serial::putc((c >= 0x20 && c <= 0x7E) ? static_cast<char>(c) : '?');
    }
    Serial::putc('\n');
    t->line_len = 0;
}

bool split_parent(const char* norm, char parent[TTOS_PATH_MAX]) {
    const size_t len = proc::detail::str_len(norm, TTOS_PATH_MAX);
    if (len <= 1 || norm[0] != '/') {
        return false;
    }
    size_t last_slash = 0;
    for (size_t i = 0; i < len; ++i) {
        if (norm[i] == '/') {
            last_slash = i;
        }
    }
    if (last_slash == 0) {
        parent[0] = '/';
        parent[1] = '\0';
        return true;
    }
    proc::detail::mem_copy(parent, norm, last_slash);
    parent[last_slash] = '\0';
    return true;
}

int64_t close_fd_entry(FdEntry& f, bool writeback) {
    int64_t rc = TTOS_OK;
    if (writeback && f.dirty) {
        const char* data = f.buf ? reinterpret_cast<const char*>(f.buf) : "";
        rc = Vfs::write_all(f.path, data, f.size);
    }
    if (f.buf) {
        // Heap::kfree zeroes freed blocks securely (spec §4.4, §9.5).
        kfree(f.buf);
    }
    proc::detail::mem_zero(&f, sizeof(f));
    return rc;
}

} // namespace

void flush_serial_line(Task* t) {
    emit_serial_line(t);
}

void close_all_fds(Task* t, bool writeback) {
    if (!t) {
        return;
    }
    for (size_t fd = 3; fd < TTOS_FD_MAX; ++fd) {
        if (t->fds[fd].used) {
            (void)close_fd_entry(t->fds[fd], writeback);
        }
    }
}

namespace detail {

int64_t sys_write(Task* t, uint64_t fd, uint64_t buf_u, uint64_t len) {
    if (fd == TTOS_FD_STDIN || fd >= TTOS_FD_MAX) {
        return TTOS_ERR_BADF;
    }

    if (fd == TTOS_FD_STDOUT || fd == TTOS_FD_STDERR) {
        int64_t cap_rc = require_cap(t, TTOS_CAP_CONSOLE);
        if (cap_rc != TTOS_OK) {
            return cap_rc;
        }
        if (len == 0) {
            return 0;
        }
        if (!user_range_ok(buf_u, static_cast<size_t>(len), false)) {
            return TTOS_ERR_FAULT;
        }

        if (t->console) {
            if (!proc::detail::console_has_host(t->console)) {
                return static_cast<int64_t>(len);
            }
            const size_t avail = proc::detail::console_out_free(t->console);
            if (avail == 0) {
                return block_until(t, 0);
            }
            size_t chunk = static_cast<size_t>(len);
            if (chunk > avail) {
                chunk = avail;
            }
            if (chunk > IO_CHUNK) {
                chunk = IO_CHUNK;
            }
            char tmp[IO_CHUNK];
            int64_t crc = copy_from_user(tmp, buf_u, chunk);
            if (crc != TTOS_OK) {
                return crc;
            }
            return static_cast<int64_t>(proc::console_write_out(t->console, tmp, chunk));
        }

        // Console-less process -> serial log lines prefixed "[pid N] ".
        size_t total = static_cast<size_t>(len);
        size_t off = 0;
        char tmp[IO_CHUNK];
        while (off < total) {
            size_t chunk = total - off;
            if (chunk > IO_CHUNK) {
                chunk = IO_CHUNK;
            }
            int64_t crc = copy_from_user(tmp, buf_u + off, chunk);
            if (crc != TTOS_OK) {
                return crc;
            }
            for (size_t i = 0; i < chunk; ++i) {
                char c = tmp[i];
                if (c == '\n') {
                    emit_serial_line(t);
                } else if (c != '\r') {
                    if (t->line_len >= proc::detail::LINE_BUF_SIZE) {
                        emit_serial_line(t);
                    }
                    t->line_buf[t->line_len++] = c;
                }
            }
            off += chunk;
        }
        return static_cast<int64_t>(total);
    }

    // Regular buffered file descriptor (fd >= 3).
    FdEntry& f = t->fds[fd];
    if (!f.used || (f.flags & TTOS_O_WRITE) == 0) {
        return TTOS_ERR_BADF;
    }
    if (len == 0) {
        return 0;
    }
    if (!user_range_ok(buf_u, static_cast<size_t>(len), false)) {
        return TTOS_ERR_FAULT;
    }
    if (len > TTOS_FILE_MAX || f.offset > TTOS_FILE_MAX - len) {
        return TTOS_ERR_TOOBIG;
    }

    const size_t end_off = f.offset + static_cast<size_t>(len);
    if (end_off > f.cap) {
        size_t new_cap = f.cap ? f.cap : 256;
        while (new_cap < end_off) {
            new_cap *= 2;
        }
        if (new_cap > TTOS_FILE_MAX) {
            new_cap = TTOS_FILE_MAX;
        }
        auto* nbuf = static_cast<uint8_t*>(kzalloc(new_cap));
        if (!nbuf) {
            return TTOS_ERR_NOMEM;
        }
        if (f.buf && f.size > 0) {
            proc::detail::mem_copy(nbuf, f.buf, f.size);
        }
        if (f.buf) {
            kfree(f.buf);
        }
        f.buf = nbuf;
        f.cap = new_cap;
    }

    int64_t crc = copy_from_user(f.buf + f.offset, buf_u, static_cast<size_t>(len));
    if (crc != TTOS_OK) {
        return crc;
    }
    f.offset = end_off;
    if (end_off > f.size) {
        f.size = end_off;
    }
    f.dirty = true;
    return static_cast<int64_t>(len);
}

int64_t sys_read(Task* t, uint64_t fd, uint64_t buf_u, uint64_t len) {
    if (fd == TTOS_FD_STDOUT || fd == TTOS_FD_STDERR || fd >= TTOS_FD_MAX) {
        return TTOS_ERR_BADF;
    }

    if (fd == TTOS_FD_STDIN) {
        int64_t cap_rc = require_cap(t, TTOS_CAP_CONSOLE);
        if (cap_rc != TTOS_OK) {
            return cap_rc;
        }
        if (len == 0) {
            return 0;
        }
        if (!user_range_ok(buf_u, static_cast<size_t>(len), true)) {
            return TTOS_ERR_FAULT;
        }
        if (!t->console) {
            return 0;
        }
        if (proc::detail::console_in_count(t->console) == 0) {
            if (proc::console_in_closed(t->console) || !proc::detail::console_has_host(t->console)) {
                return 0;
            }
            return block_until(t, 0);
        }
        size_t chunk = (len > IO_CHUNK) ? IO_CHUNK : static_cast<size_t>(len);
        char tmp[IO_CHUNK];
        const size_t got = proc::console_read_in(t->console, tmp, chunk);
        if (got == 0) {
            return 0;
        }
        int64_t crc = copy_to_user(buf_u, tmp, got);
        if (crc != TTOS_OK) {
            return crc;
        }
        return static_cast<int64_t>(got);
    }

    FdEntry& f = t->fds[fd];
    if (!f.used || (f.flags & TTOS_O_READ) == 0) {
        return TTOS_ERR_BADF;
    }
    if (len == 0) {
        return 0;
    }
    if (!user_range_ok(buf_u, static_cast<size_t>(len), true)) {
        return TTOS_ERR_FAULT;
    }
    if (f.offset >= f.size || !f.buf) {
        return 0;
    }
    const size_t avail = f.size - f.offset;
    const size_t n = (len < avail) ? static_cast<size_t>(len) : avail;
    int64_t crc = copy_to_user(buf_u, f.buf + f.offset, n);
    if (crc != TTOS_OK) {
        return crc;
    }
    f.offset += n;
    return static_cast<int64_t>(n);
}

int64_t sys_open(Task* t, uint64_t path_u, uint64_t plen, uint64_t flags_u) {
    const uint32_t flags = static_cast<uint32_t>(flags_u);
    if ((flags_u & ~static_cast<uint64_t>(VALID_OPEN_FLAGS)) != 0 ||
        (flags & (TTOS_O_READ | TTOS_O_WRITE)) == 0) {
        return TTOS_ERR_INVAL;
    }

    char norm[TTOS_PATH_MAX];
    int64_t prc = user_path(path_u, plen, norm);
    if (prc != TTOS_OK) {
        return prc;
    }

    const bool want_write = (flags & (TTOS_O_WRITE | TTOS_O_CREATE | TTOS_O_TRUNC | TTOS_O_APPEND)) != 0;
    int64_t cap_rc = require_path_cap(t, norm, want_write);
    if (cap_rc != TTOS_OK) {
        return cap_rc;
    }

    size_t slot = TTOS_FD_MAX;
    for (size_t i = 3; i < TTOS_FD_MAX; ++i) {
        if (!t->fds[i].used) {
            slot = i;
            break;
        }
    }
    if (slot == TTOS_FD_MAX) {
        return TTOS_ERR_LIMIT;
    }

    fs::VfsStat st{};
    int src = Vfs::stat(norm, &st);
    uint8_t* buf = nullptr;
    size_t cap = 0;
    size_t sz = 0;
    size_t off = 0;
    bool dirty = false;

    if (src == TTOS_OK) {
        if (st.file_type == fs::VFS_TYPE_DIR) {
            return TTOS_ERR_ISDIR;
        }
        if (want_write && st.read_only) {
            return TTOS_ERR_ROFS;
        }
        if ((flags & TTOS_O_TRUNC) != 0) {
            dirty = true;
            sz = 0;
            off = 0;
        } else {
            if (st.size_bytes > TTOS_FILE_MAX) {
                return TTOS_ERR_TOOBIG;
            }
            if (st.size_bytes > 0) {
                cap = static_cast<size_t>(st.size_bytes);
                buf = static_cast<uint8_t*>(kzalloc(cap));
                if (!buf) {
                    return TTOS_ERR_NOMEM;
                }
                int64_t rd = Vfs::read_all(norm, reinterpret_cast<char*>(buf), cap);
                if (rd < 0) {
                    kfree(buf);
                    return rd;
                }
                sz = static_cast<size_t>(rd);
            }
            if (flags & TTOS_O_APPEND) {
                off = sz;
            }
        }
    } else if (src == TTOS_ERR_NOENT && (flags & TTOS_O_CREATE) != 0) {
        char parent[TTOS_PATH_MAX];
        if (!split_parent(norm, parent)) {
            return TTOS_ERR_INVAL;
        }
        fs::VfsStat pst{};
        int psrc = Vfs::stat(parent, &pst);
        if (psrc != TTOS_OK) {
            return psrc;
        }
        if (pst.file_type != fs::VFS_TYPE_DIR) {
            return TTOS_ERR_NOTDIR;
        }
        if (pst.in_initrd) {
            return TTOS_ERR_ROFS;
        }
        int wrc = Vfs::write_all(norm, "", 0);
        if (wrc != TTOS_OK) {
            return wrc;
        }
    } else {
        return src;
    }

    FdEntry& f = t->fds[slot];
    proc::detail::mem_zero(&f, sizeof(f));
    f.used = true;
    f.dirty = dirty;
    f.flags = flags;
    f.buf = buf;
    f.cap = cap;
    f.size = sz;
    f.offset = off;
    proc::detail::str_copy(f.path, sizeof(f.path), norm);
    return static_cast<int64_t>(slot);
}

int64_t sys_close(Task* t, uint64_t fd) {
    if (fd >= TTOS_FD_MAX) {
        return TTOS_ERR_BADF;
    }
    if (fd < 3) {
        return TTOS_OK;
    }
    if (!t->fds[fd].used) {
        return TTOS_ERR_BADF;
    }
    return close_fd_entry(t->fds[fd], true);
}

int64_t sys_stat(Task* t, uint64_t path_u, uint64_t plen, uint64_t out_u) {
    char norm[TTOS_PATH_MAX];
    int64_t prc = user_path(path_u, plen, norm);
    if (prc != TTOS_OK) {
        return prc;
    }
    if (!user_range_ok(out_u, sizeof(ttos_stat_t), true)) {
        return TTOS_ERR_FAULT;
    }
    int64_t cap_rc = require_path_cap(t, norm, false);
    if (cap_rc != TTOS_OK) {
        return cap_rc;
    }

    fs::VfsStat st{};
    int rc = Vfs::stat(norm, &st);
    if (rc != TTOS_OK) {
        return rc;
    }

    ttos_stat_t out{};
    proc::detail::mem_zero(&out, sizeof(out));
    out.size = st.size_bytes;
    out.inode = st.inode_id;
    out.perms = st.permissions;
    out.type = st.file_type;
    out.read_only = st.read_only ? 1 : 0;
    return copy_to_user(out_u, &out, sizeof(out));
}

int64_t sys_readdir(Task* t, uint64_t path_u, uint64_t plen, uint64_t out_u,
                    uint64_t max_u, uint64_t start_u) {
    char norm[TTOS_PATH_MAX];
    int64_t prc = user_path(path_u, plen, norm);
    if (prc != TTOS_OK) {
        return prc;
    }
    if (max_u > READDIR_MAX_CALL) {
        return TTOS_ERR_INVAL;
    }
    if (max_u > 0 && !user_range_ok(out_u, static_cast<size_t>(max_u) * sizeof(ttos_dirent_t), true)) {
        return TTOS_ERR_FAULT;
    }
    int64_t cap_rc = require_path_cap(t, norm, false);
    if (cap_rc != TTOS_OK) {
        return cap_rc;
    }

    auto* vfs_ents = static_cast<fs::VfsDirEntry*>(kzalloc(READDIR_LIST_CAP * sizeof(fs::VfsDirEntry)));
    if (!vfs_ents) {
        return TTOS_ERR_NOMEM;
    }

    size_t total = 0;
    int rc = Vfs::list(norm, vfs_ents, READDIR_LIST_CAP, &total);
    if (rc != TTOS_OK) {
        kfree(vfs_ents);
        return rc;
    }

    if (max_u == 0 || start_u >= total) {
        kfree(vfs_ents);
        return 0;
    }

    size_t avail = total - static_cast<size_t>(start_u);
    size_t n = (avail < static_cast<size_t>(max_u)) ? avail : static_cast<size_t>(max_u);

    auto* out_ents = static_cast<ttos_dirent_t*>(kzalloc(n * sizeof(ttos_dirent_t)));
    if (!out_ents) {
        kfree(vfs_ents);
        return TTOS_ERR_NOMEM;
    }

    for (size_t i = 0; i < n; ++i) {
        const fs::VfsDirEntry& src = vfs_ents[static_cast<size_t>(start_u) + i];
        proc::detail::str_copy(out_ents[i].name, sizeof(out_ents[i].name), src.name);
        out_ents[i].size = src.size_bytes;
        out_ents[i].type = src.file_type;
    }

    int64_t crc = copy_to_user(out_u, out_ents, n * sizeof(ttos_dirent_t));
    kfree(out_ents);
    kfree(vfs_ents);
    return (crc == TTOS_OK) ? static_cast<int64_t>(n) : crc;
}

int64_t sys_mkdir(Task* t, uint64_t path_u, uint64_t plen) {
    char norm[TTOS_PATH_MAX];
    int64_t prc = user_path(path_u, plen, norm);
    if (prc != TTOS_OK) {
        return prc;
    }
    int64_t cap_rc = require_path_cap(t, norm, true);
    if (cap_rc != TTOS_OK) {
        return cap_rc;
    }
    return Vfs::mkdir(norm);
}

int64_t sys_unlink(Task* t, uint64_t path_u, uint64_t plen) {
    char norm[TTOS_PATH_MAX];
    int64_t prc = user_path(path_u, plen, norm);
    if (prc != TTOS_OK) {
        return prc;
    }
    int64_t cap_rc = require_path_cap(t, norm, true);
    if (cap_rc != TTOS_OK) {
        return cap_rc;
    }
    return Vfs::remove(norm);
}

int64_t sys_rename(Task* t, uint64_t from_u, uint64_t flen, uint64_t to_u, uint64_t tlen) {
    char norm_from[TTOS_PATH_MAX];
    int64_t frc = user_path(from_u, flen, norm_from);
    if (frc != TTOS_OK) {
        return frc;
    }
    char norm_to[TTOS_PATH_MAX];
    int64_t trc = user_path(to_u, tlen, norm_to);
    if (trc != TTOS_OK) {
        return trc;
    }

    int64_t cap1 = require_path_cap(t, norm_from, true);
    if (cap1 != TTOS_OK) {
        return cap1;
    }
    int64_t cap2 = require_path_cap(t, norm_to, true);
    if (cap2 != TTOS_OK) {
        return cap2;
    }
    return Vfs::rename(norm_from, norm_to);
}

} // namespace detail

} // namespace ttos::sys
