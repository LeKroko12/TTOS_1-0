/* TTOS 1.0 - libttos: desktop integration and file system control
 * (spec rev 9 §4.13, §4.14, §10.11)
 *
 * Wrappers around TTOS_SYS_DESKTOP (62) and TTOS_SYS_FS_CTL (63). Path and
 * text arguments are passed with their strlen(). Every wrapper returns the raw
 * kernel result (>= 0 success, TTOS_ERR_* < 0); errno is not touched here.
 */

#include "ttos.h"

#define DESK_PATH_BUF 256u   /* TTOS_DESK_TAKE_PATH needs len >= 256 (spec rev 9 §4.13) */

static int64_t desk_call(uint32_t op, int64_t arg, void* buf, size_t len) {
    return ttos_syscall4(TTOS_SYS_DESKTOP, (uint64_t)op, (uint64_t)arg, (uint64_t)(uintptr_t)buf,
                         (uint64_t)len);
}

int64_t ttos_desk_notify(uint32_t level, const char* text) {
    size_t len = text ? strlen(text) : 0;
    return desk_call(TTOS_DESK_NOTIFY, (int64_t)level, (void*)(uintptr_t)text, len);
}

int64_t ttos_desk_launch(const char* app_id, const char* path_or_null) {
    ttos_desk_launch_t req;
    memset(&req, 0, sizeof(req));
    if (app_id) {
        size_t n = strlen(app_id);
        if (n >= sizeof(req.app_id)) return TTOS_ERR_NAMETOOLONG;
        memcpy(req.app_id, app_id, n);
    }
    if (path_or_null) {
        size_t n = strlen(path_or_null);
        if (n >= sizeof(req.path)) return TTOS_ERR_NAMETOOLONG;
        memcpy(req.path, path_or_null, n);
    }
    return desk_call(TTOS_DESK_LAUNCH, 0, &req, sizeof(req));
}

int64_t ttos_desk_open_path(const char* path) {
    size_t len = path ? strlen(path) : 0;
    return desk_call(TTOS_DESK_OPEN_PATH, 0, (void*)(uintptr_t)path, len);
}

int64_t ttos_desk_take_path(char* buf, size_t cap) {
    if (cap >= DESK_PATH_BUF) return desk_call(TTOS_DESK_TAKE_PATH, 0, buf, cap);

    /* Small caller buffer: take the path into a full-size buffer, then truncate. */
    char tmp[DESK_PATH_BUF];
    int64_t r = desk_call(TTOS_DESK_TAKE_PATH, 0, tmp, sizeof(tmp));
    if (buf && cap > 0) {
        size_t n = 0;
        if (r > 0) {
            n = (size_t)r;
            if (n > cap - 1) n = cap - 1;
            if (n > sizeof(tmp) - 1) n = sizeof(tmp) - 1;
            memcpy(buf, tmp, n);
        }
        buf[n] = '\0';
    }
    memset(tmp, 0, sizeof(tmp));
    return r;
}

int64_t ttos_desk_list_windows(ttos_win_list_entry_t* out, size_t max) {
    return desk_call(TTOS_DESK_LIST_WINDOWS, 0, out, max * sizeof(ttos_win_list_entry_t));
}

int64_t ttos_desk_close_window(uint32_t win_id) {
    return desk_call(TTOS_DESK_CLOSE_WINDOW, (int64_t)win_id, (void*)0, 0);
}

int64_t ttos_desk_perf(ttos_wm_perf_t* out) {
    return desk_call(TTOS_DESK_PERF, 0, out, sizeof(ttos_wm_perf_t));
}

int64_t ttos_desk_unlock_dialog(void) {
    return desk_call(TTOS_DESK_UNLOCK_DIALOG, 0, (void*)0, 0);
}

int64_t ttos_fs_ctl(uint32_t op, void* buf, size_t len) {
    return ttos_syscall3(TTOS_SYS_FS_CTL, (uint64_t)op, (uint64_t)(uintptr_t)buf, (uint64_t)len);
}
