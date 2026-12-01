/*
 * TTOS 1.0 - Shared ABI: system call numbers & calling convention
 *
 * FROZEN INTERFACE (owner: architect, spec rev 10 §4.4, §4.6-§4.16). Kernel side: sched_abi (kernel/syscall/).
 * User side: userspace/libttos (wrappers declared in userspace/libttos/include/ttos.h).
 *
 * Calling convention (ring 3 -> ring 0):
 *   instruction : int 0x80   (IDT gate 0x80, DPL=3, 64-bit interrupt gate -> IF=0 in kernel)
 *   rax         : syscall number (TTOS_SYS_*)
 *   rdi, rsi, rdx, r10, r8, r9 : arguments 1..6
 *   rax (return): int64 result, >= 0 success value, < 0 TTOS_ERR_* (abi/types.h)
 *   All other general purpose registers are preserved. rflags is restored by iretq.
 *   Pointers are user virtual addresses and are validated by the kernel
 *   (TTOS_ERR_FAULT on invalid ranges). Strings are passed as (ptr, len), never
 *   NUL-terminated-only, except where noted.
 *
 * Blocking calls (READ on fd 0, SLEEP_MS, WAIT, WIN_POLL with timeout, CAP_REQUEST,
 * NET_ACCEPT/CONNECT/SEND/RECV/RECVFROM/RESOLVE/PING, AI_ASK, CLIPBOARD, AI_STREAM, AI_SERVE,
 * NET_POLL, KILL (prompt), NET_CAP_START, NET_SCAN_START, NET_FW_ADD/REMOVE, SB_DB_*, POWER,
 * DESKTOP, FS_CTL, SYS_CONFIG, NET_ADMIN) are implemented as restartable syscalls: the kernel may rewind RIP by 2 bytes
 * and re-execute the `int 0x80` later. Therefore user wrappers must not depend on
 * register side effects other than rax.
 */
#pragma once

#include "ttos/abi/types.h"

#define TTOS_SYSCALL_VECTOR 0x80

