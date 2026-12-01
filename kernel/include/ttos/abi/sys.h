#pragma once

/*
 * TTOS 1.0 - Shared ABI: desktop integration, file system control, power,
 * policy DB (spec rev 9 §4.12-§4.14, rev 10 §4.13, §4.15, §4.16, §7.27)
 *
 * FROZEN INTERFACE (owner: architect). Kernel side: sched_abi
 * (kernel/syscall/sys_admin.cpp), wm (desktop queue, popups).
 * User side: libttos (ttos_desk_*, ttos_fs_ctl, ttos_power, ttos_sb_db_*, ttos_sys_config,
 * ttos_net_admin, ttos_desk_handoff).
 */

#include "ttos/abi/types.h"
#include "ttos/abi/ai.h"

/* TTOS_SYS_DESKTOP operations */
#define TTOS_DESK_NOTIFY         1u  /* arg = level 0..3, buf = UTF-8 text 1..120 bytes  (gui)      */
#define TTOS_DESK_LAUNCH         2u  /* buf = ttos_desk_launch_t                          (gui)      */
#define TTOS_DESK_OPEN_PATH      3u  /* buf = path; handler chosen by the desktop  (read cap of path) */
#define TTOS_DESK_TAKE_PATH      4u  /* buf = out (>= 256 bytes) -> length, 0 = none                */
#define TTOS_DESK_LIST_WINDOWS   5u  /* buf = ttos_win_list_entry_t[]                     (sysinfo)  */
#define TTOS_DESK_CLOSE_WINDOW   6u  /* arg = window id                                   (sys_admin)*/
#define TTOS_DESK_PERF           7u  /* buf = ttos_wm_perf_t                              (sysinfo)  */
#define TTOS_DESK_UNLOCK_DIALOG  8u  /* shows the TTFS unlock dialog if locked            (gui)      */

#define TTOS_NOTIFY_INFO   0u
#define TTOS_NOTIFY_OK     1u
#define TTOS_NOTIFY_WARN   2u
#define TTOS_NOTIFY_ERROR  3u

typedef struct ttos_desk_launch {
    char app_id[16];     /* registry id, NUL-terminated ("files", "code", ...)     */
    char path[256];      /* "" or absolute path to open                            */
} ttos_desk_launch_t;
TTOS_STATIC_ASSERT(sizeof(ttos_desk_launch_t) == 272, "ttos_desk_launch_t must be 272 bytes");

typedef struct ttos_win_list_entry {
    uint32_t id;
    uint32_t owner_pid;  /* 0 = built-in app                                       */
    char     title[64];
    char     app_id[16]; /* registry id or "user"                                  */
    uint8_t  focused;
    uint8_t  minimized;
    uint8_t  _pad[6];
} ttos_win_list_entry_t;
TTOS_STATIC_ASSERT(sizeof(ttos_win_list_entry_t) == 96, "ttos_win_list_entry_t must be 96 bytes");

typedef struct ttos_wm_perf {
    uint64_t frames;
    uint32_t fps;
    uint32_t frame_us_avg;
    uint32_t frame_us_max;
    uint32_t idle_ticks;
} ttos_wm_perf_t;
TTOS_STATIC_ASSERT(sizeof(ttos_wm_perf_t) == 24, "ttos_wm_perf_t must be 24 bytes");

/* TTOS_SYS_FS_CTL operations */
#define TTOS_FSCTL_STATS         1u  /* buf = ttos_fs_stats_t                     (sysinfo)          */
#define TTOS_FSCTL_VAULT_STATE   2u  /* -> TTOS_VAULT_*                           (sysinfo)          */
#define TTOS_FSCTL_VAULT_UNLOCK  3u  /* kernel password popup                     (vault declared)   */
#define TTOS_FSCTL_VAULT_LOCK    4u  /*                                           (vault declared)   */
#define TTOS_FSCTL_VAULT_SETUP   5u  /* kernel popup with two password fields     (vault declared)   */

#define TTOS_VAULT_NONE          0
#define TTOS_VAULT_LOCKED        1
#define TTOS_VAULT_UNLOCKED      2
#define TTOS_VAULT_PROMPT_TIMEOUT_MS 60000u

typedef struct ttos_fs_stats {
    uint64_t total_blocks;
    uint64_t used_blocks;
    uint64_t free_blocks;
    uint64_t inode_count;
    uint64_t used_inodes;
    uint64_t verified_reads;
    uint64_t encrypted_writes;
    uint8_t  stealth_mode;
    uint8_t  unlocked;
    uint8_t  _pad[6];
} ttos_fs_stats_t;
TTOS_STATIC_ASSERT(sizeof(ttos_fs_stats_t) == 64, "ttos_fs_stats_t must be 64 bytes");

