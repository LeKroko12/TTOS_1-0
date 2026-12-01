/*
 * TTOS 1.0 - C++ <-> Rust FFI contract (kernel internal)
 *
 * FROZEN INTERFACE (owner: architect).
 *   Section A: implemented in Rust (rust_modules, owner rust_drivers), called from C++.
 *   Section B: implemented in C++ (owner kernel_core), callable from Rust.
 *
 * Rules (binding for both sides):
 *   R1  Every symbol below is defined exactly once by its owner. No weak fallbacks,
 *       no duplicate stubs in other files (a weak C++ definition would silently
 *       shadow the Rust archive member at link time).
 *   R2  Rust never receives user-space pointers. The syscall layer copies user data
 *       into kernel buffers first.
 *   R3  Strings are passed as (const uint8_t* ptr, size_t len), not NUL-terminated.
 *       Output strings are written into caller buffers (ptr, cap) and the written
 *       length is returned; Rust never NUL-terminates unless stated.
 *   R4  Rust functions never block, never allocate (no `alloc` crate) and are only
 *       called with interrupts disabled or from the single desktop thread, so no
 *       internal locking is required (single CPU, see spec §4.3).
 *       Network/AI functions (A.5, A.6) are additionally never called from IRQ context (spec rev 6 E13).
 *   R5  Status results use the TTOS_ERR_* codes from abi/types.h (as int32_t).
 *   R6  Struct layouts below are mirrored 1:1 in rust_modules/abi.rs with
 *       #[repr(C)] and compile-time size assertions.
 *   R7  Rev 7 adds A.1b (vault), A.3b (persistent sandbox decisions, policy DB),
 *       A.5b (IPv4 configuration), A.7 (zero-trace wipe) and Section B
 *       c_net_driver / ttos_k_unix_time (spec rev 7 §8.8).
 *   R8  Rev 8 adds A.6b (local AI engine service, AI routing; spec rev 8 §8.12,
 *       §8.13). ttai_serve_* are called only by kernel/syscall/sys_ai.cpp.
 *   R9  Rev 9 adds A.3c (system apps) and A.5c (socket readiness, owners of the
 *       capture ring and the scanner; spec rev 9 §4.10, §4.11, §8.14).
 */
#pragma once

#include "ttos/abi/types.h"
#include "ttos/abi/net.h"
#include "ttos/abi/caps.h"
#include "ttos/abi/ai.h"

/* Layout-identical to ttos::fs::TtfsStats (kernel/fs/vfs.hpp). */
typedef struct ttfs_stats {
    uint64_t total_blocks;
    uint64_t used_blocks;
    uint64_t free_blocks;
    uint64_t inode_count;
    uint64_t used_inodes;
    uint64_t verified_reads;
    uint64_t encrypted_writes;
    bool     stealth_mode;
    bool     unlocked;
    uint8_t  _pad[6];
} ttfs_stats_t;
TTOS_STATIC_ASSERT(sizeof(ttfs_stats_t) == 64, "ttfs_stats_t must be 64 bytes");

/* Layout-identical to ttos::fs::VfsDirEntry (kernel/fs/vfs.hpp). */
typedef struct ttfs_node {
    uint64_t inode_id;
    uint64_t parent_id;
    uint8_t  file_type;      /* TTOS_FT_* */
    uint8_t  _pad[3];
    uint32_t permissions;    /* TTOS_PERM_* */
    uint64_t size_bytes;
    char     name[64];       /* NUL-terminated */
} ttfs_node_t;
TTOS_STATIC_ASSERT(sizeof(ttfs_node_t) == 96, "ttfs_node_t must be 96 bytes");

