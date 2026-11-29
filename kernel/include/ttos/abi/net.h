/*
 * TTOS 1.0 - Shared ABI: IPv4 networking (sockets, interface info, connections)
 *
 * FROZEN INTERFACE (owner: architect, spec rev 6 §4.6). Kernel side: sched_abi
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
    char     nic[16];                   /* "e1000" or "", NUL-terminated           */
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
