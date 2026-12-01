#include "syscall/syscall.hpp"
#include "gui/wm.hpp"
#include "mm/heap.hpp"
#include "ttos/abi/caps.h"
#include "ttos/abi/syscall.h"

/*
 * TTOS 1.0 - Syscall 28 CLIPBOARD (spec rev 7 §4.4, §4.5, §4.7).
 *
 * int64 CLIPBOARD(uint32 op, void* buf, size_t len)
 *   GET   : copies min(len, size) bytes (no NUL), returns the full size
 *   SET   : replaces the content with buf[0..len) (UTF-8, no NUL), len 0 clears
 *   CLEAR : zero-fills and empties the clipboard
 *
 * Access: the owner of the focused window (Wm::focused_pid) is allowed without
 * a prompt, every other process needs TTOS_CAP_CLIPBOARD (ASK, prompt flow
 * spec §9.4). Data is staged in a kmalloc buffer (16 KiB would break the 2 KiB
 * stack budget, spec rev 7 §4.5) that is zeroed before it is freed. Clipboard
 * contents are never logged.
 */

static_assert(TTOS_SYS_CLIPBOARD == 28, "CLIPBOARD is syscall 28 (spec rev 7 4.4)");
static_assert(TTOS_CLIP_MAX == ttos::gui::Wm::CLIPBOARD_MAX, "clipboard size (spec rev 7 6.9)");

namespace ttos::sys::detail {

namespace {

using ttos::gui::Wm;
using ttos::proc::detail::Task;

// Focus rule or TTOS_CAP_CLIPBOARD (spec rev 7 §4.7 item 2). A prompt that is
// already open for this syscall is always resolved through require_cap so that
// a focus change while waiting cannot leave the prompt dangling.
int64_t clip_access(Task* t) {
    const bool prompt_pending = t->restart.valid && t->restart.prompt_id > 0 &&
                                t->restart.prompt_cap == TTOS_CAP_CLIPBOARD;
    if (!prompt_pending && t->pid != 0 && t->pid == Wm::focused_pid()) {
        return TTOS_OK;
    }
    return require_cap(t, TTOS_CAP_CLIPBOARD);
}

void free_zeroed(char* buf, size_t len) {
    if (!buf) {
        return;
    }
    proc::detail::mem_zero(buf, len);
    kfree(buf);
}

int64_t clip_get(uint64_t buf_u, uint64_t len) {
    // len 0: any pointer is allowed, only the size is returned (spec rev 7 §4.7.3).
    if (len > 0 && !user_range_ok(buf_u, static_cast<size_t>(len), true)) {
        return TTOS_ERR_FAULT;
    }
    const size_t size = Wm::clipboard_size();
    if (len == 0 || size == 0) {
        return static_cast<int64_t>(size);
    }
    const size_t n = (len < size) ? static_cast<size_t>(len) : size;

    auto* tmp = static_cast<char*>(kmalloc(n));
    if (!tmp) {
        return TTOS_ERR_NOMEM;
    }
    const size_t full = Wm::clipboard_get(tmp, n);
    const size_t copy = (full < n) ? full : n;
    const int64_t rc = copy_to_user(buf_u, tmp, copy);
    free_zeroed(tmp, n);
    if (rc != TTOS_OK) {
        return rc;
    }
    return static_cast<int64_t>(full);
}

int64_t clip_set(Task* t, uint64_t buf_u, uint64_t len) {
    if (len > TTOS_CLIP_MAX) {
        return TTOS_ERR_TOOBIG;
    }
    if (len == 0) {
        static const char EMPTY[1] = {'\0'};
        const int32_t rc = Wm::clipboard_set(EMPTY, 0, t->pid);
        return (rc < 0) ? static_cast<int64_t>(rc) : TTOS_OK;
    }
    const size_t n = static_cast<size_t>(len);
    if (!user_range_ok(buf_u, n, false)) {
        return TTOS_ERR_FAULT;
    }

    auto* tmp = static_cast<char*>(kmalloc(n));
    if (!tmp) {
        return TTOS_ERR_NOMEM;
    }
    int64_t rc = copy_from_user(tmp, buf_u, n);
    if (rc == TTOS_OK) {
        // Wm validates UTF-8 / NUL and leaves the content unchanged on INVAL.
        const int32_t src = Wm::clipboard_set(tmp, n, t->pid);
        rc = (src < 0) ? static_cast<int64_t>(src) : TTOS_OK;
    }
    free_zeroed(tmp, n);
    return rc;
}

} // namespace

int64_t sys_clipboard(Task* t, uint64_t op_u, uint64_t buf_u, uint64_t len) {
    const uint32_t op = static_cast<uint32_t>(op_u);
    if (op != TTOS_CLIP_GET && op != TTOS_CLIP_SET && op != TTOS_CLIP_CLEAR) {
        return TTOS_ERR_INVAL;
    }

    const int64_t acc = clip_access(t);
    if (acc != TTOS_OK) {
        return acc;   // TTOS_ERR_PERM or SYS_BLOCK (prompt pending)
    }

    switch (op) {
        case TTOS_CLIP_GET:
            return clip_get(buf_u, len);
        case TTOS_CLIP_SET:
            return clip_set(t, buf_u, len);
        default:
            Wm::clipboard_clear();
            return TTOS_OK;
    }
}

} // namespace ttos::sys::detail