/*  nr  name                    args                                                        result            */
#define TTOS_SYS_EXIT          0  /* (int64 code)                                              no return        */
#define TTOS_SYS_YIELD         1  /* ()                                                        0                */
#define TTOS_SYS_SLEEP_MS      2  /* (uint64 ms)                                               0                */
#define TTOS_SYS_GETPID        3  /* ()                                                        pid              */
#define TTOS_SYS_UPTIME_MS     4  /* ()                                                        ms since boot    */
#define TTOS_SYS_WRITE         5  /* (int fd, const void* buf, size_t len)                     bytes written    */
#define TTOS_SYS_READ          6  /* (int fd, void* buf, size_t len)                           bytes, 0 = EOF   */
#define TTOS_SYS_OPEN          7  /* (const char* path, size_t path_len, uint32 flags)         fd (>= 3)        */
#define TTOS_SYS_CLOSE         8  /* (int fd)                                                  0                */
#define TTOS_SYS_STAT          9  /* (const char* path, size_t path_len, ttos_stat_t* out)     0                */
#define TTOS_SYS_READDIR      10  /* (const char* path, size_t len, ttos_dirent_t* out, size_t max, size_t start) count */
#define TTOS_SYS_MKDIR        11  /* (const char* path, size_t path_len)                       0                */
#define TTOS_SYS_UNLINK       12  /* (const char* path, size_t path_len)                       0                */
#define TTOS_SYS_RENAME       13  /* (const char* from, size_t from_len, const char* to, size_t to_len) 0       */
#define TTOS_SYS_MMAP_ANON    14  /* (size_t len)                                              user address     */
#define TTOS_SYS_SPAWN        15  /* (const char* path, size_t len, const char* args, size_t args_len) pid      */
#define TTOS_SYS_WAIT         16  /* (uint32 pid, int64* status_out, uint32 flags)             pid              */
#define TTOS_SYS_KILL         17  /* (uint32 pid)  own child, or any pid with sys_admin   0                */
#define TTOS_SYS_PROC_LIST    18  /* (ttos_proc_info_t* out, size_t max)                       count            */
#define TTOS_SYS_SYSINFO      19  /* (ttos_sysinfo_t* out)                                     0                */
#define TTOS_SYS_WIN_CREATE   20  /* (const ttos_win_desc_t* desc, ttos_win_info_t* info_out)  handle (>= 1)    */
#define TTOS_SYS_WIN_PRESENT  21  /* (int64 handle, const ttos_rect_t* dirty_or_null)          0                */
#define TTOS_SYS_WIN_POLL     22  /* (int64 handle, ttos_event_t* out, int64 timeout_ms)       1 event, 0 none  */
#define TTOS_SYS_WIN_DESTROY  23  /* (int64 handle)                                            0                */
#define TTOS_SYS_WIN_SET_TITLE 24 /* (int64 handle, const char* title, size_t len)             0                */
#define TTOS_SYS_CAP_REQUEST  25  /* (uint64 cap)  may show permission prompt                  1 granted / ERR_PERM */
#define TTOS_SYS_LOG          26  /* (const char* msg, size_t len) -> serial debug log         0                */
#define TTOS_SYS_TIME         27  /* ()  local wall clock (RTC), seconds since 1970-01-01 00:00  secs / ERR_IO  */
#define TTOS_SYS_CLIPBOARD    28  /* (uint32 op, void* buf, size_t len)        GET: full size, else 0 */
#define TTOS_SYS_NET_SOCKET   29  /* (uint32 type)                                             handle (>= 1)   */
#define TTOS_SYS_NET_BIND     30  /* (int64 h, uint16 port)                                    0               */
#define TTOS_SYS_NET_LISTEN   31  /* (int64 h)                                                 0               */
#define TTOS_SYS_NET_ACCEPT   32  /* (int64 h, ttos_sockaddr_t* peer_or_null, int64 timeout_ms) handle         */
#define TTOS_SYS_NET_CONNECT  33  /* (int64 h, const ttos_sockaddr_t* to, int64 timeout_ms)    0               */
#define TTOS_SYS_NET_SEND     34  /* (int64 h, const void* buf, size_t len, int64 timeout_ms)  bytes           */
#define TTOS_SYS_NET_RECV     35  /* (int64 h, void* buf, size_t len, int64 timeout_ms)        bytes, 0 = EOF  */
#define TTOS_SYS_NET_SENDTO   36  /* (int64 h, const void* buf, size_t len, const ttos_sockaddr_t* to) bytes   */
#define TTOS_SYS_NET_RECVFROM 37  /* (int64 h, void* buf, size_t len, ttos_sockaddr_t* from, int64 timeout_ms) bytes */
#define TTOS_SYS_NET_CLOSE    38  /* (int64 h)                                                 0               */
#define TTOS_SYS_NET_INFO     39  /* (ttos_net_info_t* out)                                    0               */
#define TTOS_SYS_NET_CONNS    40  /* (ttos_net_conn_t* out, size_t max)                        count           */
#define TTOS_SYS_NET_RESOLVE  41  /* (const char* name, size_t len, ttos_sockaddr_t* out, int64 timeout_ms) 0  */
#define TTOS_SYS_NET_PING     42  /* (const ttos_sockaddr_t* to, int64 timeout_ms)             rtt ms          */
#define TTOS_SYS_NET_KILLSWITCH 43 /* (uint32 on)  only TTOS_NET_KILL_ON allowed from ring 3   0               */
#define TTOS_SYS_AI_ASK       44  /* (const char* prompt, size_t len, char* out, size_t cap, int64 timeout_ms) bytes */
#define TTOS_SYS_MAP_FILE     45  /* (const char* path, size_t len, uint64_t* out_size)       user VA (> 0)    */
#define TTOS_SYS_AI_STREAM    46  /* (uint32 op, int64 id, void* buf, size_t len, int64 timeout_ms) abi/ai.h   */
#define TTOS_SYS_AI_SERVE     47  /* (uint32 op, int64 id, void* buf, size_t len, int64 timeout_ms) engine only */
#define TTOS_SYS_NET_POLL        48  /* (ttos_poll_item_t* items, size_t n, int64 timeout_ms)    ready count       */
#define TTOS_SYS_NET_CAP_START   49  /* (const ttos_capture_filter_t* filter_or_null)            0  (net_raw)      */
#define TTOS_SYS_NET_CAP_READ    50  /* (uint32 after_seq, void* buf, size_t len)                bytes (net_raw)   */
#define TTOS_SYS_NET_CAP_STOP    51  /* (uint32 flags)                                           0  (net_raw)      */
#define TTOS_SYS_NET_SCAN_START  52  /* (const ttos_scan_req_t* req)                             0  (net_raw)      */
#define TTOS_SYS_NET_SCAN_STATUS 53  /* (ttos_scan_status_t* out_or_null, uint32 flags)          0  (net_raw)      */
#define TTOS_SYS_NET_SCAN_RESULTS 54 /* (ttos_scan_result_t* out, size_t start, size_t max)      count (net_raw)   */
#define TTOS_SYS_NET_FW_LIST     55  /* (uint32 what, void* out, size_t max)                     count (sysinfo)   */
#define TTOS_SYS_NET_FW_ADD      56  /* (const ttos_fw_rule_t* rule)                             rule id (sys_admin) */
#define TTOS_SYS_NET_FW_REMOVE   57  /* (uint32 rule_id)                                         0  (sys_admin)    */
#define TTOS_SYS_SB_DB_LIST      58  /* (ttos_sb_entry_t* out, size_t max)                       count (sys_admin) */
#define TTOS_SYS_SB_DB_SET       59  /* (const ttos_sb_entry_t* entry)                           0  (sys_admin)    */
#define TTOS_SYS_SB_DB_REMOVE    60  /* (const char* path, size_t len)  len 0 = clear all        0  (sys_admin)    */
#define TTOS_SYS_POWER           61  /* (uint32 action)  TTOS_POWER_*                            0  (sys_admin)    */
#define TTOS_SYS_DESKTOP         62  /* (uint32 op, int64 arg, void* buf, size_t len)  abi/sys.h  per op           */
#define TTOS_SYS_FS_CTL          63  /* (uint32 op, void* buf, size_t len)             abi/sys.h  per op           */
#define TTOS_SYS_SYS_CONFIG      64  /* (uint32 op, int64 arg, void* buf, size_t len)  abi/sys.h  per op           */
#define TTOS_SYS_NET_ADMIN       65  /* (uint32 op, int64 arg, void* buf, size_t len)  abi/sys.h  (sys_admin)      */
#define TTOS_SYS_COUNT           66