/* ---- Network stack & firewall types (rust_modules/net_sec, spec rev 6 §8.5, §9.7) ---- */
#define TTNET_DIR_IN             1
#define TTNET_DIR_OUT            2
#define TTNET_FW_ALLOW           1
#define TTNET_FW_BLOCK           2
#define TTNET_FW_RULES_MAX       32
#define TTNET_FW_EVENTS_MAX      32
#define TTNET_PROTO_ARP          4     /* capture only (TTOS_NET_TCP/UDP/ICMP = 1/2/3) */
#define TTNET_PROTO_OTHER        5     /* capture only */
#define TTNET_REASON_IN_DEFAULT  1     /* inbound connection without allow rule     */
#define TTNET_REASON_IN_NOSOCK   2     /* inbound packet for no socket / no flow    */
#define TTNET_REASON_ICMP_IN     3     /* inbound ICMP echo request / other ICMP    */
#define TTNET_REASON_OUT_RULE    4     /* outbound attempt blocked by a rule        */
#define TTNET_REASON_KILLSWITCH  5
#define TTNET_SCAN_TCP           1
#define TTNET_SCAN_PING          2
#define TTNET_SCAN_RESULTS_MAX   256
#define TTNET_SCAN_PROBES_MAX    16384
#define TTNET_PROBE_OPEN         1
#define TTNET_PROBE_CLOSED       2
#define TTNET_PROBE_FILTERED     3
#define TTNET_PROBE_UP           4
#define TTNET_CAP_RING           64
#define TTNET_CAP_SNAPLEN        1514
#define TTNET_OWNER_TERM         0x80000001u   /* ping/resolve owners of ring-0 apps */
#define TTNET_OWNER_SEC          0x80000002u
#define TTNET_OWNER_AI           0x80000003u

typedef struct ttnet_fw_rule {
    uint32_t id;            /* assigned by ttnet_fw_add (ignored on input)            */
    uint8_t  dir;           /* TTNET_DIR_*                                            */
    uint8_t  action;        /* TTNET_FW_*                                             */
    uint8_t  proto;         /* TTOS_NET_TCP/UDP/ICMP, 0 = any                         */
    uint8_t  flags;         /* TTNET_FW_F_* (spec rev 7 §8.5, §9.7)                   */
    uint16_t port;          /* IN: local port, OUT: remote port, 0 = any              */
    uint16_t _pad1;
    uint32_t pid;           /* 0 = every process named `app`                          */
    char     app[32];       /* manifest name, NUL-terminated, "" = any (OUT only)     */
    uint64_t hits;          /* matches since the rule was added (output only)         */
} ttnet_fw_rule_t;
TTOS_STATIC_ASSERT(sizeof(ttnet_fw_rule_t) == 56, "ttnet_fw_rule_t must be 56 bytes");

typedef struct ttnet_fw_event {
    uint64_t time_ms;       /* uptime                                                 */
    uint8_t  dir;           /* TTNET_DIR_*                                            */
    uint8_t  proto;         /* TTOS_NET_TCP/UDP/ICMP                                  */
    uint8_t  reason;        /* TTNET_REASON_*                                         */
    uint8_t  _pad;
    uint8_t  remote_addr[4];
    uint16_t remote_port;
    uint16_t local_port;
    uint32_t pid;           /* OUT: sender, IN: owner of the target socket or 0       */
    char     app[32];
} ttnet_fw_event_t;
TTOS_STATIC_ASSERT(sizeof(ttnet_fw_event_t) == 56, "ttnet_fw_event_t must be 56 bytes");

typedef struct ttnet_scan_req {
    uint8_t  first_addr[4];
    uint16_t host_count;    /* 1..256 consecutive addresses                           */
    uint8_t  mode;          /* TTNET_SCAN_*                                           */
    uint8_t  parallel;      /* 1..8                                                   */
    uint16_t timeout_ms;    /* per probe, 50..5000                                    */
    uint8_t  range_count;   /* TCP: 1..8, PING: ignored                               */
    uint8_t  grab_banner;   /* 1 = read up to 64 bytes from open ports                */
    uint16_t port_lo[8];
    uint16_t port_hi[8];
} ttnet_scan_req_t;
TTOS_STATIC_ASSERT(sizeof(ttnet_scan_req_t) == 44, "ttnet_scan_req_t must be 44 bytes");

typedef struct ttnet_scan_status {
    uint8_t  running;
    uint8_t  _pad[3];
    uint32_t probes_total;
    uint32_t probes_done;
    uint32_t open_count;    /* OPEN (TCP) or UP (PING) results, incl. not stored ones */
} ttnet_scan_status_t;
TTOS_STATIC_ASSERT(sizeof(ttnet_scan_status_t) == 16, "ttnet_scan_status_t must be 16 bytes");

