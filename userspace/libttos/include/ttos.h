/*
 * TTOS 1.0 - libttos: user-space system library (C11, freestanding)
 *
 * FROZEN INTERFACE (owner: architect, spec rev 4 §10).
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
