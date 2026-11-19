#include "fs/initrd.hpp"
#include "drivers/serial.hpp"
#include "ttos/abi/types.h"

/*
 * TTOS 1.0 - Read-only POSIX USTAR initrd parser (spec §5.2).
 *
 * Parses the Limine module in place (zero-copy data pointers into HHDM).
 * Missing parent directories are synthesized so VFS directory lookups work
 * even if an archive omits explicit directory records.
 */

namespace ttos::fs {

namespace {

constexpr size_t TAR_BLOCK = 512;

struct [[gnu::packed]] UstarHeader {
    char name[100];
    char mode[8];
    char uid[8];
    char gid[8];
    char size[12];
    char mtime[12];
    char chksum[8];
    char typeflag;
    char linkname[100];
    char magic[6];
    char version[2];
    char uname[32];
    char gname[32];
    char devmajor[8];
    char devminor[8];
    char prefix[155];
    char pad[12];
};

static_assert(sizeof(UstarHeader) == TAR_BLOCK, "USTAR header must be 512 bytes");

InitrdEntry g_entries[Initrd::MAX_ENTRIES]{};
char        g_paths[Initrd::MAX_ENTRIES][TTOS_PATH_MAX]{};
size_t      g_count = 0;
bool        g_ready = false;

bool is_zero_block(const uint8_t* blk) {
    for (size_t i = 0; i < TAR_BLOCK; ++i) {
        if (blk[i] != 0) {
            return false;
        }
    }
    return true;
}

bool valid_magic(const UstarHeader* hdr) {
    return hdr->magic[0] == 'u' && hdr->magic[1] == 's' &&
           hdr->magic[2] == 't' && hdr->magic[3] == 'a' &&
           hdr->magic[4] == 'r' &&
           (hdr->magic[5] == '\0' || hdr->magic[5] == ' ');
}

bool parse_octal(const char* field, size_t len, uint64_t* out) {
    uint64_t val = 0;
    size_t i = 0;
    while (i < len && (field[i] == ' ' || field[i] == '\0')) {
        ++i;
    }
    bool any = false;
    while (i < len && field[i] != '\0' && field[i] != ' ') {
        char c = field[i];
        if (c < '0' || c > '7') {
            return false;
        }
        val = (val << 3) | static_cast<uint64_t>(c - '0');
        any = true;
        ++i;
    }
    *out = any ? val : 0;
    return true;
}

bool str_eq(const char* a, const char* b) {
    while (*a && *a == *b) {
        ++a;
        ++b;
    }
    return *a == *b;
}

size_t bounded_len(const char* s, size_t max_len) {
    size_t n = 0;
    while (n < max_len && s[n] != '\0') {
        ++n;
    }
    return n;
}

int find_index(const char* rel_path) {
    for (size_t i = 0; i < g_count; ++i) {
        if (str_eq(g_entries[i].path, rel_path)) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

bool add_entry(const char* rel_path, const uint8_t* data, uint64_t size, bool is_dir) {
    int existing = find_index(rel_path);
    if (existing >= 0) {
        if (!is_dir && !g_entries[existing].is_dir) {
            g_entries[existing].data = data;
            g_entries[existing].size = size;
        }
        return true;
    }
    if (g_count >= Initrd::MAX_ENTRIES) {
        return false;
    }
    size_t i = 0;
    while (rel_path[i] != '\0' && i + 1 < TTOS_PATH_MAX) {
        g_paths[g_count][i] = rel_path[i];
        ++i;
    }
    if (rel_path[i] != '\0') {
        return false;
    }
    g_paths[g_count][i] = '\0';

    g_entries[g_count].path = g_paths[g_count];
    g_entries[g_count].data = is_dir ? nullptr : data;
    g_entries[g_count].size = is_dir ? 0 : size;
    g_entries[g_count].is_dir = is_dir;
    ++g_count;
    return true;
}

void ensure_parents(const char* rel_path) {
    char tmp[TTOS_PATH_MAX];
    size_t i = 0;
    while (rel_path[i] != '\0' && i + 1 < TTOS_PATH_MAX) {
        if (rel_path[i] == '/' && i > 0) {
            tmp[i] = '\0';
            (void)add_entry(tmp, nullptr, 0, true);
        }
        tmp[i] = rel_path[i];
        ++i;
    }
}

bool normalize_tar_path(const UstarHeader* hdr, char out[TTOS_PATH_MAX]) {
    char raw[260];
    size_t rlen = 0;

    const size_t plen = bounded_len(hdr->prefix, sizeof(hdr->prefix));
    const size_t nlen = bounded_len(hdr->name, sizeof(hdr->name));
    if (plen > 0) {
        for (size_t i = 0; i < plen && rlen + 1 < sizeof(raw); ++i) {
            raw[rlen++] = hdr->prefix[i];
        }
        if (rlen + 1 < sizeof(raw)) {
            raw[rlen++] = '/';
        }
    }
    for (size_t i = 0; i < nlen && rlen + 1 < sizeof(raw); ++i) {
        raw[rlen++] = hdr->name[i];
    }
    raw[rlen] = '\0';

    size_t pos = 0;
    while (raw[pos] == '/') {
        ++pos;
    }
    while (raw[pos] == '.' && raw[pos + 1] == '/') {
        pos += 2;
        while (raw[pos] == '/') {
            ++pos;
        }
    }

    size_t out_len = 0;
    bool prev_slash = false;
    while (raw[pos] != '\0') {
        char c = raw[pos++];
        if (c == '/') {
            if (prev_slash || out_len == 0) {
                continue;
            }
            prev_slash = true;
        } else {
            prev_slash = false;
        }
        if (out_len + 1 >= TTOS_PATH_MAX) {
            return false;
        }
        out[out_len++] = c;
    }
    while (out_len > 0 && out[out_len - 1] == '/') {
        --out_len;
    }
    out[out_len] = '\0';

    if (out_len == 0) {
        return false;
    }
    if ((out[0] == '.' && out[1] == '\0') ||
        (out[0] == '.' && out[1] == '.' && (out[2] == '\0' || out[2] == '/'))) {
        return false;
    }
    return true;
}

} // namespace

bool Initrd::init(const void* base, uint64_t size) {
    g_count = 0;
    g_ready = false;

    if (!base || size < TAR_BLOCK) {
        ttos::drivers::Serial::warn("TTOS_INITRD_MISSING");
        return false;
    }

    const auto* bytes = static_cast<const uint8_t*>(base);
    uint64_t off = 0;
    size_t file_count = 0;
    bool saw_ustar = false;

    while (off + TAR_BLOCK <= size) {
        const uint8_t* blk = bytes + off;
        if (is_zero_block(blk)) {
            break;
        }

        const auto* hdr = reinterpret_cast<const UstarHeader*>(blk);
        if (!valid_magic(hdr)) {
            ttos::drivers::Serial::warn("Initrd: invalid USTAR magic at offset %lu", off);
            g_count = 0;
            return false;
        }
        saw_ustar = true;

        uint64_t fsize = 0;
        if (!parse_octal(hdr->size, sizeof(hdr->size), &fsize)) {
            ttos::drivers::Serial::warn("Initrd: invalid octal size at offset %lu", off);
            g_count = 0;
            return false;
        }

        off += TAR_BLOCK;
        if (fsize > size - off) {
            ttos::drivers::Serial::warn("Initrd: truncated entry at offset %lu", off);
            g_count = 0;
            return false;
        }

        const uint8_t* payload = bytes + off;
        const uint64_t padded = (fsize + (TAR_BLOCK - 1ULL)) & ~(static_cast<uint64_t>(TAR_BLOCK) - 1ULL);
        if (padded > size - off) {
            off = size;
        } else {
            off += padded;
        }

        const char tf = hdr->typeflag;
        const bool is_file = (tf == '0' || tf == '\0');
        const bool is_dir = (tf == '5');
        if (!is_file && !is_dir) {
            continue;
        }

        char norm[TTOS_PATH_MAX];
        if (!normalize_tar_path(hdr, norm)) {
            continue;
        }

        ensure_parents(norm);
        if (add_entry(norm, is_dir ? nullptr : payload, is_dir ? 0 : fsize, is_dir)) {
            if (is_file) {
                ++file_count;
            }
        }
    }

    if (!saw_ustar) {
        ttos::drivers::Serial::warn("TTOS_INITRD_MISSING");
        return false;
    }

    g_ready = true;
    ttos::drivers::Serial::ok("TTOS_INITRD_OK files=%lu", static_cast<uint64_t>(file_count));
    return true;
}

bool Initrd::ready() {
    return g_ready;
}

size_t Initrd::count() {
    return g_ready ? g_count : 0;
}

const InitrdEntry* Initrd::at(size_t index) {
    if (!g_ready || index >= g_count) {
        return nullptr;
    }
    return &g_entries[index];
}

const InitrdEntry* Initrd::find(const char* rel_path) {
    if (!g_ready || !rel_path || rel_path[0] == '\0') {
        return nullptr;
    }
    int idx = find_index(rel_path);
    return (idx >= 0) ? &g_entries[idx] : nullptr;
}

} // namespace ttos::fs
