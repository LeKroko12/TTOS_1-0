#pragma once

#include <stddef.h>
#include <stdint.h>

namespace ttos::apps::util {

inline void mem_zero(void* dst, size_t n) {
    auto* p = static_cast<uint8_t*>(dst);
    for (size_t i = 0; i < n; ++i) {
        p[i] = 0;
    }
}

inline void mem_set(void* dst, uint8_t val, size_t n) {
    auto* p = static_cast<uint8_t*>(dst);
    for (size_t i = 0; i < n; ++i) {
        p[i] = val;
    }
}

inline void mem_copy(void* dst, const void* src, size_t n) {
    auto* d = static_cast<uint8_t*>(dst);
    const auto* s = static_cast<const uint8_t*>(src);
    for (size_t i = 0; i < n; ++i) {
        d[i] = s[i];
    }
}

inline void secure_zero(void* dst, size_t n) {
    volatile uint8_t* p = static_cast<volatile uint8_t*>(dst);
    for (size_t i = 0; i < n; ++i) {
        p[i] = 0;
    }
}

inline char char_lower(char c) {
    if (c >= 'A' && c <= 'Z') {
        return static_cast<char>(c - 'A' + 'a');
    }
    return c;
}

inline char char_upper(char c) {
    if (c >= 'a' && c <= 'z') {
        return static_cast<char>(c - 'a' + 'A');
    }
    return c;
}

inline bool is_space(char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

inline bool is_digit(char c) {
    return c >= '0' && c <= '9';
}

inline bool is_alpha(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}

inline bool is_alnum(char c) {
    return is_alpha(c) || is_digit(c);
}

inline size_t str_len(const char* s) {
    if (!s) {
        return 0;
    }
    size_t n = 0;
    while (s[n] != '\0') {
        ++n;
    }
    return n;
}

inline bool str_eq(const char* a, const char* b) {
    if (!a || !b) {
        return a == b;
    }
    size_t i = 0;
    while (a[i] != '\0' && b[i] != '\0') {
        if (a[i] != b[i]) {
            return false;
        }
        ++i;
    }
    return a[i] == b[i];
}

inline bool str_eq_ci(const char* a, const char* b) {
    if (!a || !b) {
        return a == b;
    }
    size_t i = 0;
    while (a[i] != '\0' && b[i] != '\0') {
        if (char_lower(a[i]) != char_lower(b[i])) {
            return false;
        }
        ++i;
    }
    return a[i] == b[i];
}

inline int str_cmp_ci(const char* a, const char* b) {
    if (!a) a = "";
    if (!b) b = "";
    size_t i = 0;
    while (a[i] != '\0' && b[i] != '\0') {
        char ca = char_lower(a[i]);
        char cb = char_lower(b[i]);
        if (ca != cb) {
            return static_cast<int>(static_cast<uint8_t>(ca)) -
                   static_cast<int>(static_cast<uint8_t>(cb));
        }
        ++i;
    }
    return static_cast<int>(static_cast<uint8_t>(char_lower(a[i]))) -
           static_cast<int>(static_cast<uint8_t>(char_lower(b[i])));
}

inline bool str_starts_with(const char* s, const char* prefix) {
    if (!s || !prefix) {
        return false;
    }
    size_t i = 0;
    while (prefix[i] != '\0') {
        if (s[i] != prefix[i]) {
            return false;
        }
        ++i;
    }
    return true;
}

inline bool str_starts_with_ci(const char* s, const char* prefix) {
    if (!s || !prefix) {
        return false;
    }
    size_t i = 0;
    while (prefix[i] != '\0') {
        if (s[i] == '\0' || char_lower(s[i]) != char_lower(prefix[i])) {
            return false;
        }
        ++i;
    }
    return true;
}

inline bool str_contains_ci(const char* hay, const char* needle) {
    if (!hay || !needle) {
        return false;
    }
    if (needle[0] == '\0') {
        return true;
    }
    for (size_t i = 0; hay[i] != '\0'; ++i) {
        size_t j = 0;
        while (needle[j] != '\0' && hay[i + j] != '\0' &&
               char_lower(hay[i + j]) == char_lower(needle[j])) {
            ++j;
        }
        if (needle[j] == '\0') {
            return true;
        }
    }
    return false;
}

inline bool ends_with_ci(const char* s, const char* suffix) {
    if (!s || !suffix) {
        return false;
    }
    size_t sl = str_len(s);
    size_t xl = str_len(suffix);
    if (xl > sl) {
        return false;
    }
    return str_eq_ci(s + (sl - xl), suffix);
}

inline size_t str_copy(char* dst, size_t cap, const char* src) {
    if (!dst || cap == 0) {
        return 0;
    }
    if (!src) {
        dst[0] = '\0';
        return 0;
    }
    size_t i = 0;
    while (src[i] != '\0' && i + 1 < cap) {
        dst[i] = src[i];
        ++i;
    }
    dst[i] = '\0';
    return i;
}

inline size_t str_append(char* dst, size_t pos, size_t cap, const char* src) {
    if (!dst || cap == 0) {
        return 0;
    }
    if (pos >= cap) {
        dst[cap - 1] = '\0';
        return cap - 1;
    }
    if (!src) {
        dst[pos] = '\0';
        return pos;
    }
    while (*src != '\0' && pos + 1 < cap) {
        dst[pos++] = *src++;
    }
    dst[pos] = '\0';
    return pos;
}

inline size_t str_append_char(char* dst, size_t pos, size_t cap, char c) {
    if (!dst || cap == 0) {
        return 0;
    }
    if (pos + 1 < cap) {
        dst[pos++] = c;
    }
    if (pos < cap) {
        dst[pos] = '\0';
    } else {
        dst[cap - 1] = '\0';
    }
    return pos;
}

inline size_t str_append_uint(char* dst, size_t pos, size_t cap, uint64_t val) {
    char tmp[24];
    int len = 0;
    if (val == 0) {
        tmp[len++] = '0';
    } else {
        while (val > 0 && len < 23) {
            tmp[len++] = static_cast<char>('0' + (val % 10ULL));
            val /= 10ULL;
        }
    }
    for (int i = len - 1; i >= 0; --i) {
        pos = str_append_char(dst, pos, cap, tmp[i]);
    }
    return pos;
}

inline size_t str_append_uint_pad(char* dst, size_t pos, size_t cap, uint64_t val, int width, char pad) {
    char tmp[24];
    int len = 0;
    if (val == 0) {
        tmp[len++] = '0';
    } else {
        while (val > 0 && len < 23) {
            tmp[len++] = static_cast<char>('0' + (val % 10ULL));
            val /= 10ULL;
        }
    }
    for (int i = len; i < width; ++i) {
        pos = str_append_char(dst, pos, cap, pad);
    }
    for (int i = len - 1; i >= 0; --i) {
        pos = str_append_char(dst, pos, cap, tmp[i]);
    }
    return pos;
}

inline size_t str_append_int(char* dst, size_t pos, size_t cap, int64_t val) {
    if (val < 0) {
        pos = str_append_char(dst, pos, cap, '-');
        uint64_t abs_v = static_cast<uint64_t>(-(val + 1)) + 1ULL;
        return str_append_uint(dst, pos, cap, abs_v);
    }
    return str_append_uint(dst, pos, cap, static_cast<uint64_t>(val));
}

inline size_t str_append_hex(char* dst, size_t pos, size_t cap, uint64_t val, int min_digits, bool upper) {
    const char* digits = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    char tmp[20];
    int len = 0;
    if (val == 0) {
        tmp[len++] = '0';
    } else {
        while (val > 0 && len < 16) {
            tmp[len++] = digits[val & 0xFULL];
            val >>= 4;
        }
    }
    while (len < min_digits && len < 16) {
        tmp[len++] = '0';
    }
    for (int i = len - 1; i >= 0; --i) {
        pos = str_append_char(dst, pos, cap, tmp[i]);
    }
    return pos;
}

inline bool parse_uint(const char* s, uint64_t* out) {
    if (!s || !*s || !out) {
        return false;
    }
    while (is_space(*s)) {
        ++s;
    }
    if (!is_digit(*s)) {
        return false;
    }
    uint64_t v = 0;
    while (is_digit(*s)) {
        uint64_t d = static_cast<uint64_t>(*s - '0');
        if (v > (UINT64_MAX - d) / 10ULL) {
            return false;
        }
        v = v * 10ULL + d;
        ++s;
    }
    while (is_space(*s)) {
        ++s;
    }
    if (*s != '\0') {
        return false;
    }
    *out = v;
    return true;
}

inline const char* basename_ptr(const char* path) {
    if (!path) {
        return "";
    }
    const char* last = path;
    for (const char* p = path; *p != '\0'; ++p) {
        if (*p == '/') {
            last = p + 1;
        }
    }
    return last;
}

inline const char* extname_ptr(const char* path) {
    const char* base = basename_ptr(path);
    const char* dot = nullptr;
    for (const char* p = base; *p != '\0'; ++p) {
        if (*p == '.' && p != base) {
            dot = p + 1;
        }
    }
    if (!dot || *dot == '\0') {
        return nullptr;
    }
    return dot;
}

inline void dirname_copy(const char* path, char* out, size_t cap) {
    if (!out || cap == 0) {
        return;
    }
    if (!path || path[0] != '/') {
        str_copy(out, cap, "/");
        return;
    }
    size_t len = str_len(path);
    while (len > 1 && path[len - 1] == '/') {
        --len;
    }
    size_t slash = 0;
    for (size_t i = 0; i < len; ++i) {
        if (path[i] == '/') {
            slash = i;
        }
    }
    if (slash == 0) {
        str_copy(out, cap, "/");
        return;
    }
    size_t take = (slash + 1 < cap) ? slash : (cap - 1);
    for (size_t i = 0; i < take; ++i) {
        out[i] = path[i];
    }
    out[take] = '\0';
}

inline void join_path(const char* dir, const char* name, char* out, size_t cap) {
    if (!out || cap == 0) {
        return;
    }
    size_t p = str_copy(out, cap, dir ? dir : "/");
    if (p == 0) {
        p = str_copy(out, cap, "/");
    }
    if (p > 0 && out[p - 1] != '/') {
        p = str_append_char(out, p, cap, '/');
    }
    if (name) {
        while (*name == '/') {
            ++name;
        }
        str_append(out, p, cap, name);
    }
}

inline void format_bytes(char* buf, size_t cap, uint64_t bytes) {
    size_t p = 0;
    if (bytes < 1024ULL) {
        p = str_append_uint(buf, p, cap, bytes);
        str_append(buf, p, cap, " B");
    } else if (bytes < 1024ULL * 1024ULL) {
        p = str_append_uint(buf, p, cap, bytes / 1024ULL);
        str_append(buf, p, cap, " KiB");
    } else {
        p = str_append_uint(buf, p, cap, bytes / (1024ULL * 1024ULL));
        str_append(buf, p, cap, " MiB");
    }
}

inline void format_uptime(char* buf, size_t cap, uint64_t total_sec) {
    uint64_t h = total_sec / 3600ULL;
    uint64_t m = (total_sec / 60ULL) % 60ULL;
    uint64_t s = total_sec % 60ULL;
    size_t p = 0;
    p = str_append_uint_pad(buf, p, cap, h, 2, '0');
    p = str_append_char(buf, p, cap, ':');
    p = str_append_uint_pad(buf, p, cap, m, 2, '0');
    p = str_append_char(buf, p, cap, ':');
    str_append_uint_pad(buf, p, cap, s, 2, '0');
}

inline void bytes_to_hex(const uint8_t* data, size_t len, char* out, size_t cap, bool upper = false) {
    if (!out || cap == 0) {
        return;
    }
    const char* digits = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    size_t p = 0;
    for (size_t i = 0; i < len && p + 2 < cap; ++i) {
        out[p++] = digits[(data[i] >> 4) & 0x0FU];
        out[p++] = digits[data[i] & 0x0FU];
    }
    out[p] = '\0';
}

inline bool parse_ipv4(const char* s, uint8_t out[4]) {
    if (!s || !out) {
        return false;
    }
    size_t idx = 0;
    for (int oct = 0; oct < 4; ++oct) {
        if (!is_digit(s[idx])) {
            return false;
        }
        uint32_t val = 0;
        size_t digits = 0;
        while (is_digit(s[idx])) {
            val = val * 10U + static_cast<uint32_t>(s[idx] - '0');
            if (val > 255U || ++digits > 3) {
                return false;
            }
            ++idx;
        }
        out[oct] = static_cast<uint8_t>(val);
        if (oct < 3) {
            if (s[idx] != '.') {
                return false;
            }
            ++idx;
        }
    }
    return s[idx] == '\0';
}

inline size_t format_ipv4(const uint8_t addr[4], char* out, size_t cap) {
    if (!out || cap == 0 || !addr) {
        return 0;
    }
    size_t p = 0;
    for (int i = 0; i < 4; ++i) {
        if (i > 0) {
            p = str_append_char(out, p, cap, '.');
        }
        p = str_append_uint(out, p, cap, addr[i]);
    }
    return p;
}

inline size_t format_mac(const uint8_t mac[6], char* out, size_t cap) {
    if (!out || cap == 0 || !mac) {
        return 0;
    }
    size_t p = 0;
    for (int i = 0; i < 6; ++i) {
        if (i > 0) {
            p = str_append_char(out, p, cap, ':');
        }
        p = str_append_hex(out, p, cap, mac[i], 2, false);
    }
    return p;
}

inline void format_rate(char* buf, size_t cap, uint32_t rate_bps) {
    if (!buf || cap == 0) {
        return;
    }
    size_t p = 0;
    if (rate_bps < 1000U) {
        p = str_append_uint(buf, p, cap, rate_bps);
        str_append_char(buf, p, cap, 'B');
    } else if (rate_bps < 10000U) {
        uint32_t whole = rate_bps / 1000U;
        uint32_t frac = (rate_bps % 1000U) / 100U;
        p = str_append_uint(buf, p, cap, whole);
        p = str_append_char(buf, p, cap, '.');
        p = str_append_uint(buf, p, cap, frac);
        str_append_char(buf, p, cap, 'K');
    } else if (rate_bps < 1000000U) {
        p = str_append_uint(buf, p, cap, rate_bps / 1000U);
        str_append_char(buf, p, cap, 'K');
    } else {
        uint32_t whole = rate_bps / 1000000U;
        uint32_t frac = (rate_bps % 1000000U) / 100000U;
        p = str_append_uint(buf, p, cap, whole);
        p = str_append_char(buf, p, cap, '.');
        p = str_append_uint(buf, p, cap, frac);
        str_append_char(buf, p, cap, 'M');
    }
}

inline size_t utf8_to_ascii(const char* src, size_t src_len, char* dst, size_t cap) {
    if (!dst || cap == 0) {
        return 0;
    }
    if (!src) {
        dst[0] = '\0';
        return 0;
    }
    size_t i = 0;
    size_t out = 0;
    while (i < src_len && out + 1 < cap) {
        uint8_t b0 = static_cast<uint8_t>(src[i]);
        if (b0 < 0x80U) {
            if (b0 == '\n' || (b0 >= 0x20U && b0 <= 0x7EU)) {
                dst[out++] = static_cast<char>(b0);
            }
            ++i;
            continue;
        }
        uint32_t cp = 0xFFFD;
        size_t adv = 1;
        if ((b0 & 0xE0U) == 0xC0U && i + 1 < src_len) {
            uint8_t b1 = static_cast<uint8_t>(src[i + 1]);
            if ((b1 & 0xC0U) == 0x80U) {
                cp = ((b0 & 0x1FU) << 6) | (b1 & 0x3FU);
                adv = 2;
            }
        } else if ((b0 & 0xF0U) == 0xE0U && i + 2 < src_len) {
            uint8_t b1 = static_cast<uint8_t>(src[i + 1]);
            uint8_t b2 = static_cast<uint8_t>(src[i + 2]);
            if ((b1 & 0xC0U) == 0x80U && (b2 & 0xC0U) == 0x80U) {
                cp = ((b0 & 0x0FU) << 12) | ((b1 & 0x3FU) << 6) | (b2 & 0x3FU);
                adv = 3;
            }
        } else if ((b0 & 0xF8U) == 0xF0U && i + 3 < src_len) {
            uint8_t b1 = static_cast<uint8_t>(src[i + 1]);
            uint8_t b2 = static_cast<uint8_t>(src[i + 2]);
            uint8_t b3 = static_cast<uint8_t>(src[i + 3]);
            if ((b1 & 0xC0U) == 0x80U && (b2 & 0xC0U) == 0x80U && (b3 & 0xC0U) == 0x80U) {
                cp = ((b0 & 0x07U) << 18) | ((b1 & 0x3FU) << 12) | ((b2 & 0x3FU) << 6) | (b3 & 0x3FU);
                adv = 4;
            }
        }
        i += adv;
        const char* rep = nullptr;
        switch (cp) {
            case 0x00E4: rep = "ae"; break;
            case 0x00F6: rep = "oe"; break;
            case 0x00FC: rep = "ue"; break;
            case 0x00C4: rep = "Ae"; break;
            case 0x00D6: rep = "Oe"; break;
            case 0x00DC: rep = "Ue"; break;
            case 0x00DF: rep = "ss"; break;
            default: break;
        }
        if (rep) {
            if (out + 2 < cap) {
                dst[out++] = rep[0];
                dst[out++] = rep[1];
            } else {
                break;
            }
        } else {
            dst[out++] = '?';
        }
    }
    dst[out] = '\0';
    return out;
}

// Spotlight -> TT-Term / TT-AI and TT-AI -> TT-Sec internal handoff queues (no global constructors).
void enqueue_term_command(const char* cmd);
bool dequeue_term_command(char* out, size_t cap);
void enqueue_ai_query(const char* text);
bool dequeue_ai_query(char* out, size_t cap);
void enqueue_sec_scan(const char* target, const char* ports);
bool dequeue_sec_scan(char* target_out, size_t target_cap, char* ports_out, size_t ports_cap);

} // namespace ttos::apps::util
