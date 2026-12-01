/*
 * TTOS 1.0 - Shared ABI: IPv4 networking (sockets, interface info, connections)
 *
 * FROZEN INTERFACE (owner: architect, spec rev 6 §4.6, rev 9 §4.10, §4.11). Kernel side: sched_abi
 * (kernel/syscall/) on top of rust_modules/net_sec (ttnet_*, abi/kernel_rust.h).
 * User side: userspace/libttos (ttos_net_* in ttos.h). Mirrored in rust_modules/abi.rs.
 */
#pragma once

#include "ttos/abi/types.h"

/* Socket types (TTOS_SYS_NET_SOCKET) and protocol ids (connections, rules). */
#define TTOS_NET_TCP            1u
#define TTOS_NET_UDP            2u
#define TTOS_NET_ICMP           3u      /* protocol id only, not a socket type    */

/* Limits */
#define TTOS_NET_SOCK_MAX_PROC  8u      /* open sockets per process                */
#define TTOS_NET_SOCK_MAX       16u     /* open user sockets system-wide           */
#define TTOS_NET_IO_MAX         8192u   /* max bytes per SEND/RECV/SENDTO/RECVFROM */
#define TTOS_NET_UDP_MAX        1472u   /* max UDP payload (no IP fragmentation)   */
#define TTOS_NET_CONN_MAX       32u     /* max entries returned by NET_CONNS       */
#define TTOS_NET_NAME_MAX       253u    /* max DNS name length (NET_RESOLVE)       */
#define TTOS_NET_EPHEMERAL_LO   49152u  /* ephemeral ports 49152..65535            */
#define TTOS_AI_PROMPT_MAX      4096u   /* max prompt bytes (AI_ASK)               */
#define TTOS_AI_ANSWER_MAX      16384u  /* max answer bytes kept per request       */

/* Timeouts of blocking network syscalls (int64 timeout_ms). */
#define TTOS_NET_NOWAIT         0       /* never block, TTOS_ERR_AGAIN instead      */
#define TTOS_NET_FOREVER        (-1)    /* no limit: ACCEPT, SEND, RECV, RECVFROM   */
#define TTOS_NET_TIMEOUT_MAX    600000  /* largest positive timeout                 */

/* TTOS_SYS_NET_KILLSWITCH argument: ring 3 may only switch the kill switch on. */
#define TTOS_NET_KILL_ON        1u

/* TCP states (ttos_net_conn_t.state, 0 for UDP sockets). */
#define TTOS_TCP_CLOSED         0
#define TTOS_TCP_LISTEN         1
#define TTOS_TCP_SYN_SENT       2
#define TTOS_TCP_SYN_RECEIVED   3
#define TTOS_TCP_ESTABLISHED    4
#define TTOS_TCP_FIN_WAIT_1     5
#define TTOS_TCP_FIN_WAIT_2     6
#define TTOS_TCP_CLOSE_WAIT     7
#define TTOS_TCP_CLOSING        8
#define TTOS_TCP_LAST_ACK       9
#define TTOS_TCP_TIME_WAIT      10

/* ttos_net_info_t.dhcp_state */
#define TTOS_NET_DHCP_OFF       0       /* no NIC                                  */
#define TTOS_NET_DHCP_RUNNING   1       /* no lease yet / lease lost               */
#define TTOS_NET_DHCP_BOUND     2       /* lease active, interface configured      */
#define TTOS_NET_DHCP_STATIC    3       /* static IPv4 configuration (spec rev 7 §8.5) */

/* IPv4 socket address: addr in dotted order (10.0.2.2 = {10,0,2,2}), port in host order. */
typedef struct ttos_sockaddr {
    uint8_t  addr[4];
    uint16_t port;
    uint16_t _pad;                      /* must be 0                               */
} ttos_sockaddr_t;
TTOS_STATIC_ASSERT(sizeof(ttos_sockaddr_t) == 8, "ttos_sockaddr_t must be 8 bytes");

