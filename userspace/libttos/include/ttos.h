/*
 * TTOS 1.0 - libttos: user-space system library (C11, freestanding)
 *
 * FROZEN INTERFACE (owner: architect, spec rev 10 §10).
 * Implementation: kernel_core (userspace/libttos/src/), libm: rust_drivers
 * (userspace/libttos/src/math/, include/math.h).
 * Consumers: all user programs under userspace/apps/, userspace/tt_ui (wm),
 * userspace/runtimes (sched_abi).
 *
 * Program model: static ELF64 linked with userspace/libttos/user.ld at 0x400000.
 * Entry `_start` (crt0) receives argc in rdi and argv in rsi, aligns the stack,
 * calls main(argc, argv) and passes its return value to ttos_exit().
 * Floating point (since M5b): the kernel saves the x87/SSE state per task
 * (FXSAVE). User code is compiled for the x86-64 baseline (SSE2, no AVX).
 * The standard C headers (string.h, stdlib.h, stdio.h, ctype.h, math.h, ...)
 * live next to this header; their declarations are compatible with the ones below.
 */
#pragma once

#include <stdarg.h>
#include "ttos/abi/types.h"
#include "ttos/abi/syscall.h"
#include "ttos/abi/fs.h"
#include "ttos/abi/proc.h"
#include "ttos/abi/win.h"
#include "ttos/abi/caps.h"
#include "ttos/abi/net.h"
#include "ttos/abi/ai.h"
#include "ttos/abi/sys.h"

TTOS_EXTERN_C_BEGIN

/* ---- raw syscalls (int 0x80) ------------------------------------------- */
int64_t ttos_syscall0(uint64_t nr);
int64_t ttos_syscall1(uint64_t nr, uint64_t a1);
int64_t ttos_syscall2(uint64_t nr, uint64_t a1, uint64_t a2);
int64_t ttos_syscall3(uint64_t nr, uint64_t a1, uint64_t a2, uint64_t a3);
int64_t ttos_syscall4(uint64_t nr, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4);
int64_t ttos_syscall5(uint64_t nr, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5);

/* ---- process ------------------------------------------------------------ */
_Noreturn void ttos_exit(int64_t code);
void     ttos_yield(void);
void     ttos_sleep_ms(uint64_t ms);
uint32_t ttos_getpid(void);
uint64_t ttos_uptime_ms(void);
int64_t  ttos_spawn(const char* path, const char* args);           /* pid */
int64_t  ttos_wait(uint32_t pid, int64_t* status, uint32_t flags);
int64_t  ttos_kill(uint32_t pid);
int64_t  ttos_proc_list(ttos_proc_info_t* out, size_t max);
int64_t  ttos_sysinfo(ttos_sysinfo_t* out);
int64_t  ttos_cap_request(uint64_t cap);                            /* 1 or TTOS_ERR_PERM */
void     ttos_log(const char* msg);                                 /* serial debug */
int64_t  ttos_time(void);                                          /* local RTC seconds since 1970, or TTOS_ERR_IO */
void*    ttos_mmap_anon(size_t len);                                /* NULL on error */

/* ---- files (NUL-terminated paths; absolute or relative to "/home") ------ */
int64_t  ttos_open(const char* path, uint32_t flags);               /* fd */
int64_t  ttos_close(int fd);
int64_t  ttos_read(int fd, void* buf, size_t len);
int64_t  ttos_write(int fd, const void* buf, size_t len);
int64_t  ttos_stat(const char* path, ttos_stat_t* out);
int64_t  ttos_readdir(const char* path, ttos_dirent_t* out, size_t max, size_t start);
int64_t  ttos_mkdir(const char* path);
int64_t  ttos_unlink(const char* path);
int64_t  ttos_rename(const char* from, const char* to);
int64_t  ttos_readline(char* buf, size_t cap);   /* stdin line without '\n', length or <0, 0 = EOF */

/* ---- windows ------------------------------------------------------------ */
int64_t  ttos_win_create(const ttos_win_desc_t* desc, ttos_win_info_t* info);   /* handle */
int64_t  ttos_win_present(int64_t handle, const ttos_rect_t* dirty);            /* NULL = all */
int64_t  ttos_win_poll(int64_t handle, ttos_event_t* ev, int64_t timeout_ms);   /* 1 / 0 */
int64_t  ttos_win_destroy(int64_t handle);
int64_t  ttos_win_set_title(int64_t handle, const char* title);