/* File descriptors */
#define TTOS_FD_STDIN   0
#define TTOS_FD_STDOUT  1
#define TTOS_FD_STDERR  2
#define TTOS_FD_MAX     16   /* per process, incl. 0..2 */

/* TTOS_SYS_OPEN flags. Files are buffered whole in the kernel (<= TTOS_FILE_MAX)
 * and written back on CLOSE when opened with WRITE. */
#define TTOS_O_READ     0x01u
#define TTOS_O_WRITE    0x02u
#define TTOS_O_CREATE   0x04u
#define TTOS_O_TRUNC    0x08u
#define TTOS_O_APPEND   0x10u

/* TTOS_SYS_WAIT flags */
#define TTOS_WAIT_NOHANG 0x01u   /* return TTOS_ERR_AGAIN instead of blocking */

/* TTOS_SYS_CLIPBOARD operations (spec rev 7 §4.7). Content is UTF-8 text without NUL. */
#define TTOS_CLIP_GET    1u      /* copy min(len, size) bytes into buf, return size   */
#define TTOS_CLIP_SET    2u      /* replace content with buf[0..len), len 0 = clear   */
#define TTOS_CLIP_CLEAR  3u      /* zero-fill and empty the clipboard                 */
#define TTOS_CLIP_MAX    16384u  /* max clipboard bytes                               */

/* TTOS_SYS_WIN_POLL timeout */
#define TTOS_POLL_NONBLOCK 0
#define TTOS_POLL_INFINITE (-1)
