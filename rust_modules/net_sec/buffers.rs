// TTOS 1.0 - Static Zero-Alloc Buffer Pools for smoltcp 0.12.0 (spec rev 6 §8.1 R4/R13, §8.5)
// Every buffer lives in static .bss; slots are exclusively owned while in_use == true and
// returned ONLY after the corresponding socket is removed from SocketSet.

use smoltcp::iface::SocketStorage;
use smoltcp::socket::{dns, icmp, tcp, udp};

use crate::abi::SyncCell;

pub const SOCKET_SET_CAP: usize = 40;
pub const USER_TCP_POOL_COUNT: usize = 26; // 16 active + 2 listen reserve + 8 closing
pub const USER_UDP_POOL_COUNT: usize = 16;
pub const SCAN_TCP_POOL_COUNT: usize = 8;
pub const ICMP_POOL_COUNT: usize = 2; // 0 = ping (0x5454), 1 = scanner ping (0x5455)
pub const DNS_QUERY_SLOTS: usize = 4;

const USER_TCP_BUF: usize = 8192;
const USER_UDP_META: usize = 8;
const USER_UDP_BUF: usize = 8192;
const SCAN_TCP_RX: usize = 512;
const SCAN_TCP_TX: usize = 64;
const ICMP_META: usize = 4;
const ICMP_BUF: usize = 1024;

struct StaticPools {
    socket_storage: [SocketStorage<'static>; SOCKET_SET_CAP],

    tcp_used: [bool; USER_TCP_POOL_COUNT],
    tcp_rx: [[u8; USER_TCP_BUF]; USER_TCP_POOL_COUNT],
    tcp_tx: [[u8; USER_TCP_BUF]; USER_TCP_POOL_COUNT],

    udp_used: [bool; USER_UDP_POOL_COUNT],
    udp_rx_meta: [[udp::PacketMetadata; USER_UDP_META]; USER_UDP_POOL_COUNT],
    udp_tx_meta: [[udp::PacketMetadata; USER_UDP_META]; USER_UDP_POOL_COUNT],
    udp_rx_data: [[u8; USER_UDP_BUF]; USER_UDP_POOL_COUNT],
    udp_tx_data: [[u8; USER_UDP_BUF]; USER_UDP_POOL_COUNT],

    scan_tcp_used: [bool; SCAN_TCP_POOL_COUNT],
    scan_tcp_rx: [[u8; SCAN_TCP_RX]; SCAN_TCP_POOL_COUNT],
    scan_tcp_tx: [[u8; SCAN_TCP_TX]; SCAN_TCP_POOL_COUNT],

    icmp_rx_meta: [[icmp::PacketMetadata; ICMP_META]; ICMP_POOL_COUNT],
    icmp_tx_meta: [[icmp::PacketMetadata; ICMP_META]; ICMP_POOL_COUNT],
    icmp_rx_data: [[u8; ICMP_BUF]; ICMP_POOL_COUNT],
    icmp_tx_data: [[u8; ICMP_BUF]; ICMP_POOL_COUNT],

    dns_queries: [Option<dns::DnsQuery>; DNS_QUERY_SLOTS],
}

const NONE_DNS_QUERY: Option<dns::DnsQuery> = None;

static POOLS: SyncCell<StaticPools> = SyncCell::new(StaticPools {
    socket_storage: [SocketStorage::EMPTY; SOCKET_SET_CAP],

    tcp_used: [false; USER_TCP_POOL_COUNT],
    tcp_rx: [[0u8; USER_TCP_BUF]; USER_TCP_POOL_COUNT],
    tcp_tx: [[0u8; USER_TCP_BUF]; USER_TCP_POOL_COUNT],

    udp_used: [false; USER_UDP_POOL_COUNT],
    udp_rx_meta: [[udp::PacketMetadata::EMPTY; USER_UDP_META]; USER_UDP_POOL_COUNT],
    udp_tx_meta: [[udp::PacketMetadata::EMPTY; USER_UDP_META]; USER_UDP_POOL_COUNT],
    udp_rx_data: [[0u8; USER_UDP_BUF]; USER_UDP_POOL_COUNT],
    udp_tx_data: [[0u8; USER_UDP_BUF]; USER_UDP_POOL_COUNT],

    scan_tcp_used: [false; SCAN_TCP_POOL_COUNT],
    scan_tcp_rx: [[0u8; SCAN_TCP_RX]; SCAN_TCP_POOL_COUNT],
    scan_tcp_tx: [[0u8; SCAN_TCP_TX]; SCAN_TCP_POOL_COUNT],

    icmp_rx_meta: [[icmp::PacketMetadata::EMPTY; ICMP_META]; ICMP_POOL_COUNT],
    icmp_tx_meta: [[icmp::PacketMetadata::EMPTY; ICMP_META]; ICMP_POOL_COUNT],
    icmp_rx_data: [[0u8; ICMP_BUF]; ICMP_POOL_COUNT],
    icmp_tx_data: [[0u8; ICMP_BUF]; ICMP_POOL_COUNT],

    dns_queries: [NONE_DNS_QUERY; DNS_QUERY_SLOTS],
});

/// Resets all pool ownership flags and yields `&'static mut [SocketStorage]` for `SocketSet::new`.
/// Must only be called when any previous `SocketSet` has already been dropped (e.g. `ttnet_init`).
pub unsafe fn reset_and_take_socket_storage() -> &'static mut [SocketStorage<'static>] {
    let p = POOLS.get_mut();
    p.tcp_used = [false; USER_TCP_POOL_COUNT];
    p.udp_used = [false; USER_UDP_POOL_COUNT];
    p.scan_tcp_used = [false; SCAN_TCP_POOL_COUNT];
    for q in p.dns_queries.iter_mut() {
        *q = None;
    }
    for s in p.socket_storage.iter_mut() {
        *s = SocketStorage::EMPTY;
    }
    &mut p.socket_storage[..]
}