/* TTOS_SYS_NET_INFO (cap SYSINFO) */
typedef struct ttos_net_info {
    uint8_t  present;                   /* 1 = NIC found and driver ready          */
    uint8_t  link_up;
    uint8_t  configured;                /* 1 = IPv4 address active                 */
    uint8_t  killswitch;                /* 1 = kill switch engaged                 */
    uint8_t  mac[6];
    uint8_t  prefix_len;
    uint8_t  dhcp_state;                /* TTOS_NET_DHCP_*                         */
    uint8_t  ip[4];
    uint8_t  gateway[4];
    uint8_t  dns[4];                    /* 0.0.0.0 = none                          */
    uint32_t active_conns;              /* sockets not CLOSED (user + kernel)      */
    uint32_t _pad0;
    uint64_t rx_packets;
    uint64_t tx_packets;
    uint64_t rx_bytes;                  /* Ethernet frame bytes                    */
    uint64_t tx_bytes;
    uint64_t in_blocked;                /* inbound frames dropped (firewall, kill switch) */
    uint64_t out_blocked;               /* outbound attempts/frames blocked        */
    uint32_t rx_rate;                   /* bytes/s over the last full second       */
    uint32_t tx_rate;
    uint64_t last_block_ms;             /* uptime of the last block, 0 = never     */
    char     nic[16];                   /* "e1000", "virtio" or "", NUL-terminated */
} ttos_net_info_t;
TTOS_STATIC_ASSERT(sizeof(ttos_net_info_t) == 112, "ttos_net_info_t must be 112 bytes");

/* TTOS_SYS_NET_CONNS (cap SYSINFO) */
typedef struct ttos_net_conn {
    uint32_t id;                        /* unique while the socket exists          */
    uint32_t pid;                       /* owner, 0 = kernel (DHCP, DNS, TT-Sec)   */
    uint8_t  proto;                     /* TTOS_NET_TCP / TTOS_NET_UDP             */
    uint8_t  state;                     /* TTOS_TCP_* (0 for UDP)                  */
    uint16_t local_port;
    uint8_t  remote_addr[4];            /* 0.0.0.0 = none                          */
    uint16_t remote_port;
    uint16_t _pad0;
    uint32_t _pad1;
    uint64_t rx_bytes;                  /* payload bytes                           */
    uint64_t tx_bytes;
    char     app[32];                   /* manifest name of the owner, "kernel" for pid 0 */
} ttos_net_conn_t;
TTOS_STATIC_ASSERT(sizeof(ttos_net_conn_t) == 72, "ttos_net_conn_t must be 72 bytes");

/* ---- NET_POLL (spec rev 9 §4.10) ------------------------------------------- */
#define TTOS_POLL_MAX           32u     /* max items per NET_POLL                  */
#define TTOS_POLL_SOCKET        1u      /* handle = socket handle of the caller     */
#define TTOS_POLL_WINDOW        2u      /* handle = window handle of the caller     */
#define TTOS_POLL_AI            3u      /* handle = the caller's open AI_STREAM id  */
#define TTOS_POLL_IN            0x01u   /* data / connection / event / AI bytes     */
#define TTOS_POLL_OUT           0x02u   /* socket writable or connect finished      */
#define TTOS_POLL_ERR           0x04u   /* always reported: reset / refused         */
#define TTOS_POLL_HUP           0x08u   /* always reported: peer closed             */
#define TTOS_POLL_NVAL          0x10u   /* always reported: invalid handle or kind  */

typedef struct ttos_poll_item {
    int64_t  handle;
    uint16_t kind;                      /* TTOS_POLL_SOCKET / _WINDOW / _AI         */
    uint16_t events;                    /* TTOS_POLL_IN | TTOS_POLL_OUT             */
    uint16_t revents;                   /* set by the kernel                        */
    uint16_t _pad;                      /* must be 0                                */
} ttos_poll_item_t;
TTOS_STATIC_ASSERT(sizeof(ttos_poll_item_t) == 16, "ttos_poll_item_t must be 16 bytes");

/* ---- ring-3 network tools, cap TTOS_CAP_NET_RAW (spec rev 9 §4.11) ----------
 * Layouts are identical to the ttnet_* types of the kernel (kernel_rust.h). */
#define TTOS_CAPTURE_SNAPLEN    1514u   /* bytes kept per captured frame            */
#define TTOS_CAPTURE_RELEASE    0x01u   /* NET_CAP_STOP: zero the ring, give it up  */
#define TTOS_SCAN_STOP          0x01u   /* NET_SCAN_STATUS: stop, keep results      */
#define TTOS_SCAN_RELEASE       0x02u   /* NET_SCAN_STATUS: stop, zero, give it up  */
#define TTOS_SCAN_TCP           1u
#define TTOS_SCAN_PING          2u
#define TTOS_PROBE_OPEN         1u
#define TTOS_PROBE_UP           4u
#define TTOS_NET_PROTO_ARP      4u      /* capture only                             */
#define TTOS_NET_PROTO_OTHER    5u      /* capture only                             */
#define TTOS_DIR_IN             1u
#define TTOS_DIR_OUT            2u
#define TTOS_FW_ALLOW           1u
#define TTOS_FW_BLOCK           2u
#define TTOS_FW_F_PERSIST       0x01u
#define TTOS_FW_LIST_RULES      1u
#define TTOS_FW_LIST_EVENTS     2u