typedef struct ttnet_scan_result {
    uint8_t  addr[4];
    uint16_t port;          /* 0 for PING                                             */
    uint8_t  state;         /* TTNET_PROBE_OPEN or TTNET_PROBE_UP                     */
    uint8_t  banner_len;    /* 0..64                                                  */
    uint32_t rtt_ms;
    char     banner[64];    /* raw bytes, not NUL-terminated                          */
} ttnet_scan_result_t;
TTOS_STATIC_ASSERT(sizeof(ttnet_scan_result_t) == 76, "ttnet_scan_result_t must be 76 bytes");

typedef struct ttnet_cap_filter {
    uint8_t  proto;         /* 0 = any, TTOS_NET_TCP/UDP/ICMP, TTNET_PROTO_ARP        */
    uint8_t  has_addr;      /* 1 = addr must be source or destination                 */
    uint16_t port;          /* 0 = any, else source or destination port               */
    uint8_t  addr[4];
} ttnet_cap_filter_t;
TTOS_STATIC_ASSERT(sizeof(ttnet_cap_filter_t) == 8, "ttnet_cap_filter_t must be 8 bytes");

typedef struct ttnet_cap_meta {
    uint32_t seq;           /* 1.., increasing                                        */
    uint32_t len;           /* original frame length                                  */
    uint64_t time_ms;
    uint8_t  dir;           /* TTNET_DIR_*                                            */
    uint8_t  proto;         /* TTOS_NET_TCP/UDP/ICMP, TTNET_PROTO_ARP/OTHER           */
    uint8_t  verdict;       /* 0 = passed, 1 = dropped (firewall or kill switch)      */
    uint8_t  _pad;
    uint8_t  src_addr[4];
    uint8_t  dst_addr[4];
    uint16_t src_port;
    uint16_t dst_port;
} ttnet_cap_meta_t;
TTOS_STATIC_ASSERT(sizeof(ttnet_cap_meta_t) == 32, "ttnet_cap_meta_t must be 32 bytes");

/* ---- AI host bridge (rust_modules/ai_bridge, spec rev 6 §7.15, §8.6) ---- */
#define TTAI_STATE_NONE       0   /* no COM2 UART                       */
#define TTAI_STATE_WAITING    1   /* COM2 present, host not answering   */
#define TTAI_STATE_CONNECTED  2
#define TTAI_STATE_BLOCKED    3   /* kill switch active                 */
#define TTAI_REQ_RUNNING      0
#define TTAI_REQ_DONE         1
#define TTAI_REQ_ERROR        2

/* ---- Rev 7 additions (spec rev 7 §5.11, §8.5, §8.8-§8.11) ---- */
#define TTNET_FW_F_PERSIST       0x01  /* rule is stored in /system/sandbox.db        */

#define TTNET_IPCFG_DHCP         1
#define TTNET_IPCFG_STATIC       2
#define TTNET_IPCFG_SRC_USER     0     /* TT-Settings / TT-Term at runtime             */
#define TTNET_IPCFG_SRC_CMDLINE  1     /* kernel cmdline ip= (wins over the DB)        */
#define TTNET_IPCFG_SRC_DB       2     /* /system/sandbox.db                           */

typedef struct ttnet_ipcfg {
    uint8_t  mode;          /* TTNET_IPCFG_*                                          */
    uint8_t  prefix_len;    /* STATIC: 1..30                                          */
    uint8_t  persist;       /* 1 = store in /system/sandbox.db                        */
    uint8_t  source;        /* TTNET_IPCFG_SRC_*                                      */
    uint8_t  ip[4];
    uint8_t  gateway[4];    /* 0.0.0.0 = no default route                             */
    uint8_t  dns[4];        /* 0.0.0.0 = no DNS server                                */
} ttnet_ipcfg_t;
TTOS_STATIC_ASSERT(sizeof(ttnet_ipcfg_t) == 16, "ttnet_ipcfg_t must be 16 bytes");

