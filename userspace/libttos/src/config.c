/* TTOS 1.0 - libttos: system configuration, network administration, handoffs
 * (spec rev 10 §4.13, §4.15, §4.16, §10.12)
 *
 * Wrappers around TTOS_SYS_SYS_CONFIG (64), TTOS_SYS_NET_ADMIN (65) and the
 * TTOS_SYS_DESKTOP operations LIST_APPS (9), HANDOFF (10) and TAKE_HANDOFF (11).
 * Every wrapper returns the raw kernel result (>= 0 success, TTOS_ERR_* < 0);
 * errno is not touched here.
 */

#include "ttos.h"

_Static_assert(sizeof(ttos_sysconfig_t) == 48, "TTOS_CFG_GET expects len 48");
_Static_assert(sizeof(ttos_app_entry_t) == 64, "TTOS_DESK_LIST_APPS expects 64-byte entries");
_Static_assert(sizeof(ttos_desk_handoff_t) == 4448, "TTOS_DESK_HANDOFF expects len 4448");

int64_t ttos_sys_config(uint32_t op, int64_t arg, void* buf, size_t len) {
    return ttos_syscall4(TTOS_SYS_SYS_CONFIG, (uint64_t)op, (uint64_t)arg,
                         (uint64_t)(uintptr_t)buf, (uint64_t)len);
}

int64_t ttos_cfg_get(ttos_sysconfig_t* out) {
    return ttos_sys_config(TTOS_CFG_GET, 0, out, 48);
}

int64_t ttos_net_admin(uint32_t op, int64_t arg, void* buf, size_t len) {
    return ttos_syscall4(TTOS_SYS_NET_ADMIN, (uint64_t)op, (uint64_t)arg,
                         (uint64_t)(uintptr_t)buf, (uint64_t)len);
}

static int64_t desk_call(uint32_t op, int64_t arg, void* buf, size_t len) {
    return ttos_syscall4(TTOS_SYS_DESKTOP, (uint64_t)op, (uint64_t)arg, (uint64_t)(uintptr_t)buf,
                         (uint64_t)len);
}

int64_t ttos_desk_list_apps(ttos_app_entry_t* out, size_t max) {
    /* len = max * 64; the kernel rejects len 0 or overflowing values with INVAL/FAULT. */
    return desk_call(TTOS_DESK_LIST_APPS, 0, out, max * sizeof(ttos_app_entry_t));
}

int64_t ttos_desk_handoff(const ttos_desk_handoff_t* h) {
    if (!h) return TTOS_ERR_FAULT;
    return desk_call(TTOS_DESK_HANDOFF, 0, (void*)(uintptr_t)h, sizeof(ttos_desk_handoff_t));
}

int64_t ttos_desk_take_handoff(ttos_desk_handoff_t* out) {
    return desk_call(TTOS_DESK_TAKE_HANDOFF, 0, out, sizeof(ttos_desk_handoff_t));
}
