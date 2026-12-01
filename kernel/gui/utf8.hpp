#pragma once

// TTOS 1.0 - Internal UTF-8 validation, decoding and codepoint navigation helpers
//
// INTERNAL HEADER: included ONLY by kernel/gui/ sources (spec rev 7 sec 6.9, 6.10).

#include <stddef.h>
#include <stdint.h>

namespace ttos::gui::utf8 {

inline bool is_cont(uint8_t b) {
    return (b & 0xC0U) == 0x80U;
}

// Strict UTF-8 validation for the clipboard (spec rev 7 §6.9):
// rejects overlong encodings, UTF-16 surrogates (U+D800..U+DFFF),
// codepoints > U+10FFFF, truncated sequences and NUL bytes.
inline bool is_valid_no_nul(const char* data, size_t len) {
    if (len == 0) {
        return true;
    }
    if (!data) {
        return false;
    }
    const auto* s = reinterpret_cast<const uint8_t*>(data);
    size_t i = 0;
    while (i < len) {
        uint8_t b0 = s[i];
        if (b0 == 0x00U) {
            return false;
        }
        if (b0 < 0x80U) {
            ++i;
            continue;
        }
        if (b0 >= 0xC2U && b0 <= 0xDFU) {
            if (i + 1 >= len || !is_cont(s[i + 1])) {
                return false;
            }
            i += 2;
            continue;
        }
        if (b0 >= 0xE0U && b0 <= 0xEFU) {
            if (i + 2 >= len) {
                return false;
            }
            uint8_t b1 = s[i + 1];
            uint8_t b2 = s[i + 2];
            uint8_t lo = (b0 == 0xE0U) ? 0xA0U : 0x80U;
            uint8_t hi = (b0 == 0xEDU) ? 0x9FU : 0xBFU;
            if (b1 < lo || b1 > hi || !is_cont(b2)) {
                return false;
            }
            i += 3;
            continue;
        }
        if (b0 >= 0xF0U && b0 <= 0xF4U) {
            if (i + 3 >= len) {
                return false;
            }
            uint8_t b1 = s[i + 1];
            uint8_t b2 = s[i + 2];
            uint8_t b3 = s[i + 3];
            uint8_t lo = (b0 == 0xF0U) ? 0x90U : 0x80U;
            uint8_t hi = (b0 == 0xF4U) ? 0x8FU : 0xBFU;
            if (b1 < lo || b1 > hi || !is_cont(b2) || !is_cont(b3)) {
                return false;
            }
            i += 4;
            continue;
        }
        return false;
    }
    return true;
}

// Decodes the next UTF-8 codepoint from s[0..len).
// - Returns number of bytes consumed (>= 1) on normal or invalid byte.
// - Returns 0 and sets *truncated = true if a valid lead sequence is truncated
//   at the end of s[0..len) (spec rev 7 §6.10: do not draw truncated tail).
// - On invalid byte / sequence, sets *out_cp = 0xFFFD and consumes the maximal
//   ill-formed subpart (1 byte for invalid lead / stray continuation).
inline size_t decode_next(const uint8_t* s, size_t len, uint32_t* out_cp, bool* truncated) {
    if (truncated) *truncated = false;
    if (!s || len == 0) {
        if (out_cp) *out_cp = 0;
        return 0;
    }

    uint8_t b0 = s[0];
    if (b0 < 0x80U) {
        if (out_cp) *out_cp = b0;
        return 1;
    }

    if (b0 >= 0xC2U && b0 <= 0xDFU) {
        if (len < 2) {
            if (truncated) *truncated = true;
            return 0;
        }
        uint8_t b1 = s[1];
        if (!is_cont(b1)) {
            if (out_cp) *out_cp = 0xFFFDU;
            return 1;
        }
        if (out_cp) {
            *out_cp = (static_cast<uint32_t>(b0 & 0x1FU) << 6) |
                      static_cast<uint32_t>(b1 & 0x3FU);
        }
        return 2;
    }

    if (b0 >= 0xE0U && b0 <= 0xEFU) {
        if (len < 2) {
            if (truncated) *truncated = true;
            return 0;
        }
        uint8_t b1 = s[1];
        uint8_t lo = (b0 == 0xE0U) ? 0xA0U : 0x80U;
        uint8_t hi = (b0 == 0xEDU) ? 0x9FU : 0xBFU;
        if (b1 < lo || b1 > hi) {
            if (out_cp) *out_cp = 0xFFFDU;
            return 1;
        }
        if (len < 3) {
            if (truncated) *truncated = true;
            return 0;
        }
        uint8_t b2 = s[2];
        if (!is_cont(b2)) {
            if (out_cp) *out_cp = 0xFFFDU;
            return 2;
        }
        if (out_cp) {
            *out_cp = (static_cast<uint32_t>(b0 & 0x0FU) << 12) |
                      (static_cast<uint32_t>(b1 & 0x3FU) << 6) |
                      static_cast<uint32_t>(b2 & 0x3FU);
        }
        return 3;
    }

    if (b0 >= 0xF0U && b0 <= 0xF4U) {
        if (len < 2) {
            if (truncated) *truncated = true;
            return 0;
        }
        uint8_t b1 = s[1];
        uint8_t lo = (b0 == 0xF0U) ? 0x90U : 0x80U;
        uint8_t hi = (b0 == 0xF4U) ? 0x8FU : 0xBFU;
        if (b1 < lo || b1 > hi) {
            if (out_cp) *out_cp = 0xFFFDU;
            return 1;
        }
        if (len < 3) {
            if (truncated) *truncated = true;
            return 0;
        }
        uint8_t b2 = s[2];
        if (!is_cont(b2)) {
            if (out_cp) *out_cp = 0xFFFDU;
            return 2;
        }
        if (len < 4) {
            if (truncated) *truncated = true;
            return 0;
        }
        uint8_t b3 = s[3];
        if (!is_cont(b3)) {
            if (out_cp) *out_cp = 0xFFFDU;
            return 3;
        }
        if (out_cp) {
            *out_cp = (static_cast<uint32_t>(b0 & 0x07U) << 18) |
                      (static_cast<uint32_t>(b1 & 0x3FU) << 12) |
                      (static_cast<uint32_t>(b2 & 0x3FU) << 6) |
                      static_cast<uint32_t>(b3 & 0x3FU);
        }
        return 4;
    }

    // Invalid lead byte (0x80..0xC1, 0xF5..0xFF)
    if (out_cp) *out_cp = 0xFFFDU;
    return 1;
}

inline size_t next_cp(const char* buf, size_t len, size_t pos) {
    if (!buf || pos >= len) {
        return len;
    }
    const auto* s = reinterpret_cast<const uint8_t*>(buf + pos);
    uint32_t cp = 0;
    bool trunc = false;
    size_t step = decode_next(s, len - pos, &cp, &trunc);
    if (step == 0) {
        return len;
    }
    return pos + step;
}

inline size_t prev_cp(const char* buf, size_t pos) {
    if (!buf || pos == 0) {
        return 0;
    }
    size_t p = pos - 1;
    size_t back = 0;
    while (p > 0 && back < 3 && is_cont(static_cast<uint8_t>(buf[p]))) {
        --p;
        ++back;
    }
    return p;
}

inline size_t snap_boundary(const char* buf, size_t len, size_t pos) {
    if (!buf || len == 0) {
        return 0;
    }
    if (pos >= len) {
        return len;
    }
    size_t back = 0;
    while (pos > 0 && back < 3 && is_cont(static_cast<uint8_t>(buf[pos]))) {
        --pos;
        ++back;
    }
    return pos;
}

inline size_t count_cps(const char* buf, size_t len) {
    if (!buf || len == 0) {
        return 0;
    }
    const auto* s = reinterpret_cast<const uint8_t*>(buf);
    size_t pos = 0;
    size_t count = 0;
    while (pos < len) {
        uint32_t cp = 0;
        bool trunc = false;
        size_t step = decode_next(s + pos, len - pos, &cp, &trunc);
        if (step == 0) {
            break;
        }
        pos += step;
        ++count;
    }
    return count;
}

inline size_t byte_offset_for_col(const char* buf, size_t len, size_t col) {
    if (!buf || len == 0 || col == 0) {
        return 0;
    }
    size_t pos = 0;
    size_t cur = 0;
    while (pos < len && cur < col) {
        size_t next = next_cp(buf, len, pos);
        if (next == pos) {
            break;
        }
        pos = next;
        ++cur;
    }
    return pos;
}

// Returns largest prefix length <= min(len, max_bytes) ending on a valid UTF-8 boundary.
inline size_t truncate_boundary(const char* buf, size_t len, size_t max_bytes) {
    if (!buf || len == 0 || max_bytes == 0) {
        return 0;
    }
    size_t limit = (len < max_bytes) ? len : max_bytes;
    const auto* s = reinterpret_cast<const uint8_t*>(buf);
    size_t pos = 0;
    while (pos < limit) {
        uint32_t cp = 0;
        bool trunc = false;
        size_t step = decode_next(s + pos, limit - pos, &cp, &trunc);
        if (step == 0 || pos + step > limit) {
            break;
        }
        pos += step;
    }
    return pos;
}

inline bool is_printable_cp(uint32_t cp) {
    if (cp >= 0x20U && cp <= 0x7EU) {
        return true;
    }
    if (cp >= 0xA0U && cp <= 0xFFFFU && !(cp >= 0xD800U && cp <= 0xDFFFU)) {
        return true;
    }
    return false;
}

inline size_t encode_cp(uint32_t cp, char out[4]) {
    if (!out || cp > 0x10FFFFU || (cp >= 0xD800U && cp <= 0xDFFFU)) {
        return 0;
    }
    if (cp < 0x80U) {
        out[0] = static_cast<char>(cp);
        return 1;
    }
    if (cp < 0x800U) {
        out[0] = static_cast<char>(0xC0U | (cp >> 6));
        out[1] = static_cast<char>(0x80U | (cp & 0x3FU));
        return 2;
    }
    if (cp < 0x10000U) {
        out[0] = static_cast<char>(0xE0U | (cp >> 12));
        out[1] = static_cast<char>(0x80U | ((cp >> 6) & 0x3FU));
        out[2] = static_cast<char>(0x80U | (cp & 0x3FU));
        return 3;
    }
    out[0] = static_cast<char>(0xF0U | (cp >> 18));
    out[1] = static_cast<char>(0x80U | ((cp >> 12) & 0x3FU));
    out[2] = static_cast<char>(0x80U | ((cp >> 6) & 0x3FU));
    out[3] = static_cast<char>(0x80U | (cp & 0x3FU));
    return 4;
}

} // namespace ttos::gui::utf8
