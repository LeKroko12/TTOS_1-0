/* TTOS 1.0 - libttos clipboard API (spec rev 7 §4.7, §10.9)
 *
 * Thin wrappers around the raw syscall TTOS_SYS_CLIPBOARD (28). The kernel
 * result is returned unchanged (>= 0 success, TTOS_ERR_* < 0); errno is not
 * touched. Content is UTF-8 text without NUL; get never appends a NUL.
 */

#include "ttos.h"

int64_t ttos_clipboard_get(char* buf, size_t cap) {
    return ttos_syscall3(TTOS_SYS_CLIPBOARD, (uint64_t)TTOS_CLIP_GET, (uint64_t)(uintptr_t)buf,
                         (uint64_t)cap);
}

int64_t ttos_clipboard_set(const char* data, size_t len) {
    return ttos_syscall3(TTOS_SYS_CLIPBOARD, (uint64_t)TTOS_CLIP_SET, (uint64_t)(uintptr_t)data,
                         (uint64_t)len);
}

int64_t ttos_clipboard_clear(void) {
    return ttos_syscall3(TTOS_SYS_CLIPBOARD, (uint64_t)TTOS_CLIP_CLEAR, 0, 0);
}
