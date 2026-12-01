#include "gui/wm.hpp"

#include "gui/server_internal.hpp"
#include "gui/utf8.hpp"
#include "ttos/abi/types.h"

namespace ttos::gui {

namespace {

// Static 16 KiB buffer in .bss: no dynamic allocation (spec rev 7 sec 6.9).
char     g_clip_buf[Wm::CLIPBOARD_MAX];
size_t   g_clip_len   = 0;
uint32_t g_clip_owner = 0;
uint64_t g_clip_seq   = 0;

} // namespace

namespace detail {
uint32_t clipboard_owner() { return g_clip_owner; }
uint64_t clipboard_seq()   { return g_clip_seq; }
} // namespace detail

size_t Wm::clipboard_get(char* out, size_t cap) {
    if (out && cap > 0 && g_clip_len > 0) {
        size_t n = (g_clip_len < cap) ? g_clip_len : cap;
        for (size_t i = 0; i < n; ++i) {
            out[i] = g_clip_buf[i];
        }
    }
    return g_clip_len;
}

int32_t Wm::clipboard_set(const char* data, size_t len, uint32_t owner_pid) {
    if (len > CLIPBOARD_MAX) {
        return TTOS_ERR_TOOBIG;
    }
    if (len == 0) {
        clipboard_clear();
        return TTOS_OK;
    }
    if (!data || !utf8::is_valid_no_nul(data, len)) {
        return TTOS_ERR_INVAL;
    }

    // Zero-fill previous content before overwriting (spec rev 7 §6.9).
    if (g_clip_len > 0) {
        detail::secure_zero(g_clip_buf, g_clip_len);
    }

    for (size_t i = 0; i < len; ++i) {
        g_clip_buf[i] = data[i];
    }
    g_clip_len   = len;
    g_clip_owner = owner_pid;
    ++g_clip_seq;
    return TTOS_OK;
}

void Wm::clipboard_clear() {
    detail::secure_zero(g_clip_buf, sizeof(g_clip_buf));
    g_clip_len   = 0;
    g_clip_owner = 0;
    ++g_clip_seq;
}

size_t Wm::clipboard_size() {
    return g_clip_len;
}

} // namespace ttos::gui