/* ---- network & AI bridge (spec rev 6 §4.6, §10.8) --------------------------- */
int64_t ttos_net_socket(uint32_t type);
int64_t ttos_net_bind(int64_t h, uint16_t port);
int64_t ttos_net_listen(int64_t h);
int64_t ttos_net_accept(int64_t h, ttos_sockaddr_t* peer_or_null, int64_t timeout_ms);
int64_t ttos_net_connect(int64_t h, const ttos_sockaddr_t* to, int64_t timeout_ms);
int64_t ttos_net_send(int64_t h, const void* buf, size_t len, int64_t timeout_ms);
int64_t ttos_net_recv(int64_t h, void* buf, size_t len, int64_t timeout_ms);
int64_t ttos_net_sendto(int64_t h, const void* buf, size_t len, const ttos_sockaddr_t* to);
int64_t ttos_net_recvfrom(int64_t h, void* buf, size_t len, ttos_sockaddr_t* from_or_null,
                          int64_t timeout_ms);
int64_t ttos_net_close(int64_t h);
int64_t ttos_net_info(ttos_net_info_t* out);
int64_t ttos_net_conns(ttos_net_conn_t* out, size_t max);
int64_t ttos_net_resolve(const char* name, ttos_sockaddr_t* out, int64_t timeout_ms); /* NUL-terminated */
int64_t ttos_net_ping(const ttos_sockaddr_t* to, int64_t timeout_ms);   /* rtt ms */
int64_t ttos_net_killswitch(uint32_t on);                              /* TTOS_NET_KILL_ON */
int64_t ttos_ai_ask(const char* prompt, size_t len, char* out, size_t cap, int64_t timeout_ms);

/* ---- clipboard (spec rev 7 §4.7, §10.9) ------------------------------------- */
int64_t ttos_clipboard_get(char* buf, size_t cap);      /* full size, no NUL appended */
int64_t ttos_clipboard_set(const char* data, size_t len);
int64_t ttos_clipboard_clear(void);

/* ---- boot-module files & AI requests (spec rev 8 §4.8, §4.9, §10.10) -------- */
/* Maps a read-only boot-module file (/bin, /share, /models) without copying.  */
int64_t ttos_map_file(const char* path, const void** out_data, uint64_t* out_size); /* 0 / TTOS_ERR_* */
void    ttos_ai_params_init(ttos_ai_params_t* p);       /* route DEFAULT, every field default */
int64_t ttos_ai_submit(const ttos_ai_params_t* p_or_null, const char* prompt, size_t len,
                       int64_t timeout_ms);                              /* request id >= 1 */
int64_t ttos_ai_read(int64_t id, char* buf, size_t cap, int64_t timeout_ms); /* bytes, 0 = done */
int64_t ttos_ai_cancel(int64_t id);
int64_t ttos_ai_info(ttos_ai_info_t* out);
/* local engine service only (/bin/llm.elf --serve, spec rev 8 §7.18) */
int64_t ttos_ai_serve_ready(const char* model);
int64_t ttos_ai_serve_take(ttos_ai_job_t* job, char* prompt, size_t cap, int64_t timeout_ms); /* id */
int64_t ttos_ai_serve_emit(int64_t id, const char* data, size_t len);
int64_t ttos_ai_serve_done(int64_t id, const char* error_or_null);