/* TTOS_SYS_POWER actions */
#define TTOS_POWER_OFF           1u
#define TTOS_POWER_REBOOT        2u

/* TTOS_SYS_SB_DB_* entry (layout identical to ttsb_db_entry_t) */
typedef struct ttos_sb_entry {
    char     app[32];
    char     path[256];
    uint8_t  elf_sha256[32];
    uint64_t allow;
    uint64_t deny;
    uint64_t updated;
} ttos_sb_entry_t;
TTOS_STATIC_ASSERT(sizeof(ttos_sb_entry_t) == 344, "ttos_sb_entry_t must be 344 bytes");

/* ==== rev 10 additions (spec rev 10 §4.13, §4.15, §4.16, §7.27) ================ */

/* more TTOS_SYS_DESKTOP operations */
#define TTOS_DESK_LIST_APPS      9u  /* buf = ttos_app_entry_t[] -> count                   (sysinfo)  */
#define TTOS_DESK_HANDOFF       10u  /* buf = ttos_desk_handoff_t, delivered by the desktop  (gui)      */
#define TTOS_DESK_TAKE_HANDOFF  11u  /* buf = ttos_desk_handoff_t out -> 1 taken, 0 none               */

#define TTOS_APP_F_PROGRAM      0x01u  /* ring-3 app (registry "program")                              */
#define TTOS_APP_F_RUNNING      0x02u  /* ring-3: process alive; built-in: window open                 */

typedef struct ttos_app_entry {
    char     id[16];       /* registry id, NUL-terminated                                  */
    char     title[32];    /* "TT-Code", NUL-terminated                                    */
    uint32_t pid;          /* running ring-3 process, 0 = none or built-in                 */
    uint32_t flags;        /* TTOS_APP_F_*                                                 */
    uint32_t color;        /* dock colour 0xFFRRGGBB                                       */
    uint32_t _pad;
} ttos_app_entry_t;
TTOS_STATIC_ASSERT(sizeof(ttos_app_entry_t) == 64, "ttos_app_entry_t must be 64 bytes");

/* handoff kinds, [target app] (spec rev 10 §7.27). Handoffs never execute anything. */
#define TTOS_HANDOFF_TERM_LINE     1u  /* [term] command line placed in the input line, not run      */
#define TTOS_HANDOFF_SEC_SCAN      2u  /* [sec] "<target>[ <ports>]" fills the scanner, not started   */
#define TTOS_HANDOFF_SETTINGS_TAB  3u  /* [settings] tab name: Darstellung Tastatur TTFS Sicherheit
                                        *            Netzwerk KI System Ueber                       */
#define TTOS_HANDOFF_AI_QUERY      4u  /* [ai] question, asked at once                               */
#define TTOS_HANDOFF_AI_ANSWER     5u  /* [ai] question text[0..split) + answer text[split..len)      */

#define TTOS_HANDOFF_F_PARAMS      0x01u  /* AI_QUERY: use params instead of the defaults            */
#define TTOS_HANDOFF_F_LOG         0x02u  /* AI_QUERY: TT-AI logs "[tt_ai] answer ..." (no content)  */
#define TTOS_HANDOFF_F_COMPLETE    0x04u  /* AI_ANSWER: answer finished, otherwise asked again       */

#define TTOS_HANDOFF_TEXT_MAX      4352u

typedef struct ttos_desk_handoff {
    char             app_id[16];  /* target registry id, NUL-terminated                       */
    uint32_t         kind;        /* TTOS_HANDOFF_*                                           */
    uint32_t         flags;       /* TTOS_HANDOFF_F_*                                         */
    uint32_t         text_len;    /* bytes of UTF-8 text, no NUL                              */
    uint32_t         split;       /* AI_ANSWER: length of the question, else 0                */
    ttos_ai_params_t params;      /* AI_QUERY with TTOS_HANDOFF_F_PARAMS, else zero           */
    uint32_t         from_pid;    /* set by the kernel (0 = desktop)                          */
    uint8_t          _pad[12];
    char             text[TTOS_HANDOFF_TEXT_MAX];
} ttos_desk_handoff_t;
TTOS_STATIC_ASSERT(sizeof(ttos_desk_handoff_t) == 4448, "ttos_desk_handoff_t must be 4448 bytes");