#define TTFS_VAULT_NONE          0     /* no vault password set up                     */
#define TTFS_VAULT_LOCKED        1
#define TTFS_VAULT_UNLOCKED      2
#define TTFS_VAULT_PW_MIN        4
#define TTFS_VAULT_PW_MAX        128
#define TTFS_VAULT_SEAL_OVERHEAD 36    /* bytes added to every sealed vault file       */

#define TTSB_DB_ENTRIES_MAX      32
#define TTSB_PERSISTABLE (TTOS_CAP_FS_READ | TTOS_CAP_FS_WRITE | TTOS_CAP_PROC | \
                          TTOS_CAP_NET | TTOS_CAP_CLIPBOARD | TTOS_CAP_NET_RAW)
/* caps granted at start to boot-module programs with "system=1" (spec rev 9 §9.11) */
#define TTSB_SYSTEM_GRANT (TTOS_CAP_CONSOLE | TTOS_CAP_GUI | TTOS_CAP_FS_READ | \
                           TTOS_CAP_FS_WRITE | TTOS_CAP_PROC | TTOS_CAP_SYSINFO | \
                           TTOS_CAP_CLIPBOARD | TTOS_CAP_AI)
/* ttnet_sock_poll() result bits, identical to TTOS_POLL_* (abi/net.h) */
#define TTNET_POLL_IN   0x01
#define TTNET_POLL_OUT  0x02
#define TTNET_POLL_ERR  0x04
#define TTNET_POLL_HUP  0x08

typedef struct ttsb_db_entry {
    char     app[32];        /* manifest name (display only), NUL-terminated          */
    char     path[256];      /* normalized absolute executable path, NUL-terminated   */
    uint8_t  elf_sha256[32]; /* SHA-256 over the whole ELF file                       */
    uint64_t allow;          /* permanently granted caps (subset of TTSB_PERSISTABLE) */
    uint64_t deny;           /* permanently denied caps (allow & deny == 0)           */
    uint64_t updated;        /* unix seconds of the last change, 0 = unknown          */
} ttsb_db_entry_t;
TTOS_STATIC_ASSERT(sizeof(ttsb_db_entry_t) == 344, "ttsb_db_entry_t must be 344 bytes");

TTOS_EXTERN_C_BEGIN

/* ======================================================================
 * Section A - Rust exports
 * ====================================================================== */

/* --- A.1 TTFS (rust_modules/ttfs) - existing exports, signatures unchanged --- */
bool     ttfs_rust_init(bool stealth_mode, uint64_t total_blocks);
         /* NEW semantics: normal mode mounts an existing valid volume from the
          * block device (superblock magic ok) and only formats if none exists.
          * Stealth mode always formats a fresh RAM volume. */
bool     ttfs_rust_is_unlocked(void);
bool     ttfs_rust_unlock(const uint8_t* pw_ptr, size_t pw_len);
void     ttfs_rust_lock(void);
void     ttfs_rust_get_stats(ttfs_stats_t* out);
uint64_t ttfs_rust_lookup_path(const uint8_t* path_ptr, size_t path_len);   /* 0 = not found */
size_t   ttfs_rust_list_dir(uint64_t dir_inode, ttfs_node_t* out_entries, size_t max_entries);
int64_t  ttfs_rust_read_file(uint64_t inode_id, uint8_t* out_buf, size_t max_len); /* bytes or <0 */
uint64_t ttfs_rust_write_file(uint64_t dir_inode, const uint8_t* name_ptr, size_t name_len,
                              uint8_t file_type, uint32_t perms,
                              const uint8_t* data_ptr, size_t data_len);
         /* Creates a NEW node. NEW semantics: returns 0 if `name` already exists in
          * dir_inode, if dir_inode is not a directory, or on any error. */

/* --- A.2 TTFS - new exports --- */
int32_t  ttfs_rust_stat(uint64_t inode_id, ttfs_node_t* out);
uint64_t ttfs_rust_lookup_child(uint64_t dir_inode, const uint8_t* name_ptr, size_t name_len); /* 0 = none */
int32_t  ttfs_rust_overwrite(uint64_t inode_id, const uint8_t* data_ptr, size_t data_len);
         /* Replaces the whole content (frees old blocks, allocates new ones).
          * TTOS_ERR_ISDIR for directories, TTOS_ERR_TOOBIG > TTOS_FILE_MAX. */