/* ---- events, ring-3 network tools, administration (spec rev 9 §4.10-§4.14) -- */
int64_t ttos_net_poll(ttos_poll_item_t* items, size_t n, int64_t timeout_ms);   /* ready count */
int64_t ttos_net_cap_start(const ttos_capture_filter_t* filter_or_null);
int64_t ttos_net_cap_read(uint32_t after_seq, void* buf, size_t len);           /* bytes */
int64_t ttos_net_cap_stop(uint32_t flags);
int64_t ttos_net_scan_start(const ttos_scan_req_t* req);
int64_t ttos_net_scan_status(ttos_scan_status_t* out_or_null, uint32_t flags);
int64_t ttos_net_scan_results(ttos_scan_result_t* out, size_t start, size_t max);
int64_t ttos_net_fw_list(uint32_t what, void* out, size_t max);
int64_t ttos_net_fw_add(const ttos_fw_rule_t* rule);                            /* rule id */
int64_t ttos_net_fw_remove(uint32_t rule_id);
int64_t ttos_sb_db_list(ttos_sb_entry_t* out, size_t max);
int64_t ttos_sb_db_set(const ttos_sb_entry_t* entry);
int64_t ttos_sb_db_remove(const char* path_or_null);                            /* NULL = clear all */
int64_t ttos_power(uint32_t action);
int64_t ttos_desk_notify(uint32_t level, const char* text);
int64_t ttos_desk_launch(const char* app_id, const char* path_or_null);
int64_t ttos_desk_open_path(const char* path);
int64_t ttos_desk_take_path(char* buf, size_t cap);                             /* length, 0 = none */
int64_t ttos_desk_list_windows(ttos_win_list_entry_t* out, size_t max);         /* count */
int64_t ttos_desk_close_window(uint32_t win_id);
int64_t ttos_desk_perf(ttos_wm_perf_t* out);
int64_t ttos_desk_unlock_dialog(void);
int64_t ttos_fs_ctl(uint32_t op, void* buf, size_t len);

/* ---- configuration, network administration, handoffs (spec rev 10 §4.13, §4.15, §4.16) -- */
int64_t ttos_sys_config(uint32_t op, int64_t arg, void* buf, size_t len);
int64_t ttos_cfg_get(ttos_sysconfig_t* out);
int64_t ttos_net_admin(uint32_t op, int64_t arg, void* buf, size_t len);
int64_t ttos_desk_list_apps(ttos_app_entry_t* out, size_t max);              /* count */
int64_t ttos_desk_handoff(const ttos_desk_handoff_t* h);
int64_t ttos_desk_take_handoff(ttos_desk_handoff_t* out);                     /* 1 taken, 0 none */

/* pure user-space helpers (no syscall) */
int64_t ttos_net_parse_ipv4(const char* s, uint8_t out[4]);  /* "a.b.c.d" -> 0, else TTOS_ERR_INVAL */
size_t  ttos_net_format_ipv4(const uint8_t addr[4], char* out, size_t cap);
        /* writes "a.b.c.d" + NUL if cap allows, returns the length without NUL */
int     ttos_err_to_errno(int64_t err);  /* spec §10.7 table; 0 for err >= 0, EIO for unknown */

const char* ttos_strerror(int64_t err);

/* ---- mini libc ---------------------------------------------------------- */
void*  memcpy(void* dst, const void* src, size_t n);
void*  memmove(void* dst, const void* src, size_t n);
void*  memset(void* dst, int c, size_t n);
int    memcmp(const void* a, const void* b, size_t n);
size_t strlen(const char* s);
int    strcmp(const char* a, const char* b);
int    strncmp(const char* a, const char* b, size_t n);
char*  strncpy(char* dst, const char* src, size_t n);
size_t strlcpy(char* dst, const char* src, size_t cap);
char*  strchr(const char* s, int c);
char*  strrchr(const char* s, int c);
char*  strstr(const char* hay, const char* needle);
int    isdigit(int c);
int    isalpha(int c);
int    isalnum(int c);
int    isspace(int c);
int    toupper(int c);
int    tolower(int c);
long   strtol(const char* s, char** end, int base);
int    atoi(const char* s);

void*  malloc(size_t n);          /* first-fit heap on ttos_mmap_anon, 16-byte aligned */
void*  calloc(size_t count, size_t size);
void*  realloc(void* p, size_t n);
void   free(void* p);

/* printf family: %d %i %u %x %X %c %s %p %% with l/ll/z length, width,
 * '-' and '0' flags; since M5b also %f %F %e %E %g %G with precision (double).
 * Output of printf goes to fd 1. */
int    printf(const char* fmt, ...);
int    snprintf(char* buf, size_t cap, const char* fmt, ...);
int    vsnprintf(char* buf, size_t cap, const char* fmt, va_list ap);
int    puts(const char* s);       /* appends '\n' */
int    putchar(int c);

TTOS_EXTERN_C_END