/* TTOS_SYS_SYS_CONFIG operations (spec rev 10 §4.15) */
#define TTOS_CFG_GET             1u  /* buf = ttos_sysconfig_t                            (sysinfo)    */
#define TTOS_CFG_SET_THEME       2u  /* arg = 0 light, 1 dark                             (sys_admin)  */
#define TTOS_CFG_SET_KBD_LAYOUT  3u  /* arg = TTOS_KBD_*                                  (sys_admin)  */
#define TTOS_CFG_SET_IPCFG       4u  /* buf = ttos_ipcfg_t                                (sys_admin)  */
#define TTOS_CFG_SET_AI_ROUTE    5u  /* arg = TTOS_AI_ROUTE_LOCAL/HOST [| TTOS_CFG_PERSIST] (sys_admin) */
#define TTOS_CFG_AI_MODELS       6u  /* buf = ttos_ai_model_t[] -> count                  (sysinfo)    */
#define TTOS_CFG_TTFS_LOCK       7u  /* lock TTFS, show the unlock dialog                 (sys_admin)  */
#define TTOS_CFG_TTFS_PASSWORD   8u  /* kernel popup old/new/repeat         (sys_admin declared)       */
#define TTOS_CFG_VAULT_PASSWORD  9u  /* kernel popup old/new/repeat         (vault declared)           */

#define TTOS_CFG_PERSIST         0x100  /* SET_AI_ROUTE: also store in /system/sandbox.db               */
#define TTOS_KBD_DE              1u
#define TTOS_KBD_US              2u
#define TTOS_IPCFG_DHCP          1u
#define TTOS_IPCFG_STATIC        2u

typedef struct ttos_ipcfg {       /* layout identical to ttnet_ipcfg_t (kernel_rust.h)        */
    uint8_t  mode;                /* TTOS_IPCFG_*                                             */
    uint8_t  prefix_len;          /* STATIC: 1..30                                            */
    uint8_t  persist;             /* 1 = store in /system/sandbox.db                          */
    uint8_t  source;              /* GET: 0 user, 1 cmdline, 2 sandbox.db; ignored on SET     */
    uint8_t  ip[4];
    uint8_t  gateway[4];          /* 0.0.0.0 = no default route                               */
    uint8_t  dns[4];              /* 0.0.0.0 = no DNS server                                  */
} ttos_ipcfg_t;
TTOS_STATIC_ASSERT(sizeof(ttos_ipcfg_t) == 16, "ttos_ipcfg_t must be 16 bytes");

typedef struct ttos_sysconfig {
    uint8_t      dark;            /* 1 = dark theme                                           */
    uint8_t      kbd_layout;      /* TTOS_KBD_*                                               */
    uint8_t      release;         /* 1 = release build                                        */
    uint8_t      stealth;         /* 1 = stealth (RAM-only) mode                              */
    uint8_t      ttfs_unlocked;
    uint8_t      acpi;            /* 1 = ACPI power-off available                             */
    uint8_t      killswitch;      /* 1 = network kill switch on                               */
    uint8_t      ai_route;        /* TTOS_AI_ROUTE_LOCAL / _HOST                              */
    uint32_t     spec_rev;        /* 10                                                       */
    uint32_t     _pad;
    ttos_ipcfg_t ipcfg;
    char         version[16];     /* "1.0.0", NUL-terminated                                  */
} ttos_sysconfig_t;
TTOS_STATIC_ASSERT(sizeof(ttos_sysconfig_t) == 48, "ttos_sysconfig_t must be 48 bytes");

#define TTOS_AI_MODEL_F_DEFAULT  0x01u  /* /models/default, else the first model                  */
#define TTOS_AI_MODEL_F_LOADED   0x02u  /* currently loaded by the engine                         */

typedef struct ttos_ai_model {
    char     name[TTOS_AI_MODEL_NAME_MAX];  /* directory name below /models, NUL-terminated     */
    uint32_t flags;                         /* TTOS_AI_MODEL_F_*                                 */
    uint32_t size_kib;                      /* size of model.bin, rounded up                     */
} ttos_ai_model_t;
TTOS_STATIC_ASSERT(sizeof(ttos_ai_model_t) == 32, "ttos_ai_model_t must be 32 bytes");

/* TTOS_SYS_NET_ADMIN operations (spec rev 10 §4.16), all need sys_admin */
#define TTOS_NETADM_KILLSWITCH   1u  /* arg = 0 off, 1 on                                         */
#define TTOS_NETADM_CONN_ABORT   2u  /* arg = connection id (ttos_net_conn_t.id)                  */
#define TTOS_NETADM_REVOKE       3u  /* arg = pid, buf = uint64_t cap mask, len 8                 */
#define TTOS_NETADM_PROC_CAPS    4u  /* arg = pid, buf = ttos_proc_caps_t                         */

typedef struct ttos_proc_caps {
    uint32_t pid;
    uint32_t _pad;
    uint64_t declared;            /* manifest caps                                            */
    uint64_t granted;             /* currently granted                                        */
    uint64_t denied;              /* declared caps answered with deny (prompt or sandbox.db)  */
} ttos_proc_caps_t;
TTOS_STATIC_ASSERT(sizeof(ttos_proc_caps_t) == 32, "ttos_proc_caps_t must be 32 bytes");
