/*
 * TTOS 1.0 - Shared ABI: process & system information
 *
 * FROZEN INTERFACE (owner: architect).
 */
#pragma once

#include "ttos/abi/types.h"

#define TTOS_PS_RUNNABLE  1
#define TTOS_PS_SLEEPING  2   /* blocked / waiting for retry                */
#define TTOS_PS_ZOMBIE    3   /* exited, not yet reaped                      */

typedef struct ttos_proc_info {
    uint32_t pid;
    uint32_t parent_pid;      /* 0 = started by the desktop / kernel        */
    uint8_t  state;           /* TTOS_PS_*                                  */
    uint8_t  is_kernel;       /* 1 for pid 0 (desktop/kernel context)       */
    uint8_t  _pad[2];
    uint32_t window_count;    /* open user windows                          */
    uint64_t cpu_ticks;       /* timer ticks (1 ms) spent running           */
    uint64_t mem_bytes;       /* owned user pages * 4096                    */
    uint64_t caps_granted;    /* TTOS_CAP_* mask currently granted          */
    char     name[32];        /* program name, e.g. "hello"                 */
} ttos_proc_info_t;
TTOS_STATIC_ASSERT(sizeof(ttos_proc_info_t) == 72, "ttos_proc_info_t must be 72 bytes");

typedef struct ttos_sysinfo {
    uint64_t uptime_ms;
    uint64_t mem_total;       /* PMM usable bytes                           */
    uint64_t mem_used;        /* PMM used bytes                             */
    uint64_t heap_total;      /* kernel heap bytes                          */
    uint64_t heap_used;
    uint32_t proc_count;      /* live processes incl. pid 0                 */
    uint32_t cpu_load_permille; /* 0..1000 over the last second             */
    uint32_t screen_w;
    uint32_t screen_h;
    uint8_t  stealth;         /* 1 = RAM-only stealth boot                  */
    uint8_t  ttfs_unlocked;
    uint8_t  theme_dark;
    uint8_t  _pad[5];
    char     version[16];     /* TTOS_VERSION_STRING                        */
} ttos_sysinfo_t;
TTOS_STATIC_ASSERT(sizeof(ttos_sysinfo_t) == 80, "ttos_sysinfo_t must be 80 bytes");