typedef struct ttos_capture_filter {
    uint8_t  proto;      /* 0 any, TTOS_NET_TCP/UDP/ICMP, TTOS_NET_PROTO_ARP        */
    uint8_t  has_addr;   /* 1 = addr must be source or destination                */
    uint16_t port;       /* 0 any                                                 */
    uint8_t  addr[4];
} ttos_capture_filter_t;
TTOS_STATIC_ASSERT(sizeof(ttos_capture_filter_t) == 8, "ttos_capture_filter_t must be 8 bytes");

/* NET_CAP_READ record: ttos_capture_meta_t, then min(len, TTOS_CAPTURE_SNAPLEN) frame bytes,
 * then zero padding to the next multiple of 8. */
typedef struct ttos_capture_meta {
    uint32_t seq;        /* 1.., increasing                                        */
    uint32_t len;        /* original frame length                                  */
    uint64_t time_ms;
    uint8_t  dir;        /* TTOS_DIR_*                                             */
    uint8_t  proto;      /* TTOS_NET_TCP/UDP/ICMP, TTOS_NET_PROTO_ARP/OTHER        */
    uint8_t  verdict;    /* 0 passed, 1 dropped (firewall / kill switch)           */
    uint8_t  _pad;
    uint8_t  src_addr[4];
    uint8_t  dst_addr[4];
    uint16_t src_port;
    uint16_t dst_port;
} ttos_capture_meta_t;
TTOS_STATIC_ASSERT(sizeof(ttos_capture_meta_t) == 32, "ttos_capture_meta_t must be 32 bytes");

typedef struct ttos_scan_req {
    uint8_t  first_addr[4];
    uint16_t host_count;   /* 1..256 consecutive addresses                          */
    uint8_t  mode;         /* TTOS_SCAN_TCP / TTOS_SCAN_PING                        */
    uint8_t  parallel;     /* 1..8                                                  */
    uint16_t timeout_ms;   /* per probe, 50..5000                                   */
    uint8_t  range_count;  /* TCP: 1..8                                             */
    uint8_t  grab_banner;  /* 1 = read up to 64 bytes from open ports               */
    uint16_t port_lo[8];
    uint16_t port_hi[8];
} ttos_scan_req_t;
TTOS_STATIC_ASSERT(sizeof(ttos_scan_req_t) == 44, "ttos_scan_req_t must be 44 bytes");

typedef struct ttos_scan_status {
    uint8_t  running;
    uint8_t  _pad[3];
    uint32_t probes_total;
    uint32_t probes_done;
    uint32_t open_count;
} ttos_scan_status_t;
TTOS_STATIC_ASSERT(sizeof(ttos_scan_status_t) == 16, "ttos_scan_status_t must be 16 bytes");

typedef struct ttos_scan_result {
    uint8_t  addr[4];
    uint16_t port;         /* 0 for PING                                            */
    uint8_t  state;        /* TTOS_PROBE_OPEN or TTOS_PROBE_UP                      */
    uint8_t  banner_len;
    uint32_t rtt_ms;
    char     banner[64];   /* raw bytes, not NUL-terminated                         */
} ttos_scan_result_t;
TTOS_STATIC_ASSERT(sizeof(ttos_scan_result_t) == 76, "ttos_scan_result_t must be 76 bytes");

typedef struct ttos_fw_rule {
    uint32_t id;           /* assigned by NET_FW_ADD                                 */
    uint8_t  dir;          /* TTOS_DIR_*                                             */
    uint8_t  action;       /* TTOS_FW_ALLOW / TTOS_FW_BLOCK                          */
    uint8_t  proto;        /* TTOS_NET_TCP/UDP/ICMP, 0 = any                         */
    uint8_t  flags;        /* TTOS_FW_F_PERSIST                                      */
    uint16_t port;
    uint16_t _pad1;
    uint32_t pid;          /* 0 = every process named app                            */
    char     app[32];
    uint64_t hits;
} ttos_fw_rule_t;
TTOS_STATIC_ASSERT(sizeof(ttos_fw_rule_t) == 56, "ttos_fw_rule_t must be 56 bytes");

typedef struct ttos_fw_event {
    uint64_t time_ms;
    uint8_t  dir;
    uint8_t  proto;
    uint8_t  reason;       /* 1..5 as TTNET_REASON_* (spec rev 6 §9.7)               */
    uint8_t  _pad;
    uint8_t  remote_addr[4];
    uint16_t remote_port;
    uint16_t local_port;
    uint32_t pid;
    char     app[32];
} ttos_fw_event_t;
TTOS_STATIC_ASSERT(sizeof(ttos_fw_event_t) == 56, "ttos_fw_event_t must be 56 bytes");
