/* TTOS 1.0 - libttos: event polling, ring-3 network tools and administration
 * (spec rev 9 §4.10-§4.12, §10.11)
 *
 * Thin wrappers around the raw syscalls 48-61. Every wrapper returns the raw
 * kernel result (>= 0 success, TTOS_ERR_* < 0); errno is not touched here.
 */

#include "ttos.h"

/* ---- NET_POLL (spec rev 9 §4.10) ------------------------------------------- */

int64_t ttos_net_poll(ttos_poll_item_t* items, size_t n, int64_t timeout_ms) {
    return ttos_syscall3(TTOS_SYS_NET_POLL, (uint64_t)(uintptr_t)items, (uint64_t)n,
                         (uint64_t)timeout_ms);
}

/* ---- capture ring (cap net_raw, spec rev 9 §4.11) --------------------------- */

int64_t ttos_net_cap_start(const ttos_capture_filter_t* filter_or_null) {
    return ttos_syscall1(TTOS_SYS_NET_CAP_START, (uint64_t)(uintptr_t)filter_or_null);
}

int64_t ttos_net_cap_read(uint32_t after_seq, void* buf, size_t len) {
    return ttos_syscall3(TTOS_SYS_NET_CAP_READ, (uint64_t)after_seq, (uint64_t)(uintptr_t)buf,
                         (uint64_t)len);
}

int64_t ttos_net_cap_stop(uint32_t flags) {
    return ttos_syscall1(TTOS_SYS_NET_CAP_STOP, (uint64_t)flags);
}

/* ---- scanner (cap net_raw, spec rev 9 §4.11) -------------------------------- */

int64_t ttos_net_scan_start(const ttos_scan_req_t* req) {
    return ttos_syscall1(TTOS_SYS_NET_SCAN_START, (uint64_t)(uintptr_t)req);
}

int64_t ttos_net_scan_status(ttos_scan_status_t* out_or_null, uint32_t flags) {
    return ttos_syscall2(TTOS_SYS_NET_SCAN_STATUS, (uint64_t)(uintptr_t)out_or_null,
                         (uint64_t)flags);
}

int64_t ttos_net_scan_results(ttos_scan_result_t* out, size_t start, size_t max) {
    return ttos_syscall3(TTOS_SYS_NET_SCAN_RESULTS, (uint64_t)(uintptr_t)out, (uint64_t)start,
                         (uint64_t)max);
}

/* ---- firewall (spec rev 9 §4.12) -------------------------------------------- */

int64_t ttos_net_fw_list(uint32_t what, void* out, size_t max) {
    return ttos_syscall3(TTOS_SYS_NET_FW_LIST, (uint64_t)what, (uint64_t)(uintptr_t)out,
                         (uint64_t)max);
}

int64_t ttos_net_fw_add(const ttos_fw_rule_t* rule) {
    return ttos_syscall1(TTOS_SYS_NET_FW_ADD, (uint64_t)(uintptr_t)rule);
}

int64_t ttos_net_fw_remove(uint32_t rule_id) {
    return ttos_syscall1(TTOS_SYS_NET_FW_REMOVE, (uint64_t)rule_id);
}

/* ---- policy DB /system/sandbox.db (cap sys_admin, spec rev 9 §4.12) --------- */

int64_t ttos_sb_db_list(ttos_sb_entry_t* out, size_t max) {
    return ttos_syscall2(TTOS_SYS_SB_DB_LIST, (uint64_t)(uintptr_t)out, (uint64_t)max);
}

int64_t ttos_sb_db_set(const ttos_sb_entry_t* entry) {
    return ttos_syscall1(TTOS_SYS_SB_DB_SET, (uint64_t)(uintptr_t)entry);
}

int64_t ttos_sb_db_remove(const char* path_or_null) {
    /* NULL = clear the whole DB: the kernel interprets len 0 as "clear all". */
    size_t len = path_or_null ? strlen(path_or_null) : 0;
    return ttos_syscall2(TTOS_SYS_SB_DB_REMOVE, (uint64_t)(uintptr_t)path_or_null, (uint64_t)len);
}

/* ---- power (cap sys_admin, spec rev 9 §4.12) -------------------------------- */

int64_t ttos_power(uint32_t action) {
    return ttos_syscall1(TTOS_SYS_POWER, (uint64_t)action);
}
