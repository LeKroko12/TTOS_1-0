#include "fs/initrd.hpp"
#include "drivers/serial.hpp"
#include "ttos/abi/types.h"

/*
 * TTOS 1.0 - Read-only POSIX USTAR parsers for the boot modules:
 *   Initrd     boot():/boot/initrd.tar  (spec §5.2)
 *   ModelStore boot():/boot/models.tar  (spec rev 8 §5.13)
 *
 * Both modules are parsed in place (zero-copy data pointers into HHDM).
 * Missing parent directories are synthesized so VFS directory lookups work
 * even if an archive omits explicit directory records. After a successful
 * parse the rest of the module's last page behind `size` is zero-filled, so
 * MAP_FILE (spec rev 8 §4.8 no. 11) never exposes stale memory.
 */

namespace ttos::fs {

namespace {

constexpr size_t   TAR_BLOCK  = 512;
constexpr uint64_t PAGE_BYTES = 4096;

constexpr uint64_t MODELS_MIN_BYTES = 1024ULL;                       // spec rev 8 §5.13
constexpr uint64_t MODELS_MAX_BYTES = 1024ULL * 1024ULL * 1024ULL;   // 1 GiB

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

// One parsed archive (entry table + path storage in .bss).
struct Store {
    InitrdEntry* entries;
    char (*paths)[TTOS_PATH_MAX];
    size_t       max;
    size_t       count;
    bool         ready;
};

InitrdEntry g_initrd_entries[Initrd::MAX_ENTRIES]{};
char        g_initrd_paths[Initrd::MAX_ENTRIES][TTOS_PATH_MAX]{};
Store       g_initrd = {g_initrd_entries, g_initrd_paths, Initrd::MAX_ENTRIES, 0, false};

InitrdEntry g_model_entries[ModelStore::MAX_ENTRIES]{};
char        g_model_paths[ModelStore::MAX_ENTRIES][TTOS_PATH_MAX]{};
Store       g_models = {g_model_entries, g_model_paths, ModelStore::MAX_ENTRIES, 0, false};
size_t      g_model_count = 0;   // directories <name> containing <name>/model.bin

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

int find_index(const Store& st, const char* rel_path) {
    for (size_t i = 0; i < st.count; ++i) {
        if (str_eq(st.entries[i].path, rel_path)) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

bool add_entry(Store& st, const char* rel_path, const uint8_t* data, uint64_t size, bool is_dir) {
    int existing = find_index(st, rel_path);
    if (existing >= 0) {
        if (!is_dir && !st.entries[existing].is_dir) {
            st.entries[existing].data = data;
            st.entries[existing].size = size;
        }
        return true;
    }
    if (st.count >= st.max) {
        return false;
    }
    char* dst = st.paths[st.count];
    size_t i = 0;
    while (rel_path[i] != '\0' && i + 1 < TTOS_PATH_MAX) {
        dst[i] = rel_path[i];
        ++i;
    }
    if (rel_path[i] != '\0') {
        return false;
    }
    dst[i] = '\0';

    st.entries[st.count].path = dst;
    st.entries[st.count].data = is_dir ? nullptr : data;
    st.entries[st.count].size = is_dir ? 0 : size;
    st.entries[st.count].is_dir = is_dir;
    ++st.count;
    return true;
}

// Synthesises the missing parent directories of `rel_path`. Returns false if
// the entry table overflowed.
bool ensure_parents(Store& st, const char* rel_path) {
    char tmp[TTOS_PATH_MAX];
    bool ok = true;
    size_t i = 0;
    while (rel_path[i] != '\0' && i + 1 < TTOS_PATH_MAX) {
        if (rel_path[i] == '/' && i > 0) {
            tmp[i] = '\0';
            if (!add_entry(st, tmp, nullptr, 0, true)) {
                ok = false;
            }
        }
        tmp[i] = rel_path[i];
        ++i;
    }
    return ok;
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

// Zero-fills [base + size, end of the page holding the last byte). Boot
// modules start page-aligned and Limine allocates them in whole pages.
void zero_page_tail(const void* base, uint64_t size) {
    if (!base || size == 0) {
        return;
    }
    const uint64_t rem = size % PAGE_BYTES;
    if (rem == 0) {
        return;
    }
    auto* tail = const_cast<volatile uint8_t*>(static_cast<const volatile uint8_t*>(base)) + size;
    for (uint64_t i = 0; i < PAGE_BYTES - rem; ++i) {
        tail[i] = 0;
    }
}

const InitrdEntry* store_at(const Store& st, size_t index) {
    if (!st.ready || index >= st.count) {
        return nullptr;
    }
    return &st.entries[index];
}

const InitrdEntry* store_find(const Store& st, const char* rel_path) {
    if (!st.ready || !rel_path || rel_path[0] == '\0') {
        return nullptr;
    }
    int idx = find_index(st, rel_path);
    return (idx >= 0) ? &st.entries[idx] : nullptr;
}

// Raw archive path (prefix + "/" + name) without normalisation, for the
// strict models.tar checks. Returns false if it does not fit into `cap`.
bool raw_tar_path(const UstarHeader* hdr, char* out, size_t cap) {
    size_t rlen = 0;
    const size_t plen = bounded_len(hdr->prefix, sizeof(hdr->prefix));
    const size_t nlen = bounded_len(hdr->name, sizeof(hdr->name));
    for (size_t i = 0; i < plen; ++i) {
        if (rlen + 1 >= cap) {
            return false;
        }
        out[rlen++] = hdr->prefix[i];
    }
    if (plen > 0) {
        if (rlen + 1 >= cap) {
            return false;
        }
        out[rlen++] = '/';
    }
    for (size_t i = 0; i < nlen; ++i) {
        if (rlen + 1 >= cap) {
            return false;
        }
        out[rlen++] = hdr->name[i];
    }
    out[rlen] = '\0';
    return true;
}

// models.tar path rule (spec rev 8 §5.13): relative (no leading '/') and
// without any ".." component.
bool model_path_allowed(const char* raw) {
    if (raw[0] == '\0' || raw[0] == '/') {
        return false;
    }
    size_t i = 0;
    while (raw[i] != '\0') {
        size_t j = i;
        while (raw[j] != '\0' && raw[j] != '/') {
            ++j;
        }
        if (j - i == 2 && raw[i] == '.' && raw[i + 1] == '.') {
            return false;
        }
        i = (raw[j] == '/') ? j + 1 : j;
    }
    return true;
}

// True for a regular file "<name>/model.bin" with a single-component <name>.
bool is_model_file(const InitrdEntry& e) {
    if (e.is_dir) {
        return false;
    }
    const char* p = e.path;
    size_t slash = 0;
    size_t slashes = 0;
    for (size_t n = 0; p[n] != '\0'; ++n) {
        if (p[n] == '/') {
            slash = n;
            ++slashes;
        }
    }
    return slashes == 1 && slash > 0 && str_eq(p + slash + 1, "model.bin");
}

bool models_fail(const char* reason) {
    g_models.count = 0;
    g_models.ready = false;
    g_model_count = 0;
    ttos::drivers::Serial::warn("TTOS_MODELS_BAD reason=%s", reason);
    return false;
}

} // namespace

// ---------------------------------------------------------------------------
// Initrd (spec §5.2)
// ---------------------------------------------------------------------------

bool Initrd::init(const void* base, uint64_t size) {
    g_initrd.count = 0;
    g_initrd.ready = false;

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
            g_initrd.count = 0;
            return false;
        }
        saw_ustar = true;

        uint64_t fsize = 0;
        if (!parse_octal(hdr->size, sizeof(hdr->size), &fsize)) {
            ttos::drivers::Serial::warn("Initrd: invalid octal size at offset %lu", off);
            g_initrd.count = 0;
            return false;
        }

        off += TAR_BLOCK;
        if (fsize > size - off) {
            ttos::drivers::Serial::warn("Initrd: truncated entry at offset %lu", off);
            g_initrd.count = 0;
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

        (void)ensure_parents(g_initrd, norm);
        if (add_entry(g_initrd, norm, is_dir ? nullptr : payload, is_dir ? 0 : fsize, is_dir)) {
            if (is_file) {
                ++file_count;
            }
        }
    }

    if (!saw_ustar) {
        ttos::drivers::Serial::warn("TTOS_INITRD_MISSING");
        return false;
    }

    zero_page_tail(base, size);   // spec rev 8 §5.2 (MAP_FILE, §4.8 no. 11)
    g_initrd.ready = true;
    ttos::drivers::Serial::ok("TTOS_INITRD_OK files=%lu", static_cast<uint64_t>(file_count));
    return true;
}

bool Initrd::ready() {
    return g_initrd.ready;
}

size_t Initrd::count() {
    return g_initrd.ready ? g_initrd.count : 0;
}

const InitrdEntry* Initrd::at(size_t index) {
    return store_at(g_initrd, index);
}

const InitrdEntry* Initrd::find(const char* rel_path) {
    return store_find(g_initrd, rel_path);
}

// ---------------------------------------------------------------------------
// ModelStore (spec rev 8 §5.13)
// ---------------------------------------------------------------------------

bool ModelStore::init(const void* base, uint64_t size) {
    g_models.count = 0;
    g_models.ready = false;
    g_model_count = 0;

    if (!base) {
        return models_fail("no-module");
    }
    if (size < MODELS_MIN_BYTES || size > MODELS_MAX_BYTES) {
        return models_fail("size");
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
            return models_fail("magic");
        }
        saw_ustar = true;

        uint64_t fsize = 0;
        if (!parse_octal(hdr->size, sizeof(hdr->size), &fsize)) {
            return models_fail("size-field");
        }
        off += TAR_BLOCK;
        if (fsize > size - off) {
            return models_fail("truncated");
        }
        const uint8_t* payload = bytes + off;
        const uint64_t padded = (fsize + (TAR_BLOCK - 1ULL)) & ~(static_cast<uint64_t>(TAR_BLOCK) - 1ULL);
        off = (padded > size - off) ? size : off + padded;

        const char tf = hdr->typeflag;
        const bool is_file = (tf == '0' || tf == '\0');
        const bool is_dir = (tf == '5');
        if (!is_file && !is_dir) {
            continue;   // links, devices, pax headers ... are skipped
        }

        char raw[260];
        if (!raw_tar_path(hdr, raw, sizeof(raw)) || !model_path_allowed(raw)) {
            return models_fail("path");
        }
        char norm[TTOS_PATH_MAX];
        if (!normalize_tar_path(hdr, norm)) {
            return models_fail("path");
        }
        if (!ensure_parents(g_models, norm) ||
            !add_entry(g_models, norm, is_dir ? nullptr : payload, is_dir ? 0 : fsize, is_dir)) {
            return models_fail("too-many-entries");
        }
        if (is_file) {
            ++file_count;
        }
    }

    if (!saw_ustar) {
        return models_fail("empty");
    }

    size_t models = 0;
    for (size_t i = 0; i < g_models.count; ++i) {
        if (is_model_file(g_models.entries[i])) {
            ++models;
        }
    }

    zero_page_tail(base, size);
    g_model_count = models;
    g_models.ready = true;
    ttos::drivers::Serial::ok("TTOS_MODELS_OK files=%lu models=%lu bytes=%lu",
                              static_cast<uint64_t>(file_count), static_cast<uint64_t>(models), size);
    return true;
}

bool ModelStore::ready() {
    return g_models.ready;
}

size_t ModelStore::count() {
    return g_models.ready ? g_models.count : 0;
}

const InitrdEntry* ModelStore::at(size_t index) {
    return store_at(g_models, index);
}

const InitrdEntry* ModelStore::find(const char* rel_path) {
    return store_find(g_models, rel_path);
}

size_t ModelStore::model_count() {
    return g_models.ready ? g_model_count : 0;
}

} // namespace ttos::fs