int32_t  ttfs_rust_unlink(uint64_t inode_id);
         /* Files or EMPTY directories. Root (inode 1) -> TTOS_ERR_PERM. Freed blocks
          * are zero-filled (secure delete) before being released. */
int32_t  ttfs_rust_rename(uint64_t inode_id, uint64_t new_parent_dir,
                          const uint8_t* new_name_ptr, size_t new_name_len);
         /* Move and/or rename. TTOS_ERR_EXIST if target name exists, TTOS_ERR_INVAL
          * when moving a directory into its own subtree. */
int32_t  ttfs_rust_change_password(const uint8_t* old_ptr, size_t old_len,
                                   const uint8_t* new_ptr, size_t new_len);
         /* Re-wraps the volume master key. TTOS_ERR_PERM on wrong old password. */
bool     ttfs_rust_was_formatted(void);
         /* true if the last ttfs_rust_init created a fresh volume. */

/* --- A.1b TTFS vault /home/vault (rust_modules/ttfs, spec rev 7 §5.11) --- */
int32_t  ttfs_rust_vault_state(void);   /* TTFS_VAULT_* or TTOS_ERR_LOCKED (volume locked) */
int32_t  ttfs_rust_vault_setup(const uint8_t* pw_ptr, size_t pw_len);
int32_t  ttfs_rust_vault_unlock(const uint8_t* pw_ptr, size_t pw_len); /* TTOS_ERR_PERM: wrong */
void     ttfs_rust_vault_lock(void);
int32_t  ttfs_rust_vault_change_password(const uint8_t* old_ptr, size_t old_len,
                                         const uint8_t* new_ptr, size_t new_len);

/* --- A.3 Sandbox policy engine (rust_modules/sandbox) --- */
void     ttsb_init(void);
uint64_t ttsb_proc_register(uint32_t pid, const uint8_t* name_ptr, size_t name_len,
                            const uint8_t* manifest_ptr, size_t manifest_len);
         /* Parses the manifest (may be NULL/0 -> console only). Returns the DECLARED
          * capability mask. Auto-grant caps (abi/caps.h) are granted immediately. */
void     ttsb_proc_unregister(uint32_t pid);
int32_t  ttsb_check(uint32_t pid, uint64_t cap);        /* TTSB_ALLOW / TTSB_DENY / TTSB_ASK */
void     ttsb_resolve(uint32_t pid, uint64_t cap, bool allow);
         /* Records a user decision (prompt answer, or revoke from TT-Sec with allow=false). */
uint64_t ttsb_granted(uint32_t pid);
uint64_t ttsb_declared(uint32_t pid);
uint64_t ttsb_cap_for_path(const uint8_t* abs_path_ptr, size_t len, bool write);
         /* Required capability for a normalized absolute path:
          *   /home/vault...            -> TTOS_CAP_VAULT
          *   /system... or /models...  -> TTOS_CAP_FS_SYSTEM
          *   otherwise write           -> TTOS_CAP_FS_WRITE
          *   otherwise read            -> TTOS_CAP_FS_READ                   */
size_t   ttsb_cap_describe(uint64_t cap, uint8_t* out, size_t cap_len);
         /* Human readable German description, e.g. "Dateien in /home schreiben". */
size_t   ttsb_cap_keyword(uint64_t cap, uint8_t* out, size_t cap_len);
         /* Manifest keyword, e.g. "fs_write". */

/* --- A.3b Persistent sandbox decisions & policy DB (rust_modules/sandbox, spec rev 7 §8.9, §8.10) --- */
void     ttsb_proc_identity(uint32_t pid, const uint8_t* path_ptr, size_t path_len,
                            const uint8_t elf_sha256[32]);
         /* Call right after ttsb_proc_register, before any pre-grant. Applies a DB entry
          * with the same path AND hash: allow -> granted, deny -> denied permanently. */
bool     ttsb_can_persist(uint32_t pid, uint64_t cap);
int32_t  ttsb_persist(uint32_t pid, uint64_t cap, bool allow);
         /* Stores the decision for the identity of pid (insert/update by path). */