pub unsafe fn alloc_user_tcp() -> Option<(usize, tcp::Socket<'static>)> {
    let p = POOLS.get_mut();
    let mut i = 0;
    while i < USER_TCP_POOL_COUNT {
        if !p.tcp_used[i] {
            p.tcp_used[i] = true;
            let rx_ptr = p.tcp_rx[i].as_mut_ptr();
            let tx_ptr = p.tcp_tx[i].as_mut_ptr();
            let rx = core::slice::from_raw_parts_mut(rx_ptr, USER_TCP_BUF);
            let tx = core::slice::from_raw_parts_mut(tx_ptr, USER_TCP_BUF);
            let sock = tcp::Socket::new(
                tcp::SocketBuffer::new(rx),
                tcp::SocketBuffer::new(tx),
            );
            return Some((i, sock));
        }
        i += 1;
    }
    None
}

pub unsafe fn free_user_tcp(idx: usize) {
    if idx < USER_TCP_POOL_COUNT {
        let p = POOLS.get_mut();
        p.tcp_used[idx] = false;
    }
}

pub unsafe fn alloc_user_udp() -> Option<(usize, udp::Socket<'static>)> {
    let p = POOLS.get_mut();
    let mut i = 0;
    while i < USER_UDP_POOL_COUNT {
        if !p.udp_used[i] {
            p.udp_used[i] = true;
            let rx_m = core::slice::from_raw_parts_mut(p.udp_rx_meta[i].as_mut_ptr(), USER_UDP_META);
            let tx_m = core::slice::from_raw_parts_mut(p.udp_tx_meta[i].as_mut_ptr(), USER_UDP_META);
            let rx_d = core::slice::from_raw_parts_mut(p.udp_rx_data[i].as_mut_ptr(), USER_UDP_BUF);
            let tx_d = core::slice::from_raw_parts_mut(p.udp_tx_data[i].as_mut_ptr(), USER_UDP_BUF);
            let sock = udp::Socket::new(
                udp::PacketBuffer::new(rx_m, rx_d),
                udp::PacketBuffer::new(tx_m, tx_d),
            );
            return Some((i, sock));
        }
        i += 1;
    }
    None
}

pub unsafe fn free_user_udp(idx: usize) {
    if idx < USER_UDP_POOL_COUNT {
        let p = POOLS.get_mut();
        p.udp_used[idx] = false;
    }
}

pub unsafe fn alloc_scan_tcp() -> Option<(usize, tcp::Socket<'static>)> {
    let p = POOLS.get_mut();
    let mut i = 0;
    while i < SCAN_TCP_POOL_COUNT {
        if !p.scan_tcp_used[i] {
            p.scan_tcp_used[i] = true;
            let rx = core::slice::from_raw_parts_mut(p.scan_tcp_rx[i].as_mut_ptr(), SCAN_TCP_RX);
            let tx = core::slice::from_raw_parts_mut(p.scan_tcp_tx[i].as_mut_ptr(), SCAN_TCP_TX);
            let sock = tcp::Socket::new(
                tcp::SocketBuffer::new(rx),
                tcp::SocketBuffer::new(tx),
            );
            return Some((i, sock));
        }
        i += 1;
    }
    None
}

pub unsafe fn free_scan_tcp(idx: usize) {
    if idx < SCAN_TCP_POOL_COUNT {
        let p = POOLS.get_mut();
        p.scan_tcp_used[idx] = false;
    }
}

pub unsafe fn take_icmp_socket(idx: usize) -> icmp::Socket<'static> {
    let p = POOLS.get_mut();
    let rx_m = core::slice::from_raw_parts_mut(p.icmp_rx_meta[idx].as_mut_ptr(), ICMP_META);
    let tx_m = core::slice::from_raw_parts_mut(p.icmp_tx_meta[idx].as_mut_ptr(), ICMP_META);
    let rx_d = core::slice::from_raw_parts_mut(p.icmp_rx_data[idx].as_mut_ptr(), ICMP_BUF);
    let tx_d = core::slice::from_raw_parts_mut(p.icmp_tx_data[idx].as_mut_ptr(), ICMP_BUF);
    icmp::Socket::new(
        icmp::PacketBuffer::new(rx_m, rx_d),
        icmp::PacketBuffer::new(tx_m, tx_d),
    )
}

pub unsafe fn take_dns_socket() -> dns::Socket<'static> {
    let p = POOLS.get_mut();
    let queries = core::slice::from_raw_parts_mut(p.dns_queries.as_mut_ptr(), DNS_QUERY_SLOTS);
    dns::Socket::new(&[], queries)
}