size_t   ttsb_db_list(ttsb_db_entry_t* out, size_t max);
int32_t  ttsb_db_set(const ttsb_db_entry_t* entry);              /* insert or replace by path */
int32_t  ttsb_db_remove(const uint8_t* path_ptr, size_t path_len);   /* TTOS_ERR_NOENT */
void     ttsb_db_clear(void);                                    /* all entries, not the rules */
bool     ttsb_db_dirty(void);
int64_t  ttsb_db_serialize(uint8_t* out, size_t cap);  /* file bytes, clears dirty; TOOBIG */
int32_t  ttsb_db_load(const uint8_t* data, size_t len);/* 0, TTOS_ERR_IO (corrupt): nothing applied */
void     ttsb_db_counts(uint32_t* grants, uint32_t* rules, uint32_t* netcfg);

/* --- A.3c System apps (rust_modules/sandbox, spec rev 9 §9.11) --- */
uint64_t ttsb_proc_system_grant(uint32_t pid);
         /* manifest had "system=1": grants declared & TTSB_SYSTEM_GRANT (minus permanently
          * denied caps) and returns the granted bits; otherwise 0. Called only by
          * proc::spawn for executables from a read-only boot module. */

/* --- A.4 Crypto helpers (rust_modules/crypto) --- */
void     ttcrypto_sha256(const uint8_t* data, size_t len, uint8_t out_digest[32]);

/* --- A.4b Crypto additions (rust_modules/crypto, spec rev 6 §8.7) --- */
void     ttcrypto_blake3(const uint8_t* data, size_t len, uint8_t out_digest[32]);
int32_t  ttcrypto_chacha20(const uint8_t key[32], const uint8_t nonce[12], uint32_t counter,
                           const uint8_t* in, uint8_t* out, size_t len);
         /* RFC 8439 keystream XOR; in == out allowed. TTOS_ERR_INVAL if the 32-bit
          * block counter would overflow. Returns 0. */
void     ttcrypto_random(uint8_t* out, size_t len);   /* RDRAND, else internal DRBG */
bool     ttcrypto_selftest(void);
         /* Known-answer tests; logs "TTOS_CRYPTO_OK sha256=ok blake3=ok chacha20=ok"
          * or "TTOS_CRYPTO_FAIL alg=<name>". */

/* --- A.5 Network stack & firewall (rust_modules/net_sec, spec rev 6 §4.6, §8.5, §9.7) --- */
void     ttnet_init(bool nic_present, const uint8_t mac[6], bool killswitch);
void     ttnet_poll(void);
void     ttnet_get_info(ttos_net_info_t* out);
int32_t  ttnet_socket(uint32_t pid, uint32_t type);                       /* handle >= 1 */
int32_t  ttnet_bind(uint32_t pid, int32_t h, uint16_t port);
int32_t  ttnet_listen(uint32_t pid, int32_t h);
int32_t  ttnet_accept(uint32_t pid, int32_t h, ttos_sockaddr_t* peer);     /* new handle / AGAIN */
int32_t  ttnet_connect(uint32_t pid, int32_t h, const ttos_sockaddr_t* to); /* 0 / AGAIN / err */
int32_t  ttnet_reset(uint32_t pid, int32_t h);    /* abort connection, back to unbound state */
int64_t  ttnet_send(uint32_t pid, int32_t h, const uint8_t* buf, size_t len);
int64_t  ttnet_recv(uint32_t pid, int32_t h, uint8_t* buf, size_t cap);    /* 0 = EOF */
int64_t  ttnet_sendto(uint32_t pid, int32_t h, const uint8_t* buf, size_t len,
                      const ttos_sockaddr_t* to);
int64_t  ttnet_recvfrom(uint32_t pid, int32_t h, uint8_t* buf, size_t cap, ttos_sockaddr_t* from);
int32_t  ttnet_close(uint32_t pid, int32_t h);
void     ttnet_proc_exited(uint32_t pid); /* also releases capture/scanner owned by pid (rev 9) */
size_t   ttnet_conn_list(ttos_net_conn_t* out, size_t max);
int32_t  ttnet_conn_abort(uint32_t conn_id);
int32_t  ttnet_resolve(uint32_t owner, const uint8_t* name_ptr, size_t name_len, bool first,
                       uint8_t out_addr[4]);                               /* 0 / AGAIN / err */
int32_t  ttnet_ping(uint32_t owner, const uint8_t addr[4], bool first);    /* rtt ms / AGAIN / err */
void     ttnet_cancel(uint32_t owner);                 /* drop pending ping/resolve of owner */
void     ttnet_set_killswitch(bool on, uint32_t by_pid);
bool     ttnet_killswitch(void);
int32_t  ttnet_fw_add(const ttnet_fw_rule_t* rule);                        /* rule id >= 1 */
int32_t  ttnet_fw_remove(uint32_t rule_id);
size_t   ttnet_fw_list(ttnet_fw_rule_t* out, size_t max);
size_t   ttnet_fw_events(ttnet_fw_event_t* out, size_t max);               /* newest first */
int32_t  ttnet_scan_start(const ttnet_scan_req_t* req);
void     ttnet_scan_stop(void);
void     ttnet_scan_status(ttnet_scan_status_t* out);
size_t   ttnet_scan_results(ttnet_scan_result_t* out, size_t start, size_t max);
void     ttnet_cap_start(const ttnet_cap_filter_t* filter);   /* clears the ring */
void     ttnet_cap_stop(void);
bool     ttnet_cap_running(void);
void     ttnet_cap_clear(void);                               /* zero-fills the ring */
size_t   ttnet_cap_list(ttnet_cap_meta_t* out, size_t max);   /* oldest first */
int32_t  ttnet_cap_data(uint32_t seq, uint8_t* out, size_t cap); /* bytes / NOENT */

/* --- A.6 AI host bridge (rust_modules/ai_bridge, spec rev 6 §7.15, §8.6) --- */
void     ttai_init(bool com2_present);
void     ttai_poll(void);
int32_t  ttai_state(void);                                         /* TTAI_STATE_* */
size_t   ttai_model(uint8_t* out, size_t cap);                     /* model name length */
int32_t  ttai_submit(const uint8_t* prompt, size_t len);           /* id >= 1 / AGAIN / err */
int64_t  ttai_read(int32_t id, size_t offset, uint8_t* out, size_t cap, int32_t* status);
         /* copies answer bytes [offset, offset+cap); *status = TTAI_REQ_*; on ERROR the
          * answer buffer holds the ASCII error text. TTOS_ERR_NOENT for unknown ids. */
void     ttai_cancel(int32_t id);

/* --- A.6b Local AI engine & routing (rust_modules/ai_bridge, spec rev 8 §4.9, §8.12) --- */
void     ttai_local_init(bool available, bool stealth);
         /* boot step 8c after ttai_init: default route (stealth or no COM2 -> LOCAL,
          * else HOST); logs "TTOS_AI_ROUTE route=<r> source=default local=<none|idle>" */
int32_t  ttai_set_route(uint32_t route, bool persist);   /* TTOS_AI_ROUTE_LOCAL/HOST, INVAL */
uint32_t ttai_route(void);                                /* current route: LOCAL or HOST    */
void     ttai_get_info(ttos_ai_info_t* out);
int32_t  ttai_submit_ex(uint32_t owner_pid, const ttos_ai_params_t* params,
                        const uint8_t* prompt, size_t len);
         /* id >= 1; AGAIN (route slot busy), INVAL, TOOBIG, PERM (HOST while the
          * setting is LOCAL), NETDOWN (host bridge unavailable), NOENT (no local engine) */
int64_t  ttai_request_owner(int32_t id);                  /* owner pid (0 = kernel) or NOENT */
int32_t  ttai_request_error(int32_t id);                  /* 0 or TTOS_ERR_IO/NETDOWN/NOENT  */
void     ttai_proc_exited(uint32_t pid);                  /* cancels its requests, detaches the engine */
bool     ttai_local_wanted(void);                         /* local job queued, no engine attached */
void     ttai_local_attach(uint32_t pid);                 /* engine spawned -> STARTING      */
void     ttai_local_start_failed(int32_t err);            /* queued job -> error, engine detached */
int32_t  ttai_serve_ready(uint32_t pid, const uint8_t* model, size_t len);
int32_t  ttai_serve_take(uint32_t pid, ttos_ai_job_t* out, uint8_t* prompt, size_t cap);
         /* id >= 1, AGAIN, PERM, INVAL */
int32_t  ttai_serve_emit(uint32_t pid, int32_t id, const uint8_t* data, size_t len);
         /* 0, NOENT (cancelled/unknown: stop), TOOBIG (answer full: stop), PERM, INVAL */
int32_t  ttai_serve_done(uint32_t pid, int32_t id, const uint8_t* err, size_t err_len);
         /* err_len 0 = success; 0, NOENT, PERM, INVAL */

/* --- A.5b IPv4 configuration (rust_modules/net_sec, spec rev 7 §8.5) --- */
int32_t  ttnet_set_ipcfg(const ttnet_ipcfg_t* cfg);
void     ttnet_get_ipcfg(ttnet_ipcfg_t* out);

/* --- A.5c Ring-3 network tools (rust_modules/net_sec, spec rev 9 §4.10, §4.11, §8.14) --- */
int32_t  ttnet_sock_poll(uint32_t pid, int32_t h);   /* TTNET_POLL_* mask or TTOS_ERR_BADF */
int32_t  ttnet_cap_acquire(uint32_t owner, const ttnet_cap_filter_t* filter);
         /* 0 (ring cleared, capture running) or LIMIT (other owner), INVAL (owner 0) */
int32_t  ttnet_cap_release(uint32_t owner, bool clear);  /* 0 or NOENT (not the owner) */
uint32_t ttnet_cap_owner(void);                           /* 0 = free, pid or TTNET_OWNER_SEC */
int32_t  ttnet_scan_acquire(uint32_t owner, const ttnet_scan_req_t* req);
         /* 0, LIMIT (other owner), INVAL, NETDOWN */
int32_t  ttnet_scan_release(uint32_t owner, bool clear);  /* 0 or NOENT */
uint32_t ttnet_scan_owner(void);

/* --- A.7 Zero-trace wipe (all Rust modules, spec rev 7 §8.11) --- */
void     ttos_rust_wipe(void);   /* last Rust call before power-off/reset (R16) */

/* ======================================================================
 * Section B - C++ exports callable from Rust (owner kernel_core)
 * ====================================================================== */
bool     c_block_read(uint64_t block_idx, uint8_t* buf_4k);         /* existing (drivers/ata.cpp) */
bool     c_block_write(uint64_t block_idx, const uint8_t* buf_4k);  /* existing (drivers/ata.cpp) */
void     ttos_k_log(const uint8_t* msg_ptr, size_t msg_len);         /* serial log line "[RUST] ..." */
uint64_t ttos_k_uptime_ms(void);
/* NIC (kernel/drivers/e1000.cpp, spec rev 6 §5.8) */
bool     c_net_present(void);
bool     c_net_link_up(void);
int32_t  c_net_rx(uint8_t* buf, size_t cap);          /* frame length, 0 = none, TTOS_ERR_TOOBIG */
int32_t  c_net_tx(const uint8_t* frame, size_t len);  /* 0, TTOS_ERR_AGAIN, TTOS_ERR_INVAL */
/* COM2 UART (kernel/drivers/serial.cpp, spec rev 6 §5.9) */
bool     c_com2_present(void);
size_t   c_com2_read(uint8_t* buf, size_t cap);       /* bytes taken from the RX ring */
size_t   c_com2_write(const uint8_t* buf, size_t len);/* bytes queued in the TX ring */
/* NIC driver name (kernel/drivers/nic.cpp, spec rev 7 §5.10) */
size_t   c_net_driver(uint8_t* out, size_t cap);   /* "e1000", "virtio" or "", returns length */
/* Wall clock (kernel/rust_glue.cpp, spec rev 7 §8.8) */
uint64_t ttos_k_unix_time(void);                    /* seconds as syscall 27, 0 if unknown */

TTOS_EXTERN_C_END
