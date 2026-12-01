// TTOS 1.0 - Network Stack, Kernel Firewall, Kill-Switch, Scanner & Sniffer
// Spec rev 6 §4.6, §8.4 A.5, §8.5, §9.7, §9.8.
// Built on vendored smoltcp 0.12.0, zero alloc (R4), static buffers (R13).

pub mod buffers;
pub mod capture;
pub mod firewall;
pub mod ipcfg;
pub mod parse;

use core::slice;

use smoltcp::iface::{Config, Interface, PollIngressSingleResult, SocketHandle, SocketSet};
use smoltcp::phy::{ChecksumCapabilities, Device, DeviceCapabilities, Medium, RxToken, TxToken};
use smoltcp::socket::{dhcpv4, dns, icmp, tcp, udp};
use smoltcp::time::Instant;
use smoltcp::wire::{
    DnsQueryType, EthernetAddress, HardwareAddress, Icmpv4Packet, Icmpv4Repr, IpAddress, IpCidr,
    IpEndpoint, Ipv4Address, Ipv4Cidr,
};

use crate::abi::{
    zero_bytes, zero_raw, SyncCell, TtnetCapFilter, TtnetCapMeta, TtnetFwEvent, TtnetFwRule,
    TtnetIpcfg, TtnetScanReq, TtnetScanResult, TtnetScanStatus, TtosNetConn, TtosNetInfo,
    TtosSockaddr, TTNET_DIR_IN, TTNET_DIR_OUT, TTNET_FW_F_PERSIST, TTNET_IPCFG_DHCP,
    TTNET_IPCFG_SRC_CMDLINE, TTNET_IPCFG_SRC_DB, TTNET_IPCFG_SRC_USER, TTNET_IPCFG_STATIC,
    TTNET_OWNER_SEC, TTNET_POLL_ERR, TTNET_POLL_HUP, TTNET_POLL_IN, TTNET_POLL_OUT,
    TTNET_PROBE_OPEN, TTNET_PROBE_UP, TTNET_REASON_ICMP_IN, TTNET_REASON_IN_DEFAULT,
    TTNET_REASON_IN_NOSOCK, TTNET_SCAN_PING, TTNET_SCAN_PROBES_MAX, TTNET_SCAN_RESULTS_MAX,
    TTNET_SCAN_TCP, TTOS_ERR_ADDRINUSE, TTOS_ERR_AGAIN, TTOS_ERR_BADF, TTOS_ERR_CONNREFUSED,
    TTOS_ERR_CONNRESET, TTOS_ERR_INVAL, TTOS_ERR_LIMIT, TTOS_ERR_NETDOWN, TTOS_ERR_NOENT,
    TTOS_ERR_NOTCONN, TTOS_ERR_TOOBIG, TTOS_ERR_UNREACH, TTOS_NET_DHCP_BOUND, TTOS_NET_DHCP_OFF,
    TTOS_NET_DHCP_RUNNING, TTOS_NET_DHCP_STATIC, TTOS_NET_EPHEMERAL_LO, TTOS_NET_ICMP,
    TTOS_NET_IO_MAX, TTOS_NET_NAME_MAX, TTOS_NET_SOCK_MAX, TTOS_NET_SOCK_MAX_PROC, TTOS_NET_TCP,
    TTOS_NET_UDP, TTOS_NET_UDP_MAX, TTOS_OK, TTOS_TCP_CLOSED, TTOS_TCP_CLOSE_WAIT,
    TTOS_TCP_CLOSING, TTOS_TCP_ESTABLISHED, TTOS_TCP_FIN_WAIT_1, TTOS_TCP_FIN_WAIT_2,
    TTOS_TCP_LAST_ACK, TTOS_TCP_LISTEN, TTOS_TCP_SYN_RECEIVED, TTOS_TCP_SYN_SENT,
    TTOS_TCP_TIME_WAIT,
};
use crate::crypto;
use crate::klog::{self, LogBuf};
use crate::sandbox;

use capture::CaptureRing;
use firewall::{cstr32_slice, Firewall, FwLogRequest, InboundDecision, SockOwnerInfo, SocketLookup};
use parse::{parse_ethernet, ParsedFrame};

extern "C" {
    #[allow(dead_code)]
    fn c_net_present() -> bool;
    fn c_net_link_up() -> bool;
    fn c_net_rx(buf: *mut u8, cap: usize) -> i32;
    fn c_net_tx(frame: *const u8, len: usize) -> i32;
    fn c_net_driver(out: *mut u8, cap: usize) -> usize;
}

const FRAME_BUF_SIZE: usize = 1536;
const ETHERNET_MTU: usize = 1514;
const MAX_RX_PER_POLL: usize = 32;
const MAX_TX_PER_POLL: usize = 32;
const MAX_CLOSING_SLOTS: usize = 8;
const CLOSE_TIMEOUT_MS: u64 = 5_000;
const UDP_RECENT_PEERS_MAX: usize = 4;
const UDP_RECENT_TTL_MS: u64 = 120_000;
const MAX_PING_OWNERS: usize = 8;
const MAX_DNS_OWNERS: usize = 4;
const MAX_SCAN_PARALLEL: usize = 8;
const ICMP_IDENT_PING: u16 = 0x5454;
const ICMP_IDENT_SCAN: u16 = 0x5455;
const DHCP_CLIENT_PORT: u16 = 68;
const DNS_SERVER_PORT: u16 = 53;

// =========================================================================
// Helper Conversions & Logging
// =========================================================================

fn map_tcp_state(s: tcp::State) -> u8 {
    match s {
        tcp::State::Closed => TTOS_TCP_CLOSED,
        tcp::State::Listen => TTOS_TCP_LISTEN,
        tcp::State::SynSent => TTOS_TCP_SYN_SENT,
        tcp::State::SynReceived => TTOS_TCP_SYN_RECEIVED,
        tcp::State::Established => TTOS_TCP_ESTABLISHED,
        tcp::State::FinWait1 => TTOS_TCP_FIN_WAIT_1,
        tcp::State::FinWait2 => TTOS_TCP_FIN_WAIT_2,
        tcp::State::CloseWait => TTOS_TCP_CLOSE_WAIT,
        tcp::State::Closing => TTOS_TCP_CLOSING,
        tcp::State::LastAck => TTOS_TCP_LAST_ACK,
        tcp::State::TimeWait => TTOS_TCP_TIME_WAIT,
    }
}

fn proto_name(p: u8) -> &'static str {
    match p as u32 {
        TTOS_NET_TCP => "tcp",
        TTOS_NET_UDP => "udp",
        TTOS_NET_ICMP => "icmp",
        _ => "other",
    }
}

fn emit_fw_log(req: &FwLogRequest) {
    let mut lb = LogBuf::new();
    if req.dir == TTNET_DIR_IN {
        let reason_str = match req.reason {
            TTNET_REASON_IN_DEFAULT => "default_deny",
            TTNET_REASON_IN_NOSOCK => "no_socket",
            TTNET_REASON_ICMP_IN => "icmp",
            _ => "other",
        };
        lb.push_str("TTOS_FW_BLOCK dir=in proto=");
        lb.push_str(proto_name(req.proto));
        lb.push_str(" dport=");
        lb.push_u16(req.local_port);
        lb.push_str(" src=");
        lb.push_ipv4(req.remote_addr);
        lb.push_str(":");
        lb.push_u16(req.remote_port);
        lb.push_str(" reason=");
        lb.push_str(reason_str);
    } else {
        lb.push_str("TTOS_FW_BLOCK dir=out proto=");
        lb.push_str(proto_name(req.proto));
        lb.push_str(" dst=");
        lb.push_ipv4(req.remote_addr);
        lb.push_str(":");
        lb.push_u16(req.remote_port);
        lb.push_str(" pid=");
        lb.push_u32(req.pid);
        lb.push_str(" app=");
        lb.push_bytes(cstr32_slice(&req.app));
        lb.push_str(" reason=rule");
    }
    klog::log_bytes(lb.as_bytes());
}

fn is_invalid_dest_ip(addr: [u8; 4]) -> bool {
    addr == [0, 0, 0, 0] || addr == [255, 255, 255, 255] || (addr[0] & 0xF0) == 0xE0
}

fn ipv4_in_subnet(a: [u8; 4], b: [u8; 4], prefix_len: u8) -> bool {
    if prefix_len == 0 {
        return true;
    }
    let mask: u32 = if prefix_len >= 32 {
        u32::MAX
    } else {
        !0u32 << (32 - prefix_len)
    };
    (u32::from_be_bytes(a) & mask) == (u32::from_be_bytes(b) & mask)
}

fn parse_dotted_ipv4(s: &[u8]) -> Option<[u8; 4]> {
    if s.is_empty() || s.len() > 15 {
        return None;
    }
    let mut out = [0u8; 4];
    let mut part = 0usize;
    let mut val: u32 = 0;
    let mut digits = 0usize;
    for &c in s {
        if c == b'.' {
            if digits == 0 || part >= 3 {
                return None;
            }
            out[part] = val as u8;
            part += 1;
            val = 0;
            digits = 0;
        } else if c.is_ascii_digit() {
            if digits > 0 && val == 0 {
                // Reject leading zero like "01"
                return None;
            }
            val = val * 10 + (c - b'0') as u32;
            if val > 255 {
                return None;
            }
            digits += 1;
        } else {
            return None;
        }
    }
    if part != 3 || digits == 0 {
        return None;
    }
    out[3] = val as u8;
    Some(out)
}

fn copy_app_str(name: &[u8]) -> [u8; 32] {
    let mut out = [0u8; 32];
    let n = name.len().min(31);
    out[..n].copy_from_slice(&name[..n]);
    out
}

// =========================================================================
// Socket, Ping, DNS, Scanner Slot Structures
// =========================================================================

#[derive(Clone, Copy, PartialEq, Eq)]
enum UserSockMode {
    Unbound,
    Bound,
    Listening,
    Connecting,
    Connected,
    Reset,
    Killed,
}

#[derive(Clone, Copy)]
struct RecentPeer {
    valid: bool,
    addr: [u8; 4],
    port: u16,
    last_ms: u64,
}

impl RecentPeer {
    const fn empty() -> Self {
        Self {
            valid: false,
            addr: [0; 4],
            port: 0,
            last_ms: 0,
        }
    }
}

#[derive(Clone, Copy)]
struct UserSlot {
    in_use: bool,
    handle: i32,
    pid: u32,
    app: [u8; 32],
    proto: u8, // TTOS_NET_TCP or TTOS_NET_UDP
    mode: UserSockMode,
    smol_handle: Option<SocketHandle>,
    pool_idx: usize,

    local_port: u16,
    remote_addr: [u8; 4],
    remote_port: u16,
    tcp_state: u8,
    saw_established: bool,
    saw_close_wait: bool,

    // Listen pending accepted connection (at most 1 per listener)
    pending_smol: Option<SocketHandle>,
    pending_pool: usize,
    pending_peer_addr: [u8; 4],
    pending_peer_port: u16,
    pending_tcp_state: u8,

    // UDP recent peers & default peer
    udp_has_default_peer: bool,
    recent_peers: [RecentPeer; UDP_RECENT_PEERS_MAX],

    rx_bytes: u64,
    tx_bytes: u64,
}

impl UserSlot {
    const fn empty() -> Self {
        Self {
            in_use: false,
            handle: 0,
            pid: 0,
            app: [0; 32],
            proto: 0,
            mode: UserSockMode::Unbound,
            smol_handle: None,
            pool_idx: 0,
            local_port: 0,
            remote_addr: [0; 4],
            remote_port: 0,
            tcp_state: TTOS_TCP_CLOSED,
            saw_established: false,
            saw_close_wait: false,
            pending_smol: None,
            pending_pool: 0,
            pending_peer_addr: [0; 4],
            pending_peer_port: 0,
            pending_tcp_state: TTOS_TCP_CLOSED,
            udp_has_default_peer: false,
            recent_peers: [RecentPeer::empty(); UDP_RECENT_PEERS_MAX],
            rx_bytes: 0,
            tx_bytes: 0,
        }
    }

    fn record_recent_peer(&mut self, addr: [u8; 4], port: u16, now_ms: u64) {
        // Update if already present
        for rp in self.recent_peers.iter_mut() {
            if rp.valid && rp.addr == addr && rp.port == port {
                rp.last_ms = now_ms;
                return;
            }
        }
        // Find free or oldest slot
        let mut target = 0usize;
        let mut oldest = u64::MAX;
        let mut i = 0;
        while i < UDP_RECENT_PEERS_MAX {
            if !self.recent_peers[i].valid {
                target = i;
                break;
            }
            if self.recent_peers[i].last_ms < oldest {
                oldest = self.recent_peers[i].last_ms;
                target = i;
            }
            i += 1;
        }
        self.recent_peers[target] = RecentPeer {
            valid: true,
            addr,
            port,
            last_ms: now_ms,
        };
    }

    fn is_known_udp_peer(&self, addr: [u8; 4], port: u16, now_ms: u64) -> bool {
        if self.udp_has_default_peer && self.remote_addr == addr && self.remote_port == port {
            return true;
        }
        for rp in self.recent_peers.iter() {
            if rp.valid
                && rp.addr == addr
                && rp.port == port
                && now_ms.saturating_sub(rp.last_ms) <= UDP_RECENT_TTL_MS
            {
                return true;
            }
        }
        false
    }
}

#[derive(Clone, Copy)]
struct ClosingSlot {
    in_use: bool,
    conn_id: u32,
    smol_handle: Option<SocketHandle>,
    pool_idx: usize,
    local_port: u16,
    remote_addr: [u8; 4],
    remote_port: u16,
    tcp_state: u8,
    closed_at_ms: u64,
    rx_bytes: u64,
    tx_bytes: u64,
}

impl ClosingSlot {
    const fn empty() -> Self {
        Self {
            in_use: false,
            conn_id: 0,
            smol_handle: None,
            pool_idx: 0,
            local_port: 0,
            remote_addr: [0; 4],
            remote_port: 0,
            tcp_state: TTOS_TCP_CLOSED,
            closed_at_ms: 0,
            rx_bytes: 0,
            tx_bytes: 0,
        }
    }
}

#[derive(Clone, Copy)]
struct PingEntry {
    in_use: bool,
    owner: u32,
    addr: [u8; 4],
    seq: u16,
    sent_ms: u64,
    done: bool,
    rtt_ms: i32,
}

impl PingEntry {
    const fn empty() -> Self {
        Self {
            in_use: false,
            owner: 0,
            addr: [0; 4],
            seq: 0,
            sent_ms: 0,
            done: false,
            rtt_ms: 0,
        }
    }
}

#[derive(Clone, Copy)]
struct DnsOwnerEntry {
    in_use: bool,
    owner: u32,
    qh: Option<dns::QueryHandle>,
}

impl DnsOwnerEntry {
    const fn empty() -> Self {
        Self {
            in_use: false,
            owner: 0,
            qh: None,
        }
    }
}

#[derive(Clone, Copy, PartialEq, Eq)]
enum ScanProbePhase {
    Idle,
    TcpConnecting,
    TcpBanner,
    PingWaiting,
}

#[derive(Clone, Copy)]
struct ScanProbe {
    phase: ScanProbePhase,
    conn_id: u32,
    target_addr: [u8; 4],
    target_port: u16,
    local_port: u16,
    smol_handle: Option<SocketHandle>,
    pool_idx: usize,
    tcp_state: u8,
    ping_seq: u16,
    start_ms: u64,
    connected_ms: u64,
    rtt_ms: u32,
}

impl ScanProbe {
    const fn empty() -> Self {
        Self {
            phase: ScanProbePhase::Idle,
            conn_id: 0,
            target_addr: [0; 4],
            target_port: 0,
            local_port: 0,
            smol_handle: None,
            pool_idx: 0,
            tcp_state: TTOS_TCP_CLOSED,
            ping_seq: 0,
            start_ms: 0,
            connected_ms: 0,
            rtt_ms: 0,
        }
    }
}

struct ScannerState {
    owner: u32,
    running: bool,
    req: TtnetScanReq,
    probes_total: u32,
    probes_done: u32,
    open_count: u32,

    // Cursor for generating next probe
    cur_host_idx: u16,
    cur_range_idx: u8,
    cur_port: u16,
    finished_dispatch: bool,

    next_ping_seq: u16,
    probes: [ScanProbe; MAX_SCAN_PARALLEL],

    results: [TtnetScanResult; TTNET_SCAN_RESULTS_MAX],
    results_len: usize,
}

impl ScannerState {
    const fn new() -> Self {
        Self {
            owner: 0,
            running: false,
            req: TtnetScanReq {
                first_addr: [0; 4],
                host_count: 0,
                mode: 0,
                parallel: 0,
                timeout_ms: 0,
                range_count: 0,
                grab_banner: 0,
                port_lo: [0; 8],
                port_hi: [0; 8],
            },
            probes_total: 0,
            probes_done: 0,
            open_count: 0,
            cur_host_idx: 0,
            cur_range_idx: 0,
            cur_port: 0,
            finished_dispatch: true,
            next_ping_seq: 1,
            probes: [ScanProbe::empty(); MAX_SCAN_PARALLEL],
            results: [TtnetScanResult {
                addr: [0; 4],
                port: 0,
                state: 0,
                banner_len: 0,
                rtt_ms: 0,
                banner: [0; 64],
            }; TTNET_SCAN_RESULTS_MAX],
            results_len: 0,
        }
    }

    fn clear_results(&mut self) {
        let mut i = 0usize;
        while i < TTNET_SCAN_RESULTS_MAX {
            unsafe {
                zero_raw(
                    (&mut self.results[i]) as *mut TtnetScanResult as *mut u8,
                    core::mem::size_of::<TtnetScanResult>(),
                );
            }
            i += 1;
        }
        unsafe {
            zero_raw(
                (&mut self.req) as *mut TtnetScanReq as *mut u8,
                core::mem::size_of::<TtnetScanReq>(),
            );
        }
        self.results_len = 0;
        self.probes_total = 0;
        self.probes_done = 0;
        self.open_count = 0;
        self.cur_host_idx = 0;
        self.cur_range_idx = 0;
        self.cur_port = 0;
        self.finished_dispatch = true;
    }

    fn next_target(&mut self) -> Option<([u8; 4], u16)> {
        if self.finished_dispatch {
            return None;
        }
        let base_ip = u32::from_be_bytes(self.req.first_addr);
        let addr = (base_ip + self.cur_host_idx as u32).to_be_bytes();

        if self.req.mode == TTNET_SCAN_PING {
            self.cur_host_idx += 1;
            if self.cur_host_idx >= self.req.host_count {
                self.finished_dispatch = true;
            }
            return Some((addr, 0));
        }

        // TCP mode: iterate ranges and ports for each host
        let port = self.cur_port;
        let r = self.cur_range_idx as usize;
        if self.cur_port < self.req.port_hi[r] {
            self.cur_port += 1;
        } else {
            self.cur_range_idx += 1;
            if self.cur_range_idx < self.req.range_count {
                self.cur_port = self.req.port_lo[self.cur_range_idx as usize];
            } else {
                self.cur_range_idx = 0;
                self.cur_port = self.req.port_lo[0];
                self.cur_host_idx += 1;
                if self.cur_host_idx >= self.req.host_count {
                    self.finished_dispatch = true;
                }
            }
        }
        Some((addr, port))
    }

    fn record_hit(&mut self, addr: [u8; 4], port: u16, state: u8, rtt_ms: u32, banner: &[u8]) {
        self.open_count = self.open_count.saturating_add(1);
        if self.results_len < TTNET_SCAN_RESULTS_MAX {
            let blen = banner.len().min(64);
            let mut b = [0u8; 64];
            b[..blen].copy_from_slice(&banner[..blen]);
            self.results[self.results_len] = TtnetScanResult {
                addr,
                port,
                state,
                banner_len: blen as u8,
                rtt_ms,
                banner: b,
            };
            self.results_len += 1;
        }
    }

    fn active_probe_count(&self) -> usize {
        let mut n = 0;
        for p in self.probes.iter() {
            if p.phase != ScanProbePhase::Idle {
                n += 1;
            }
        }
        n
    }
}

// =========================================================================
// Core Network State (disjoint from smoltcp Interface & SocketSet)
// =========================================================================

struct NetCore {
    nic_present: bool,
    nic_name: [u8; 16],
    mac: [u8; 6],
    killswitch: bool,

    configured: bool,
    dhcp_state: u8,
    ipcfg_source: u8,
    saved_ipcfg: Option<TtnetIpcfg>,
    ip: [u8; 4],
    prefix_len: u8,
    gateway: [u8; 4],
    dns: [u8; 4],

    dhcp_handle: Option<SocketHandle>,
    dns_handle: Option<SocketHandle>,
    ping_icmp_handle: Option<SocketHandle>,
    scan_icmp_handle: Option<SocketHandle>,

    next_handle: i32,
    next_kern_conn_id: u32,

    users: [UserSlot; TTOS_NET_SOCK_MAX],
    closing: [ClosingSlot; MAX_CLOSING_SLOTS],
    pings: [PingEntry; MAX_PING_OWNERS],
    ping_seq: u16,
    dns_owners: [DnsOwnerEntry; MAX_DNS_OWNERS],
    scanner: ScannerState,

    fw: Firewall,
    capture: CaptureRing,

    rx_packets: u64,
    tx_packets: u64,
    rx_bytes: u64,
    tx_bytes: u64,
    rx_window_bytes: u64,
    tx_window_bytes: u64,
    rate_window_start_ms: u64,
    rx_rate: u32,
    tx_rate: u32,
}

impl NetCore {
    const fn new() -> Self {
        Self {
            nic_present: false,
            nic_name: [0; 16],
            mac: [0; 6],
            killswitch: false,
            configured: false,
            dhcp_state: TTOS_NET_DHCP_OFF,
            ipcfg_source: TTNET_IPCFG_SRC_USER,
            saved_ipcfg: None,
            ip: [0; 4],
            prefix_len: 0,
            gateway: [0; 4],
            dns: [0; 4],
            dhcp_handle: None,
            dns_handle: None,
            ping_icmp_handle: None,
            scan_icmp_handle: None,
            next_handle: 1,
            next_kern_conn_id: 0x8000_0001,
            users: [UserSlot::empty(); TTOS_NET_SOCK_MAX],
            closing: [ClosingSlot::empty(); MAX_CLOSING_SLOTS],
            pings: [PingEntry::empty(); MAX_PING_OWNERS],
            ping_seq: 1,
            dns_owners: [DnsOwnerEntry::empty(); MAX_DNS_OWNERS],
            scanner: ScannerState::new(),
            fw: Firewall::new(),
            capture: CaptureRing::new(),
            rx_packets: 0,
            tx_packets: 0,
            rx_bytes: 0,
            tx_bytes: 0,
            rx_window_bytes: 0,
            tx_window_bytes: 0,
            rate_window_start_ms: 0,
            rx_rate: 0,
            tx_rate: 0,
        }
    }

    fn alloc_handle(&mut self) -> i32 {
        let h = self.next_handle;
        self.next_handle = if h == i32::MAX { 1 } else { h + 1 };
        h
    }

    fn alloc_kern_conn_id(&mut self) -> u32 {
        let id = self.next_kern_conn_id;
        self.next_kern_conn_id = self.next_kern_conn_id.wrapping_add(1);
        if self.next_kern_conn_id < 0x8000_0001 {
            self.next_kern_conn_id = 0x8000_0001;
        }
        id
    }

    fn find_user_slot(&self, pid: u32, h: i32) -> Option<usize> {
        if h <= 0 {
            return None;
        }
        let mut i = 0;
        while i < TTOS_NET_SOCK_MAX {
            if self.users[i].in_use && self.users[i].handle == h && self.users[i].pid == pid {
                return Some(i);
            }
            i += 1;
        }
        None
    }

    fn count_proc_sockets(&self, pid: u32) -> usize {
        let mut n = 0;
        for u in self.users.iter() {
            if u.in_use && u.pid == pid {
                n += 1;
            }
        }
        n
    }

    fn find_free_user_slot(&self) -> Option<usize> {
        let mut i = 0;
        while i < TTOS_NET_SOCK_MAX {
            if !self.users[i].in_use {
                return Some(i);
            }
            i += 1;
        }
        None
    }

    fn is_port_in_use(&self, proto: u8, port: u16) -> bool {
        if port == 0 {
            return false;
        }
        if proto == TTOS_NET_UDP as u8
            && port == DHCP_CLIENT_PORT
            && self.nic_present
            && self.dhcp_handle.is_some()
        {
            return true;
        }
        for u in self.users.iter() {
            if u.in_use && u.proto == proto && u.local_port == port {
                return true;
            }
        }
        if proto == TTOS_NET_TCP as u8 {
            for c in self.closing.iter() {
                if c.in_use && c.local_port == port {
                    return true;
                }
            }
            for p in self.scanner.probes.iter() {
                if matches!(p.phase, ScanProbePhase::TcpConnecting | ScanProbePhase::TcpBanner)
                    && p.local_port == port
                {
                    return true;
                }
            }
        }
        false
    }

    fn pick_ephemeral_port(&self, proto: u8) -> Option<u16> {
        let range = (65535u32 - TTOS_NET_EPHEMERAL_LO as u32) + 1; // 16384
        let start_off = (crypto::random_u64() % range as u64) as u32;
        let mut step = 0u32;
        while step < range {
            let port = TTOS_NET_EPHEMERAL_LO + ((start_off + step) % range) as u16;
            if !self.is_port_in_use(proto, port) {
                return Some(port);
            }
            step += 1;
        }
        None
    }

    fn update_rates(&mut self, now_ms: u64) {
        let dt = now_ms.saturating_sub(self.rate_window_start_ms);
        if dt >= 1000 {
            self.rx_rate = ((self.rx_window_bytes.saturating_mul(1000)) / dt).min(u32::MAX as u64) as u32;
            self.tx_rate = ((self.tx_window_bytes.saturating_mul(1000)) / dt).min(u32::MAX as u64) as u32;
            self.rx_window_bytes = 0;
            self.tx_window_bytes = 0;
            self.rate_window_start_ms = now_ms;
        }
    }

    fn net_ready(&self) -> bool {
        self.nic_present && !self.killswitch && self.configured && unsafe { c_net_link_up() }
    }

    fn check_route(&self, dst: [u8; 4]) -> bool {
        if ipv4_in_subnet(dst, self.ip, self.prefix_len) {
            return true;
        }
        self.gateway != [0, 0, 0, 0]
    }

    fn has_active_dns_query(&self) -> bool {
        for d in self.dns_owners.iter() {
            if d.in_use {
                return true;
            }
        }
        false
    }

    fn filter_inbound_frame(&mut self, frame: &[u8], parsed: &ParsedFrame, now_ms: u64) -> bool {
        // Snapshot socket lookup borrows &self cleanly via SocketView
        let view = SocketView {
            nic_present: self.nic_present,
            dhcp_active: self.dhcp_handle.is_some(),
            dns_server: self.dns,
            dns_active: self.has_active_dns_query(),
            users: &self.users,
            closing: &self.closing,
            scan_probes: &self.scanner.probes,
        };
        let (decision, log_req) = self.fw.check_inbound(parsed, self.killswitch, now_ms, &view);
        if let Some(req) = log_req {
            emit_fw_log(&req);
        }
        match decision {
            InboundDecision::Allow => {
                self.capture.record(frame, parsed, TTNET_DIR_IN, 0, now_ms);
                self.rx_packets = self.rx_packets.wrapping_add(1);
                self.rx_bytes = self.rx_bytes.wrapping_add(frame.len() as u64);
                self.rx_window_bytes = self.rx_window_bytes.wrapping_add(frame.len() as u64);
                true
            }
            InboundDecision::Drop { .. } => {
                self.capture.record(frame, parsed, TTNET_DIR_IN, 1, now_ms);
                false
            }
        }
    }
}

struct SocketView<'a> {
    nic_present: bool,
    dhcp_active: bool,
    dns_server: [u8; 4],
    dns_active: bool,
    users: &'a [UserSlot; TTOS_NET_SOCK_MAX],
    closing: &'a [ClosingSlot; MAX_CLOSING_SLOTS],
    scan_probes: &'a [ScanProbe; MAX_SCAN_PARALLEL],
}

impl<'a> SocketLookup for SocketView<'a> {
    fn tcp_matches_established_flow(
        &self,
        src_ip: [u8; 4],
        src_port: u16,
        _dst_ip: [u8; 4],
        dst_port: u16,
    ) -> bool {
        for u in self.users.iter() {
            if !u.in_use || u.proto != TTOS_NET_TCP as u8 {
                continue;
            }
            // Active connecting/connected/syn_received flow (state != Listen and != Closed)
            if u.local_port == dst_port
                && u.tcp_state != TTOS_TCP_LISTEN
                && u.tcp_state != TTOS_TCP_CLOSED
                && u.remote_addr == src_ip
                && u.remote_port == src_port
            {
                return true;
            }
            // Pending accepted connection on a listener
            if u.pending_smol.is_some()
                && u.local_port == dst_port
                && u.pending_tcp_state != TTOS_TCP_CLOSED
                && u.pending_peer_addr == src_ip
                && u.pending_peer_port == src_port
            {
                return true;
            }
        }
        for c in self.closing.iter() {
            if c.in_use
                && c.tcp_state != TTOS_TCP_CLOSED
                && c.local_port == dst_port
                && c.remote_addr == src_ip
                && c.remote_port == src_port
            {
                return true;
            }
        }
        for p in self.scan_probes.iter() {
            if matches!(p.phase, ScanProbePhase::TcpConnecting | ScanProbePhase::TcpBanner)
                && p.local_port == dst_port
                && p.target_addr == src_ip
                && p.target_port == src_port
            {
                return true;
            }
        }
        false
    }

    fn tcp_listener_accepting(&self, local_port: u16) -> Option<SockOwnerInfo> {
        for u in self.users.iter() {
            if u.in_use
                && u.proto == TTOS_NET_TCP as u8
                && u.mode == UserSockMode::Listening
                && u.local_port == local_port
                && u.pending_smol.is_none()
                && u.tcp_state == TTOS_TCP_LISTEN
            {
                return Some(SockOwnerInfo {
                    pid: u.pid,
                    app: u.app,
                });
            }
        }
        None
    }

    fn udp_is_kernel_socket(&self, src_ip: [u8; 4], src_port: u16, dst_port: u16) -> bool {
        if !self.nic_present {
            return false;
        }
        // DHCPv4 client listens on port 68 only while DHCP is active
        if self.dhcp_active && dst_port == DHCP_CLIENT_PORT {
            return true;
        }
        // Pending DNS reply from configured DNS server port 53 to an unbound user port
        if self.dns_active
            && self.dns_server != [0, 0, 0, 0]
            && src_ip == self.dns_server
            && src_port == DNS_SERVER_PORT
        {
            // Ensure no user UDP socket owns dst_port
            for u in self.users.iter() {
                if u.in_use && u.proto == TTOS_NET_UDP as u8 && u.local_port == dst_port {
                    return false;
                }
            }
            return true;
        }
        false
    }

    fn udp_user_socket_info(
        &self,
        local_port: u16,
        src_ip: [u8; 4],
        src_port: u16,
        now_ms: u64,
    ) -> Option<(SockOwnerInfo, bool)> {
        for u in self.users.iter() {
            if u.in_use && u.proto == TTOS_NET_UDP as u8 && u.local_port == local_port {
                let known = u.is_known_udp_peer(src_ip, src_port, now_ms);
                return Some((
                    SockOwnerInfo {
                        pid: u.pid,
                        app: u.app,
                    },
                    known,
                ));
            }
        }
        None
    }
}

// =========================================================================
// smoltcp phy::Device Implementation (static 1536 B RX/TX buffers, E11 budgets)
// =========================================================================

struct PollDevice<'a> {
    core: &'a mut NetCore,
    rx_buf: &'a mut [u8; FRAME_BUF_SIZE],
    tx_buf: &'a mut [u8; FRAME_BUF_SIZE],
    rx_budget: usize,
    tx_budget: usize,
}

struct NicRxToken<'a> {
    frame: &'a [u8],
}

impl<'a> RxToken for NicRxToken<'a> {
    fn consume<R, F>(self, f: F) -> R
    where
        F: FnOnce(&[u8]) -> R,
    {
        f(self.frame)
    }
}

struct NicTxToken<'a> {
    core: &'a mut NetCore,
    tx_buf: &'a mut [u8; FRAME_BUF_SIZE],
    tx_budget: &'a mut usize,
    now_ms: u64,
}

impl<'a> TxToken for NicTxToken<'a> {
    fn consume<R, F>(self, len: usize, f: F) -> R
    where
        F: FnOnce(&mut [u8]) -> R,
    {
        let capped = len.min(FRAME_BUF_SIZE);
        let res = f(&mut self.tx_buf[..capped]);
        let frame = &self.tx_buf[..capped];
        let parsed = parse_ethernet(frame);

        if self.core.killswitch {
            self.core.fw.out_blocked = self.core.fw.out_blocked.wrapping_add(1);
            self.core.fw.last_block_ms = self.now_ms;
            self.core
                .capture
                .record(frame, &parsed, TTNET_DIR_OUT, 1, self.now_ms);
            return res;
        }

        self.core
            .capture
            .record(frame, &parsed, TTNET_DIR_OUT, 0, self.now_ms);

        if capped >= 14 && capped <= ETHERNET_MTU {
            let rc = unsafe { c_net_tx(frame.as_ptr(), capped) };
            if rc == 0 {
                self.core.tx_packets = self.core.tx_packets.wrapping_add(1);
                self.core.tx_bytes = self.core.tx_bytes.wrapping_add(capped as u64);
                self.core.tx_window_bytes = self.core.tx_window_bytes.wrapping_add(capped as u64);
                if *self.tx_budget > 0 {
                    *self.tx_budget -= 1;
                }
            }
        }
        res
    }
}

impl<'d> Device for PollDevice<'d> {
    type RxToken<'a> = NicRxToken<'a> where Self: 'a;
    type TxToken<'a> = NicTxToken<'a> where Self: 'a;

    fn receive(&mut self, timestamp: Instant) -> Option<(Self::RxToken<'_>, Self::TxToken<'_>)> {
        let now_ms = timestamp.total_millis() as u64;
        while self.rx_budget > 0 {
            self.rx_budget -= 1;
            let rc = unsafe { c_net_rx(self.rx_buf.as_mut_ptr(), FRAME_BUF_SIZE) };
            if rc <= 0 {
                return None;
            }
            let len = (rc as usize).min(FRAME_BUF_SIZE);
            let parsed = parse_ethernet(&self.rx_buf[..len]);
            if self.core.filter_inbound_frame(&self.rx_buf[..len], &parsed, now_ms) {
                return Some((
                    NicRxToken {
                        frame: &self.rx_buf[..len],
                    },
                    NicTxToken {
                        core: self.core,
                        tx_buf: self.tx_buf,
                        tx_budget: &mut self.tx_budget,
                        now_ms,
                    },
                ));
            }
            // Dropped frame: never passed to smoltcp, keep draining up to rx_budget
        }
        None
    }

    fn transmit(&mut self, timestamp: Instant) -> Option<Self::TxToken<'_>> {
        if self.tx_budget == 0 {
            return None;
        }
        let now_ms = timestamp.total_millis() as u64;
        Some(NicTxToken {
            core: self.core,
            tx_buf: self.tx_buf,
            tx_budget: &mut self.tx_budget,
            now_ms,
        })
    }

    fn capabilities(&self) -> DeviceCapabilities {
        let mut caps = DeviceCapabilities::default();
        caps.medium = Medium::Ethernet;
        caps.max_transmission_unit = ETHERNET_MTU;
        caps.max_burst_size = Some(1);
        caps
    }
}

// =========================================================================
// Top-Level NetState Singleton
// =========================================================================

struct NetState {
    iface: Option<Interface>,
    sockets: Option<SocketSet<'static>>,
    rx_buf: [u8; FRAME_BUF_SIZE],
    tx_buf: [u8; FRAME_BUF_SIZE],
    core: NetCore,
}

impl NetState {
    const fn new() -> Self {
        Self {
            iface: None,
            sockets: None,
            rx_buf: [0; FRAME_BUF_SIZE],
            tx_buf: [0; FRAME_BUF_SIZE],
            core: NetCore::new(),
        }
    }

    fn poll_egress_now(&mut self) {
        if !self.core.nic_present || self.core.killswitch {
            return;
        }
        let (Some(iface), Some(sockets)) = (self.iface.as_mut(), self.sockets.as_mut()) else {
            return;
        };
        let now = Instant::from_millis(klog::uptime_ms() as i64);
        let mut dev = PollDevice {
            core: &mut self.core,
            rx_buf: &mut self.rx_buf,
            tx_buf: &mut self.tx_buf,
            rx_budget: 0,
            tx_budget: MAX_TX_PER_POLL,
        };
        let _ = iface.poll_egress(now, &mut dev, sockets);
    }

    /// Synchronizes cached TCP state & 4-tuples from smoltcp into `self.core` so the
    /// firewall always sees up-to-date flow state (including SynReceived, Established, CloseWait).
    fn sync_tcp_states(&mut self, now_ms: u64) {
        let Some(sockets) = self.sockets.as_mut() else {
            return;
        };

        // 1. User slots
        let mut i = 0;
        while i < TTOS_NET_SOCK_MAX {
            if self.core.users[i].in_use && self.core.users[i].proto == TTOS_NET_TCP as u8 {
                if let Some(sh) = self.core.users[i].smol_handle {
                    let sock = sockets.get_mut::<tcp::Socket>(sh);
                    let st = sock.state();
                    self.core.users[i].tcp_state = map_tcp_state(st);
                    if let Some(ep) = sock.remote_endpoint() {
                        let IpAddress::Ipv4(v4) = ep.addr;
                        self.core.users[i].remote_addr = v4.octets();
                        self.core.users[i].remote_port = ep.port;
                    }
                    if matches!(st, tcp::State::Established) {
                        self.core.users[i].saw_established = true;
                    }
                    if matches!(
                        st,
                        tcp::State::CloseWait
                            | tcp::State::Closing
                            | tcp::State::LastAck
                            | tcp::State::TimeWait
                    ) {
                        self.core.users[i].saw_close_wait = true;
                    }

                    // Listen -> Established promotion (spec §8.5)
                    if self.core.users[i].mode == UserSockMode::Listening
                        && self.core.users[i].pending_smol.is_none()
                        && matches!(st, tcp::State::Established | tcp::State::CloseWait)
                    {
                        let peer_addr = self.core.users[i].remote_addr;
                        let peer_port = self.core.users[i].remote_port;
                        let local_port = self.core.users[i].local_port;
                        let old_sh = sh;
                        let old_pool = self.core.users[i].pool_idx;

                        self.core.users[i].pending_smol = Some(old_sh);
                        self.core.users[i].pending_pool = old_pool;
                        self.core.users[i].pending_peer_addr = peer_addr;
                        self.core.users[i].pending_peer_port = peer_port;
                        self.core.users[i].pending_tcp_state = map_tcp_state(st);

                        // Immediately allocate a fresh Listen socket on the same port from reserve
                        if let Some((new_pool, mut new_sock)) = unsafe { buffers::alloc_user_tcp() }
                        {
                            if new_sock.listen(local_port).is_ok() {
                                let new_sh = sockets.add(new_sock);
                                self.core.users[i].smol_handle = Some(new_sh);
                                self.core.users[i].pool_idx = new_pool;
                                self.core.users[i].tcp_state = TTOS_TCP_LISTEN;
                                self.core.users[i].remote_addr = [0; 4];
                                self.core.users[i].remote_port = 0;
                            } else {
                                drop(new_sock);
                                unsafe { buffers::free_user_tcp(new_pool) };
                                self.core.users[i].smol_handle = None;
                                self.core.users[i].tcp_state = TTOS_TCP_CLOSED;
                            }
                        } else {
                            self.core.users[i].smol_handle = None;
                            self.core.users[i].tcp_state = TTOS_TCP_CLOSED;
                        }
                    }
                }
                if let Some(psh) = self.core.users[i].pending_smol {
                    let psock = sockets.get_mut::<tcp::Socket>(psh);
                    self.core.users[i].pending_tcp_state = map_tcp_state(psock.state());
                }
            }
            i += 1;
        }

        // 2. Closing TCP slots (reclaim on Closed, TimeWait, or >= 5000 ms timeout)
        let mut c = 0;
        while c < MAX_CLOSING_SLOTS {
            if self.core.closing[c].in_use {
                if let Some(sh) = self.core.closing[c].smol_handle {
                    let st = sockets.get_mut::<tcp::Socket>(sh).state();
                    self.core.closing[c].tcp_state = map_tcp_state(st);
                    let timed_out =
                        now_ms.saturating_sub(self.core.closing[c].closed_at_ms) >= CLOSE_TIMEOUT_MS;
                    if matches!(st, tcp::State::Closed | tcp::State::TimeWait) || timed_out {
                        if timed_out && st != tcp::State::Closed {
                            sockets.get_mut::<tcp::Socket>(sh).abort();
                        }
                        let _ = sockets.remove(sh);
                        let pidx = self.core.closing[c].pool_idx;
                        unsafe { buffers::free_user_tcp(pidx) };
                        self.core.closing[c] = ClosingSlot::empty();
                    }
                } else {
                    self.core.closing[c] = ClosingSlot::empty();
                }
            }
            c += 1;
        }
    }

    fn poll_dhcp(&mut self) {
        let (Some(iface), Some(sockets)) = (self.iface.as_mut(), self.sockets.as_mut()) else {
            return;
        };
        let Some(dhcp_h) = self.core.dhcp_handle else {
            return;
        };

        let event = sockets.get_mut::<dhcpv4::Socket>(dhcp_h).poll();
        match event {
            Some(dhcpv4::Event::Configured(config)) => {
                let ip = config.address.address().octets();
                let prefix = config.address.prefix_len();
                let gw = config.router.map(|r| r.octets()).unwrap_or([0, 0, 0, 0]);
                let dns_ip = config
                    .dns_servers
                    .first()
                    .map(|d| d.octets())
                    .unwrap_or([0, 0, 0, 0]);

                let changed = !self.core.configured
                    || self.core.ip != ip
                    || self.core.prefix_len != prefix
                    || self.core.gateway != gw
                    || self.core.dns != dns_ip;

                iface.update_ip_addrs(|addrs| {
                    addrs.clear();
                    let _ = addrs.push(IpCidr::Ipv4(Ipv4Cidr::new(Ipv4Address::from(ip), prefix)));
                });

                if let Some(router) = config.router {
                    let _ = iface.routes_mut().add_default_ipv4_route(router);
                } else {
                    iface.routes_mut().remove_default_ipv4_route();
                }

                if let Some(dns_h) = self.core.dns_handle {
                    let dns_sock = sockets.get_mut::<dns::Socket>(dns_h);
                    if dns_ip != [0, 0, 0, 0] {
                        let srv = [IpAddress::Ipv4(Ipv4Address::from(dns_ip))];
                        dns_sock.update_servers(&srv);
                    } else {
                        dns_sock.update_servers(&[]);
                    }
                }

                self.core.ip = ip;
                self.core.prefix_len = prefix;
                self.core.gateway = gw;
                self.core.dns = dns_ip;
                self.core.configured = true;
                self.core.dhcp_state = TTOS_NET_DHCP_BOUND;

                if changed {
                    let mut lb = LogBuf::new();
                    lb.push_str("TTOS_NET_DHCP ip=");
                    lb.push_ipv4(ip);
                    lb.push_str("/");
                    lb.push_u32(prefix as u32);
                    lb.push_str(" gw=");
                    lb.push_ipv4(gw);
                    lb.push_str(" dns=");
                    lb.push_ipv4(dns_ip);
                    klog::log_bytes(lb.as_bytes());
                }
            }
            Some(dhcpv4::Event::Deconfigured) => {
                iface.update_ip_addrs(|addrs| addrs.clear());
                iface.routes_mut().remove_default_ipv4_route();
                if let Some(dns_h) = self.core.dns_handle {
                    sockets.get_mut::<dns::Socket>(dns_h).update_servers(&[]);
                }
                let was_cfg = self.core.configured;
                self.core.configured = false;
                self.core.dhcp_state = TTOS_NET_DHCP_RUNNING;
                self.core.ip = [0; 4];
                self.core.prefix_len = 0;
                self.core.gateway = [0; 4];
                self.core.dns = [0; 4];
                if was_cfg {
                    klog::log_str("TTOS_NET_DHCP state=lost");
                }
            }
            None => {}
        }
    }

    fn poll_icmp_replies(&mut self, now_ms: u64) {
        let Some(sockets) = self.sockets.as_mut() else {
            return;
        };

        // 1. User/App Ping socket (Ident 0x5454)
        if let Some(ph) = self.core.ping_icmp_handle {
            let sock = sockets.get_mut::<icmp::Socket>(ph);
            while let Ok((payload, src)) = sock.recv() {
                let IpAddress::Ipv4(src_v4) = src;
                if let Ok(pkt) = Icmpv4Packet::new_checked(payload) {
                    if let Ok(Icmpv4Repr::EchoReply { ident, seq_no, .. }) =
                        Icmpv4Repr::parse(&pkt, &ChecksumCapabilities::ignored())
                    {
                        if ident == ICMP_IDENT_PING {
                            for p in self.core.pings.iter_mut() {
                                if p.in_use && !p.done && p.addr == src_v4.octets() && p.seq == seq_no {
                                    p.done = true;
                                    p.rtt_ms = now_ms.saturating_sub(p.sent_ms).min(i32::MAX as u64) as i32;
                                }
                            }
                        }
                    }
                }
            }
        }

        // 2. Scanner Ping socket (Ident 0x5455)
        if let Some(sh) = self.core.scan_icmp_handle {
            let sock = sockets.get_mut::<icmp::Socket>(sh);
            while let Ok((payload, src)) = sock.recv() {
                let IpAddress::Ipv4(src_v4) = src;
                if let Ok(pkt) = Icmpv4Packet::new_checked(payload) {
                    if let Ok(Icmpv4Repr::EchoReply { ident, seq_no, .. }) =
                        Icmpv4Repr::parse(&pkt, &ChecksumCapabilities::ignored())
                    {
                        if ident == ICMP_IDENT_SCAN && self.core.scanner.running {
                            let mut idx = 0;
                            while idx < MAX_SCAN_PARALLEL {
                                if self.core.scanner.probes[idx].phase == ScanProbePhase::PingWaiting
                                    && self.core.scanner.probes[idx].target_addr == src_v4.octets()
                                    && self.core.scanner.probes[idx].ping_seq == seq_no
                                {
                                    let rtt = now_ms
                                        .saturating_sub(self.core.scanner.probes[idx].start_ms)
                                        .min(u32::MAX as u64) as u32;
                                    self.core.scanner.record_hit(src_v4.octets(), 0, TTNET_PROBE_UP, rtt, &[]);
                                    self.core.scanner.probes[idx] = ScanProbe::empty();
                                    self.core.scanner.probes_done =
                                        self.core.scanner.probes_done.saturating_add(1);
                                    break;
                                }
                                idx += 1;
                            }
                        }
                    }
                }
            }
        }
    }

    fn poll_scanner(&mut self, now_ms: u64) {
        if !self.core.scanner.running {
            return;
        }
        if !self.core.net_ready() {
            self.stop_scanner();
            return;
        }
        let (Some(iface), Some(sockets)) = (self.iface.as_mut(), self.sockets.as_mut()) else {
            self.stop_scanner();
            return;
        };

        let timeout_ms = self.core.scanner.req.timeout_ms as u64;
        let grab_banner = self.core.scanner.req.grab_banner != 0;
        let banner_wait_ms = timeout_ms.min(500);

        // 1. Check progress of active probes
        let mut i = 0;
        while i < MAX_SCAN_PARALLEL {
            let phase = self.core.scanner.probes[i].phase;
            match phase {
                ScanProbePhase::Idle => {}
                ScanProbePhase::TcpConnecting => {
                    if let Some(sh) = self.core.scanner.probes[i].smol_handle {
                        let sock = sockets.get_mut::<tcp::Socket>(sh);
                        let st = sock.state();
                        self.core.scanner.probes[i].tcp_state = map_tcp_state(st);
                        if matches!(st, tcp::State::Established | tcp::State::CloseWait) {
                            let rtt = now_ms
                                .saturating_sub(self.core.scanner.probes[i].start_ms)
                                .min(u32::MAX as u64) as u32;
                            self.core.scanner.probes[i].rtt_ms = rtt;
                            self.core.scanner.probes[i].connected_ms = now_ms;
                            if grab_banner {
                                self.core.scanner.probes[i].phase = ScanProbePhase::TcpBanner;
                            } else {
                                let addr = self.core.scanner.probes[i].target_addr;
                                let port = self.core.scanner.probes[i].target_port;
                                sock.abort();
                                let _ = sockets.remove(sh);
                                let pidx = self.core.scanner.probes[i].pool_idx;
                                unsafe { buffers::free_scan_tcp(pidx) };
                                self.core.scanner.probes[i] = ScanProbe::empty();
                                self.core
                                    .scanner
                                    .record_hit(addr, port, TTNET_PROBE_OPEN, rtt, &[]);
                                self.core.scanner.probes_done =
                                    self.core.scanner.probes_done.saturating_add(1);
                            }
                        } else if st == tcp::State::Closed {
                            // RST -> CLOSED
                            let _ = sockets.remove(sh);
                            let pidx = self.core.scanner.probes[i].pool_idx;
                            unsafe { buffers::free_scan_tcp(pidx) };
                            self.core.scanner.probes[i] = ScanProbe::empty();
                            self.core.scanner.probes_done =
                                self.core.scanner.probes_done.saturating_add(1);
                        } else if now_ms.saturating_sub(self.core.scanner.probes[i].start_ms)
                            >= timeout_ms
                        {
                            // Timeout -> FILTERED
                            sock.abort();
                            let _ = sockets.remove(sh);
                            let pidx = self.core.scanner.probes[i].pool_idx;
                            unsafe { buffers::free_scan_tcp(pidx) };
                            self.core.scanner.probes[i] = ScanProbe::empty();
                            self.core.scanner.probes_done =
                                self.core.scanner.probes_done.saturating_add(1);
                        }
                    }
                }
                ScanProbePhase::TcpBanner => {
                    if let Some(sh) = self.core.scanner.probes[i].smol_handle {
                        let sock = sockets.get_mut::<tcp::Socket>(sh);
                        let st = sock.state();
                        self.core.scanner.probes[i].tcp_state = map_tcp_state(st);
                        let mut banner = [0u8; 64];
                        let mut blen = 0usize;
                        let mut finish = false;

                        if sock.can_recv() {
                            if let Ok(n) = sock.recv_slice(&mut banner) {
                                blen = n;
                            }
                            finish = true;
                        } else if !sock.may_recv()
                            || now_ms.saturating_sub(self.core.scanner.probes[i].connected_ms)
                                >= banner_wait_ms
                        {
                            finish = true;
                        }

                        if finish {
                            let addr = self.core.scanner.probes[i].target_addr;
                            let port = self.core.scanner.probes[i].target_port;
                            let rtt = self.core.scanner.probes[i].rtt_ms;
                            sock.abort();
                            let _ = sockets.remove(sh);
                            let pidx = self.core.scanner.probes[i].pool_idx;
                            unsafe { buffers::free_scan_tcp(pidx) };
                            self.core.scanner.probes[i] = ScanProbe::empty();
                            self.core.scanner.record_hit(
                                addr,
                                port,
                                TTNET_PROBE_OPEN,
                                rtt,
                                &banner[..blen],
                            );
                            self.core.scanner.probes_done =
                                self.core.scanner.probes_done.saturating_add(1);
                        }
                    }
                }
                ScanProbePhase::PingWaiting => {
                    if now_ms.saturating_sub(self.core.scanner.probes[i].start_ms) >= timeout_ms {
                        self.core.scanner.probes[i] = ScanProbe::empty();
                        self.core.scanner.probes_done =
                            self.core.scanner.probes_done.saturating_add(1);
                    }
                }
            }
            i += 1;
        }

        // 2. Launch new probes up to parallel (and <= 8 per poll per E11)
        let max_par = (self.core.scanner.req.parallel as usize).min(MAX_SCAN_PARALLEL);
        let mut launched = 0usize;
        while launched < MAX_SCAN_PARALLEL
            && self.core.scanner.active_probe_count() < max_par
            && !self.core.scanner.finished_dispatch
        {
            // Find an idle slot
            let mut slot_idx = None;
            let mut k = 0;
            while k < MAX_SCAN_PARALLEL {
                if self.core.scanner.probes[k].phase == ScanProbePhase::Idle {
                    slot_idx = Some(k);
                    break;
                }
                k += 1;
            }
            let Some(si) = slot_idx else {
                break;
            };
            let Some((target_addr, target_port)) = self.core.scanner.next_target() else {
                break;
            };

            if is_invalid_dest_ip(target_addr) || !self.core.check_route(target_addr) {
                self.core.scanner.probes_done = self.core.scanner.probes_done.saturating_add(1);
                launched += 1;
                continue;
            }

            if self.core.scanner.req.mode == TTNET_SCAN_TCP {
                let Some(local_port) = self.core.pick_ephemeral_port(TTOS_NET_TCP as u8) else {
                    break;
                };
                let Some((pidx, mut sock)) = (unsafe { buffers::alloc_scan_tcp() }) else {
                    break;
                };
                let remote = IpEndpoint::new(IpAddress::Ipv4(Ipv4Address::from(target_addr)), target_port);
                if sock.connect(iface.context(), remote, local_port).is_ok() {
                    let sh = sockets.add(sock);
                    let cid = self.core.alloc_kern_conn_id();
                    self.core.scanner.probes[si] = ScanProbe {
                        phase: ScanProbePhase::TcpConnecting,
                        conn_id: cid,
                        target_addr,
                        target_port,
                        local_port,
                        smol_handle: Some(sh),
                        pool_idx: pidx,
                        tcp_state: TTOS_TCP_SYN_SENT,
                        ping_seq: 0,
                        start_ms: now_ms,
                        connected_ms: 0,
                        rtt_ms: 0,
                    };
                } else {
                    drop(sock);
                    unsafe { buffers::free_scan_tcp(pidx) };
                    self.core.scanner.probes_done = self.core.scanner.probes_done.saturating_add(1);
                }
            } else {
                // PING scan probe
                let Some(icmp_h) = self.core.scan_icmp_handle else {
                    self.core.scanner.probes_done = self.core.scanner.probes_done.saturating_add(1);
                    break;
                };
                let seq = self.core.scanner.next_ping_seq;
                self.core.scanner.next_ping_seq = seq.wrapping_add(1);
                let payload_data = [0x54u8; 32];
                let repr = Icmpv4Repr::EchoRequest {
                    ident: ICMP_IDENT_SCAN,
                    seq_no: seq,
                    data: &payload_data,
                };
                let icmp_sock = sockets.get_mut::<icmp::Socket>(icmp_h);
                if let Ok(buf) = icmp_sock.send(
                    repr.buffer_len(),
                    IpAddress::Ipv4(Ipv4Address::from(target_addr)),
                ) {
                    let mut pkt = Icmpv4Packet::new_unchecked(buf);
                    repr.emit(&mut pkt, &ChecksumCapabilities::default());
                    self.core.scanner.probes[si] = ScanProbe {
                        phase: ScanProbePhase::PingWaiting,
                        conn_id: 0,
                        target_addr,
                        target_port: 0,
                        local_port: 0,
                        smol_handle: None,
                        pool_idx: 0,
                        tcp_state: 0,
                        ping_seq: seq,
                        start_ms: now_ms,
                        connected_ms: 0,
                        rtt_ms: 0,
                    };
                } else {
                    // ICMP TX buffer temporarily full, retry on next poll
                    break;
                }
            }
            launched += 1;
        }

        // 3. Check scan completion
        if self.core.scanner.finished_dispatch && self.core.scanner.active_probe_count() == 0 {
            self.core.scanner.running = false;
        }
    }

    fn stop_scanner(&mut self) {
        if let Some(sockets) = self.sockets.as_mut() {
            let mut i = 0;
            while i < MAX_SCAN_PARALLEL {
                if let Some(sh) = self.core.scanner.probes[i].smol_handle {
                    sockets.get_mut::<tcp::Socket>(sh).abort();
                    let _ = sockets.remove(sh);
                    let pidx = self.core.scanner.probes[i].pool_idx;
                    unsafe { buffers::free_scan_tcp(pidx) };
                }
                self.core.scanner.probes[i] = ScanProbe::empty();
                i += 1;
            }
        }
        self.core.scanner.running = false;
        self.core.scanner.finished_dispatch = true;
    }

    fn cancel_owner_ops(&mut self, owner: u32) {
        for p in self.core.pings.iter_mut() {
            if p.in_use && p.owner == owner {
                *p = PingEntry::empty();
            }
        }
        if let (Some(sockets), Some(dns_h)) = (self.sockets.as_mut(), self.core.dns_handle) {
            let dns_sock = sockets.get_mut::<dns::Socket>(dns_h);
            for d in self.core.dns_owners.iter_mut() {
                if d.in_use && d.owner == owner {
                    if let Some(qh) = d.qh {
                        dns_sock.cancel_query(qh);
                    }
                    *d = DnsOwnerEntry::empty();
                }
            }
        }
    }

    fn destroy_user_slot(&mut self, idx: usize, graceful_tcp: bool, now_ms: u64) {
        let Some(sockets) = self.sockets.as_mut() else {
            self.core.users[idx] = UserSlot::empty();
            return;
        };

        let slot = self.core.users[idx];
        self.core.users[idx] = UserSlot::empty();

        // Always abort any unaccepted pending TCP connection
        if let Some(psh) = slot.pending_smol {
            sockets.get_mut::<tcp::Socket>(psh).abort();
            let _ = sockets.remove(psh);
            unsafe { buffers::free_user_tcp(slot.pending_pool) };
        }

        if let Some(sh) = slot.smol_handle {
            if slot.proto == TTOS_NET_TCP as u8 {
                let st = sockets.get_mut::<tcp::Socket>(sh).state();
                if graceful_tcp
                    && !self.core.killswitch
                    && matches!(
                        st,
                        tcp::State::Established
                            | tcp::State::CloseWait
                            | tcp::State::SynSent
                            | tcp::State::SynReceived
                            | tcp::State::FinWait1
                            | tcp::State::FinWait2
                    )
                {
                    sockets.get_mut::<tcp::Socket>(sh).close();
                    // Move into a closing slot if one is free
                    let mut placed = false;
                    for cs in self.core.closing.iter_mut() {
                        if !cs.in_use {
                            *cs = ClosingSlot {
                                in_use: true,
                                conn_id: slot.handle as u32,
                                smol_handle: Some(sh),
                                pool_idx: slot.pool_idx,
                                local_port: slot.local_port,
                                remote_addr: slot.remote_addr,
                                remote_port: slot.remote_port,
                                tcp_state: map_tcp_state(sockets.get_mut::<tcp::Socket>(sh).state()),
                                closed_at_ms: now_ms,
                                rx_bytes: slot.rx_bytes,
                                tx_bytes: slot.tx_bytes,
                            };
                            placed = true;
                            break;
                        }
                    }
                    if !placed {
                        sockets.get_mut::<tcp::Socket>(sh).abort();
                        let _ = sockets.remove(sh);
                        unsafe { buffers::free_user_tcp(slot.pool_idx) };
                    }
                } else {
                    sockets.get_mut::<tcp::Socket>(sh).abort();
                    let _ = sockets.remove(sh);
                    unsafe { buffers::free_user_tcp(slot.pool_idx) };
                }
            } else {
                sockets.get_mut::<udp::Socket>(sh).close();
                let _ = sockets.remove(sh);
                unsafe { buffers::free_user_udp(slot.pool_idx) };
            }
        }
    }

    fn collect_conns(&self, out: Option<&mut [TtosNetConn]>) -> usize {
        let mut count = 0usize;
        let max = out.as_ref().map(|s| s.len()).unwrap_or(usize::MAX);
        let mut out_opt = out;

        let mut push = |entry: TtosNetConn| {
            if let Some(ref mut slice_out) = out_opt {
                if count < max {
                    slice_out[count] = entry;
                    count += 1;
                }
            } else {
                count += 1;
            }
        };

        // 1. User sockets (not CLOSED)
        for u in self.core.users.iter() {
            if !u.in_use {
                continue;
            }
            if u.proto == TTOS_NET_TCP as u8 {
                if u.tcp_state == TTOS_TCP_CLOSED {
                    continue;
                }
                push(TtosNetConn {
                    id: u.handle as u32,
                    pid: u.pid,
                    proto: TTOS_NET_TCP as u8,
                    state: u.tcp_state,
                    local_port: u.local_port,
                    remote_addr: u.remote_addr,
                    remote_port: u.remote_port,
                    _pad0: 0,
                    _pad1: 0,
                    rx_bytes: u.rx_bytes,
                    tx_bytes: u.tx_bytes,
                    app: u.app,
                });
            } else {
                // UDP: active if bound
                if u.local_port == 0 {
                    continue;
                }
                push(TtosNetConn {
                    id: u.handle as u32,
                    pid: u.pid,
                    proto: TTOS_NET_UDP as u8,
                    state: 0,
                    local_port: u.local_port,
                    remote_addr: if u.udp_has_default_peer {
                        u.remote_addr
                    } else {
                        [0; 4]
                    },
                    remote_port: if u.udp_has_default_peer {
                        u.remote_port
                    } else {
                        0
                    },
                    _pad0: 0,
                    _pad1: 0,
                    rx_bytes: u.rx_bytes,
                    tx_bytes: u.tx_bytes,
                    app: u.app,
                });
            }
        }

        // 2. Closing TCP sockets
        for c in self.core.closing.iter() {
            if c.in_use && c.tcp_state != TTOS_TCP_CLOSED {
                push(TtosNetConn {
                    id: c.conn_id,
                    pid: 0,
                    proto: TTOS_NET_TCP as u8,
                    state: c.tcp_state,
                    local_port: c.local_port,
                    remote_addr: c.remote_addr,
                    remote_port: c.remote_port,
                    _pad0: 0,
                    _pad1: 0,
                    rx_bytes: c.rx_bytes,
                    tx_bytes: c.tx_bytes,
                    app: copy_app_str(b"kernel"),
                });
            }
        }

        // 3. Active scanner TCP probes
        let (scan_pid, scan_app) = if self.core.scanner.owner != 0
            && self.core.scanner.owner < 0x8000_0000
        {
            let mut app = [0u8; 32];
            let _ = sandbox::app_name(self.core.scanner.owner, &mut app);
            (self.core.scanner.owner, app)
        } else {
            (0u32, copy_app_str(b"tt-sec"))
        };
        for p in self.core.scanner.probes.iter() {
            if matches!(p.phase, ScanProbePhase::TcpConnecting | ScanProbePhase::TcpBanner) {
                push(TtosNetConn {
                    id: p.conn_id,
                    pid: scan_pid,
                    proto: TTOS_NET_TCP as u8,
                    state: p.tcp_state,
                    local_port: p.local_port,
                    remote_addr: p.target_addr,
                    remote_port: p.target_port,
                    _pad0: 0,
                    _pad1: 0,
                    rx_bytes: 0,
                    tx_bytes: 0,
                    app: scan_app,
                });
            }
        }

        // 4. Kernel DHCP socket
        if self.core.nic_present && self.core.dhcp_handle.is_some() {
            push(TtosNetConn {
                id: 0x7FFF_0001,
                pid: 0,
                proto: TTOS_NET_UDP as u8,
                state: 0,
                local_port: DHCP_CLIENT_PORT,
                remote_addr: [0; 4],
                remote_port: 67,
                _pad0: 0,
                _pad1: 0,
                rx_bytes: 0,
                tx_bytes: 0,
                app: copy_app_str(b"kernel"),
            });
        }

        // 5. Kernel DNS socket (when DNS server configured)
        if self.core.nic_present && self.core.dns != [0, 0, 0, 0] {
            push(TtosNetConn {
                id: 0x7FFF_0002,
                pid: 0,
                proto: TTOS_NET_UDP as u8,
                state: 0,
                local_port: 0,
                remote_addr: self.core.dns,
                remote_port: DNS_SERVER_PORT,
                _pad0: 0,
                _pad1: 0,
                rx_bytes: 0,
                tx_bytes: 0,
                app: copy_app_str(b"kernel"),
            });
        }

        count
    }
}

static STATE: SyncCell<NetState> = SyncCell::new(NetState::new());

/// Crate-internal fast kill-switch query for `ai_bridge`.
pub fn is_killswitch() -> bool {
    let st = unsafe { STATE.get_mut() };
    st.core.killswitch
}

// =========================================================================
// C FFI Exports (abi/kernel_rust.h A.5)
// =========================================================================

#[no_mangle]
pub extern "C" fn ttnet_init(nic_present: bool, mac: *const u8, killswitch: bool) {
    let st = unsafe { STATE.get_mut() };

    // Drop any previous SocketSet before resetting static pools
    st.sockets = None;
    st.iface = None;
    // R13: NetCore is ~110 KiB (capture ring 64 x 1514 B). A plain
    // `NetCore::new()` call materialises it as a stack temporary; ttnet_init
    // runs on the 64 KiB Limine boot stack (pid 0), and the 200 KiB stack probe
    // overwrote the bootloader page tables below it (triple fault after
    // TTOS_NET_OK). The inline const is evaluated at compile time and copied
    // straight from .rodata into STATE, without touching the stack.
    st.core = const { NetCore::new() };
    st.core.nic_present = nic_present;
    st.core.killswitch = killswitch;
    st.core.rate_window_start_ms = klog::uptime_ms();

    if !mac.is_null() {
        let m = unsafe { slice::from_raw_parts(mac, 6) };
        st.core.mac.copy_from_slice(m);
    }

    if nic_present {
        let mut drv = [0u8; 16];
        let drv_len = unsafe { c_net_driver(drv.as_mut_ptr(), drv.len() - 1) }.min(drv.len() - 1);
        st.core.nic_name = [0u8; 16];
        st.core.nic_name[..drv_len].copy_from_slice(&drv[..drv_len]);

        let now = Instant::from_millis(klog::uptime_ms() as i64);
        let mut cfg = Config::new(HardwareAddress::Ethernet(EthernetAddress(st.core.mac)));
        cfg.random_seed = crypto::random_u64();

        let mut dev = PollDevice {
            core: &mut st.core,
            rx_buf: &mut st.rx_buf,
            tx_buf: &mut st.tx_buf,
            rx_budget: 0,
            tx_budget: 0,
        };
        let iface = Interface::new(cfg, &mut dev, now);

        let storage = unsafe { buffers::reset_and_take_socket_storage() };
        let mut sockets = SocketSet::new(storage);

        let dhcp_sock = dhcpv4::Socket::new();
        let dhcp_h = sockets.add(dhcp_sock);

        let dns_sock = unsafe { buffers::take_dns_socket() };
        let dns_h = sockets.add(dns_sock);

        let mut ping_icmp = unsafe { buffers::take_icmp_socket(0) };
        let _ = ping_icmp.bind(icmp::Endpoint::Ident(ICMP_IDENT_PING));
        let ping_h = sockets.add(ping_icmp);

        let mut scan_icmp = unsafe { buffers::take_icmp_socket(1) };
        let _ = scan_icmp.bind(icmp::Endpoint::Ident(ICMP_IDENT_SCAN));
        let scan_h = sockets.add(scan_icmp);

        st.core.dhcp_handle = Some(dhcp_h);
        st.core.dns_handle = Some(dns_h);
        st.core.ping_icmp_handle = Some(ping_h);
        st.core.scan_icmp_handle = Some(scan_h);
        st.core.dhcp_state = TTOS_NET_DHCP_RUNNING;

        st.iface = Some(iface);
        st.sockets = Some(sockets);
    } else {
        st.core.dhcp_state = TTOS_NET_DHCP_OFF;
    }

    if killswitch {
        st.core.fw.on_killswitch_activated();
        klog::log_str("TTOS_NET_KILLSWITCH on=1 by=0");
        crate::ai_bridge::on_killswitch_changed(true);
    }
}

#[no_mangle]
pub extern "C" fn ttnet_poll() {
    let st = unsafe { STATE.get_mut() };
    let now_ms = klog::uptime_ms();
    st.core.update_rates(now_ms);

    if !st.core.nic_present {
        return;
    }

    // Even under kill-switch, drain up to 32 frames from NIC so hardware RX ring doesn't stall
    // and every frame is accounted as dropped by firewall step 1 + captured if sniffer runs.
    if st.core.killswitch {
        let mut drained = 0usize;
        while drained < MAX_RX_PER_POLL {
            let rc = unsafe { c_net_rx(st.rx_buf.as_mut_ptr(), FRAME_BUF_SIZE) };
            if rc <= 0 {
                break;
            }
            let len = (rc as usize).min(FRAME_BUF_SIZE);
            let parsed = parse_ethernet(&st.rx_buf[..len]);
            let _ = st.core.filter_inbound_frame(&st.rx_buf[..len], &parsed, now_ms);
            drained += 1;
        }
        return;
    }

    let now = Instant::from_millis(now_ms as i64);

    // Process up to MAX_RX_PER_POLL inbound frames (E11), syncing TCP states after each frame
    // so multi-packet handshakes update 4-tuple state immediately.
    let mut rx_rem = MAX_RX_PER_POLL;
    let mut tx_rem = MAX_TX_PER_POLL;
    while rx_rem > 0 {
        let res = {
            let (Some(iface), Some(sockets)) = (st.iface.as_mut(), st.sockets.as_mut()) else {
                break;
            };
            let mut dev = PollDevice {
                core: &mut st.core,
                rx_buf: &mut st.rx_buf,
                tx_buf: &mut st.tx_buf,
                rx_budget: rx_rem,
                tx_budget: tx_rem,
            };
            let r = iface.poll_ingress_single(now, &mut dev, sockets);
            rx_rem = dev.rx_budget;
            tx_rem = dev.tx_budget;
            r
        };
        if matches!(res, PollIngressSingleResult::None) {
            break;
        }
        st.sync_tcp_states(now_ms);
    }

    // Poll DHCP, ICMP replies, scanner probes
    st.poll_dhcp();
    st.poll_icmp_replies(now_ms);
    st.poll_scanner(now_ms);
    st.sync_tcp_states(now_ms);

    // Egress pass (respecting remaining tx_budget <= 32)
    if tx_rem > 0 {
        if let (Some(iface), Some(sockets)) = (st.iface.as_mut(), st.sockets.as_mut()) {
            let mut dev = PollDevice {
                core: &mut st.core,
                rx_buf: &mut st.rx_buf,
                tx_buf: &mut st.tx_buf,
                rx_budget: 0,
                tx_budget: tx_rem,
            };
            let _ = iface.poll_egress(now, &mut dev, sockets);
        }
    }
    st.sync_tcp_states(now_ms);
}

#[no_mangle]
pub extern "C" fn ttnet_get_info(out: *mut TtosNetInfo) {
    if out.is_null() {
        return;
    }
    let st = unsafe { STATE.get_mut() };
    let link_up = if st.core.nic_present {
        unsafe { c_net_link_up() }
    } else {
        false
    };
    let active_conns = st.collect_conns(None) as u32;
    let nic = if st.core.nic_present {
        st.core.nic_name
    } else {
        [0u8; 16]
    };

    let info = TtosNetInfo {
        present: if st.core.nic_present { 1 } else { 0 },
        link_up: if link_up { 1 } else { 0 },
        configured: if st.core.configured { 1 } else { 0 },
        killswitch: if st.core.killswitch { 1 } else { 0 },
        mac: st.core.mac,
        prefix_len: st.core.prefix_len,
        dhcp_state: st.core.dhcp_state,
        ip: st.core.ip,
        gateway: st.core.gateway,
        dns: st.core.dns,
        active_conns,
        _pad0: 0,
        rx_packets: st.core.rx_packets,
        tx_packets: st.core.tx_packets,
        rx_bytes: st.core.rx_bytes,
        tx_bytes: st.core.tx_bytes,
        in_blocked: st.core.fw.in_blocked,
        out_blocked: st.core.fw.out_blocked,
        rx_rate: st.core.rx_rate,
        tx_rate: st.core.tx_rate,
        last_block_ms: st.core.fw.last_block_ms,
        nic,
    };
    unsafe {
        *out = info;
    }
}

#[no_mangle]
pub extern "C" fn ttnet_socket(pid: u32, sock_type: u32) -> i32 {
    if sock_type != TTOS_NET_TCP && sock_type != TTOS_NET_UDP {
        return TTOS_ERR_INVAL;
    }
    let st = unsafe { STATE.get_mut() };
    if !st.core.nic_present {
        return TTOS_ERR_NETDOWN;
    }
    if st.core.count_proc_sockets(pid) >= TTOS_NET_SOCK_MAX_PROC {
        return TTOS_ERR_LIMIT;
    }
    let Some(slot_idx) = st.core.find_free_user_slot() else {
        return TTOS_ERR_LIMIT;
    };
    let Some(sockets) = st.sockets.as_mut() else {
        return TTOS_ERR_NETDOWN;
    };

    let (pool_idx, smol_h) = if sock_type == TTOS_NET_TCP {
        let Some((pidx, sock)) = (unsafe { buffers::alloc_user_tcp() }) else {
            return TTOS_ERR_LIMIT;
        };
        (pidx, sockets.add(sock))
    } else {
        let Some((pidx, sock)) = (unsafe { buffers::alloc_user_udp() }) else {
            return TTOS_ERR_LIMIT;
        };
        (pidx, sockets.add(sock))
    };

    let handle = st.core.alloc_handle();
    let mut app = [0u8; 32];
    let _ = sandbox::app_name(pid, &mut app);

    st.core.users[slot_idx] = UserSlot {
        in_use: true,
        handle,
        pid,
        app,
        proto: sock_type as u8,
        mode: UserSockMode::Unbound,
        smol_handle: Some(smol_h),
        pool_idx,
        local_port: 0,
        remote_addr: [0; 4],
        remote_port: 0,
        tcp_state: TTOS_TCP_CLOSED,
        saw_established: false,
        saw_close_wait: false,
        pending_smol: None,
        pending_pool: 0,
        pending_peer_addr: [0; 4],
        pending_peer_port: 0,
        pending_tcp_state: TTOS_TCP_CLOSED,
        udp_has_default_peer: false,
        recent_peers: [RecentPeer::empty(); UDP_RECENT_PEERS_MAX],
        rx_bytes: 0,
        tx_bytes: 0,
    };

    handle
}

#[no_mangle]
pub extern "C" fn ttnet_bind(pid: u32, h: i32, port: u16) -> i32 {
    let st = unsafe { STATE.get_mut() };
    if !st.core.nic_present {
        return TTOS_ERR_NETDOWN;
    }
    let Some(idx) = st.core.find_user_slot(pid, h) else {
        return TTOS_ERR_BADF;
    };
    if st.core.users[idx].mode != UserSockMode::Unbound || st.core.users[idx].local_port != 0 {
        return TTOS_ERR_INVAL;
    }
    let proto = st.core.users[idx].proto;
    let chosen_port = if port == 0 {
        let Some(ep) = st.core.pick_ephemeral_port(proto) else {
            return TTOS_ERR_ADDRINUSE;
        };
        ep
    } else {
        if st.core.is_port_in_use(proto, port) {
            return TTOS_ERR_ADDRINUSE;
        }
        port
    };

    if proto == TTOS_NET_UDP as u8 {
        let Some(sockets) = st.sockets.as_mut() else {
            return TTOS_ERR_NETDOWN;
        };
        if let Some(sh) = st.core.users[idx].smol_handle {
            if sockets.get_mut::<udp::Socket>(sh).bind(chosen_port).is_err() {
                return TTOS_ERR_INVAL;
            }
        }
    }

    st.core.users[idx].local_port = chosen_port;
    st.core.users[idx].mode = UserSockMode::Bound;
    TTOS_OK
}

#[no_mangle]
pub extern "C" fn ttnet_listen(pid: u32, h: i32) -> i32 {
    let st = unsafe { STATE.get_mut() };
    if !st.core.nic_present {
        return TTOS_ERR_NETDOWN;
    }
    let Some(idx) = st.core.find_user_slot(pid, h) else {
        return TTOS_ERR_BADF;
    };
    if st.core.users[idx].proto != TTOS_NET_TCP as u8
        || st.core.users[idx].mode != UserSockMode::Bound
        || st.core.users[idx].local_port == 0
    {
        return TTOS_ERR_INVAL;
    }
    let local_port = st.core.users[idx].local_port;
    let Some(sockets) = st.sockets.as_mut() else {
        return TTOS_ERR_NETDOWN;
    };
    let Some(sh) = st.core.users[idx].smol_handle else {
        return TTOS_ERR_INVAL;
    };
    if sockets.get_mut::<tcp::Socket>(sh).listen(local_port).is_err() {
        return TTOS_ERR_INVAL;
    }
    st.core.users[idx].mode = UserSockMode::Listening;
    st.core.users[idx].tcp_state = TTOS_TCP_LISTEN;
    TTOS_OK
}

#[no_mangle]
pub extern "C" fn ttnet_accept(pid: u32, h: i32, peer: *mut TtosSockaddr) -> i32 {
    let st = unsafe { STATE.get_mut() };
    if !st.core.nic_present {
        return TTOS_ERR_NETDOWN;
    }
    let Some(idx) = st.core.find_user_slot(pid, h) else {
        return TTOS_ERR_BADF;
    };
    if st.core.users[idx].proto != TTOS_NET_TCP as u8 {
        return TTOS_ERR_INVAL;
    }
    if st.core.killswitch || st.core.users[idx].mode == UserSockMode::Killed {
        return TTOS_ERR_NETDOWN;
    }
    if st.core.users[idx].mode != UserSockMode::Listening {
        return TTOS_ERR_INVAL;
    }

    let Some(psh) = st.core.users[idx].pending_smol else {
        return TTOS_ERR_AGAIN;
    };

    // Check process & global limits before consuming pending connection
    if st.core.count_proc_sockets(pid) >= TTOS_NET_SOCK_MAX_PROC {
        return TTOS_ERR_LIMIT;
    }
    let Some(new_idx) = st.core.find_free_user_slot() else {
        return TTOS_ERR_LIMIT;
    };

    let p_pool = st.core.users[idx].pending_pool;
    let peer_addr = st.core.users[idx].pending_peer_addr;
    let peer_port = st.core.users[idx].pending_peer_port;
    let p_state = st.core.users[idx].pending_tcp_state;
    let local_port = st.core.users[idx].local_port;
    let app = st.core.users[idx].app;

    st.core.users[idx].pending_smol = None;
    st.core.users[idx].pending_pool = 0;
    st.core.users[idx].pending_peer_addr = [0; 4];
    st.core.users[idx].pending_peer_port = 0;
    st.core.users[idx].pending_tcp_state = TTOS_TCP_CLOSED;

    // If the listener failed to re-arm earlier due to pool exhaustion, re-arm now if possible
    if st.core.users[idx].smol_handle.is_none() {
        if let Some(sockets) = st.sockets.as_mut() {
            if let Some((np, mut ns)) = unsafe { buffers::alloc_user_tcp() } {
                if ns.listen(local_port).is_ok() {
                    let nsh = sockets.add(ns);
                    st.core.users[idx].smol_handle = Some(nsh);
                    st.core.users[idx].pool_idx = np;
                    st.core.users[idx].tcp_state = TTOS_TCP_LISTEN;
                } else {
                    drop(ns);
                    unsafe { buffers::free_user_tcp(np) };
                }
            }
        }
    }

    let new_handle = st.core.alloc_handle();
    st.core.users[new_idx] = UserSlot {
        in_use: true,
        handle: new_handle,
        pid,
        app,
        proto: TTOS_NET_TCP as u8,
        mode: UserSockMode::Connected,
        smol_handle: Some(psh),
        pool_idx: p_pool,
        local_port,
        remote_addr: peer_addr,
        remote_port: peer_port,
        tcp_state: p_state,
        saw_established: true,
        saw_close_wait: p_state == TTOS_TCP_CLOSE_WAIT,
        pending_smol: None,
        pending_pool: 0,
        pending_peer_addr: [0; 4],
        pending_peer_port: 0,
        pending_tcp_state: TTOS_TCP_CLOSED,
        udp_has_default_peer: false,
        recent_peers: [RecentPeer::empty(); UDP_RECENT_PEERS_MAX],
        rx_bytes: 0,
        tx_bytes: 0,
    };

    if !peer.is_null() {
        unsafe {
            *peer = TtosSockaddr {
                addr: peer_addr,
                port: peer_port,
                _pad: 0,
            };
        }
    }

    new_handle
}

#[no_mangle]
pub extern "C" fn ttnet_connect(pid: u32, h: i32, to: *const TtosSockaddr) -> i32 {
    if to.is_null() {
        return TTOS_ERR_INVAL;
    }
    let dst = unsafe { *to };
    if dst._pad != 0 {
        return TTOS_ERR_INVAL;
    }

    let st = unsafe { STATE.get_mut() };
    if !st.core.nic_present {
        return TTOS_ERR_NETDOWN;
    }
    let Some(idx) = st.core.find_user_slot(pid, h) else {
        return TTOS_ERR_BADF;
    };

    let now_ms = klog::uptime_ms();
    let proto = st.core.users[idx].proto;

    // 1. Continuation of an in-progress TCP connect
    if proto == TTOS_NET_TCP as u8 && st.core.users[idx].mode == UserSockMode::Connecting {
        if st.core.users[idx].remote_addr != dst.addr || st.core.users[idx].remote_port != dst.port
        {
            return TTOS_ERR_INVAL;
        }
        if !st.core.net_ready() {
            return TTOS_ERR_NETDOWN;
        }
        let Some(sockets) = st.sockets.as_mut() else {
            return TTOS_ERR_NETDOWN;
        };
        let Some(sh) = st.core.users[idx].smol_handle else {
            return TTOS_ERR_CONNREFUSED;
        };
        let tstate = sockets.get_mut::<tcp::Socket>(sh).state();
        st.core.users[idx].tcp_state = map_tcp_state(tstate);
        return match tstate {
            tcp::State::Established | tcp::State::CloseWait => {
                st.core.users[idx].mode = UserSockMode::Connected;
                st.core.users[idx].saw_established = true;
                if tstate == tcp::State::CloseWait {
                    st.core.users[idx].saw_close_wait = true;
                }
                TTOS_OK
            }
            tcp::State::SynSent | tcp::State::SynReceived => TTOS_ERR_AGAIN,
            tcp::State::Closed => {
                // RST during handshake -> CONNREFUSED once, back to Unbound (spec §8.5)
                st.core.users[idx].mode = UserSockMode::Unbound;
                st.core.users[idx].local_port = 0;
                st.core.users[idx].remote_addr = [0; 4];
                st.core.users[idx].remote_port = 0;
                st.core.users[idx].tcp_state = TTOS_TCP_CLOSED;
                TTOS_ERR_CONNREFUSED
            }
            _ => {
                st.core.users[idx].mode = UserSockMode::Connected;
                TTOS_OK
            }
        };
    }

    // 2. Reject invalid TCP states before initiating connect
    if proto == TTOS_NET_TCP as u8 {
        match st.core.users[idx].mode {
            UserSockMode::Connected | UserSockMode::Listening => return TTOS_ERR_INVAL,
            UserSockMode::Unbound
            | UserSockMode::Bound
            | UserSockMode::Reset
            | UserSockMode::Killed => {}
            UserSockMode::Connecting => unreachable!(),
        }
    }

    // 3. Pre-checks in exact spec §4.6 order:
    //    (a) Kill-switch / link / configured -> NETDOWN
    if !st.core.net_ready() {
        return TTOS_ERR_NETDOWN;
    }
    //    (b) Dest 0.0.0.0 / 255.255.255.255 / multicast / port 0 -> INVAL
    if dst.port == 0 || is_invalid_dest_ip(dst.addr) {
        return TTOS_ERR_INVAL;
    }
    //    (c) Outside subnet without gateway -> UNREACH
    if !st.core.check_route(dst.addr) {
        return TTOS_ERR_UNREACH;
    }
    //    (d) Outbound firewall rule (Ring 3) -> BLOCKED
    let app = st.core.users[idx].app;
    let lport_cur = st.core.users[idx].local_port;
    if let Err((err, log_req)) =
        st.core
            .fw
            .check_outbound(proto, dst.addr, dst.port, lport_cur, pid, &app, now_ms)
    {
        if let Some(req) = log_req {
            emit_fw_log(&req);
        }
        return err;
    }

    // 4. Bind ephemeral port if unbound
    let local_port = if st.core.users[idx].local_port != 0 {
        st.core.users[idx].local_port
    } else {
        let Some(ep) = st.core.pick_ephemeral_port(proto) else {
            return TTOS_ERR_ADDRINUSE;
        };
        ep
    };

    if proto == TTOS_NET_UDP as u8 {
        if st.core.users[idx].local_port == 0 {
            let Some(sockets) = st.sockets.as_mut() else {
                return TTOS_ERR_NETDOWN;
            };
            if let Some(sh) = st.core.users[idx].smol_handle {
                if sockets.get_mut::<udp::Socket>(sh).bind(local_port).is_err() {
                    return TTOS_ERR_INVAL;
                }
            }
            st.core.users[idx].local_port = local_port;
        }
        st.core.users[idx].remote_addr = dst.addr;
        st.core.users[idx].remote_port = dst.port;
        st.core.users[idx].udp_has_default_peer = true;
        st.core.users[idx].mode = UserSockMode::Connected;
        st.core.users[idx].record_recent_peer(dst.addr, dst.port, now_ms);
        return TTOS_OK;
    }

    // TCP connect start
    let (Some(iface), Some(sockets)) = (st.iface.as_mut(), st.sockets.as_mut()) else {
        return TTOS_ERR_NETDOWN;
    };
    let Some(sh) = st.core.users[idx].smol_handle else {
        return TTOS_ERR_INVAL;
    };
    let remote = IpEndpoint::new(IpAddress::Ipv4(Ipv4Address::from(dst.addr)), dst.port);
    let tcp_sock = sockets.get_mut::<tcp::Socket>(sh);
    if tcp_sock.state() != tcp::State::Closed {
        tcp_sock.abort();
    }
    if tcp_sock.connect(iface.context(), remote, local_port).is_err() {
        return TTOS_ERR_INVAL;
    }

    st.core.users[idx].local_port = local_port;
    st.core.users[idx].remote_addr = dst.addr;
    st.core.users[idx].remote_port = dst.port;
    st.core.users[idx].mode = UserSockMode::Connecting;
    st.core.users[idx].tcp_state = TTOS_TCP_SYN_SENT;
    st.core.users[idx].saw_established = false;
    st.core.users[idx].saw_close_wait = false;

    st.poll_egress_now();
    TTOS_ERR_AGAIN
}

#[no_mangle]
pub extern "C" fn ttnet_reset(pid: u32, h: i32) -> i32 {
    let st = unsafe { STATE.get_mut() };
    if !st.core.nic_present {
        return TTOS_ERR_NETDOWN;
    }
    let Some(idx) = st.core.find_user_slot(pid, h) else {
        return TTOS_ERR_BADF;
    };
    let Some(sockets) = st.sockets.as_mut() else {
        return TTOS_ERR_NETDOWN;
    };

    if let Some(psh) = st.core.users[idx].pending_smol {
        sockets.get_mut::<tcp::Socket>(psh).abort();
        let _ = sockets.remove(psh);
        unsafe { buffers::free_user_tcp(st.core.users[idx].pending_pool) };
        st.core.users[idx].pending_smol = None;
        st.core.users[idx].pending_pool = 0;
    }

    if let Some(sh) = st.core.users[idx].smol_handle {
        if st.core.users[idx].proto == TTOS_NET_TCP as u8 {
            sockets.get_mut::<tcp::Socket>(sh).abort();
        } else {
            sockets.get_mut::<udp::Socket>(sh).close();
        }
    }

    st.core.users[idx].mode = UserSockMode::Unbound;
    st.core.users[idx].local_port = 0;
    st.core.users[idx].remote_addr = [0; 4];
    st.core.users[idx].remote_port = 0;
    st.core.users[idx].tcp_state = TTOS_TCP_CLOSED;
    st.core.users[idx].saw_established = false;
    st.core.users[idx].saw_close_wait = false;
    st.core.users[idx].udp_has_default_peer = false;
    TTOS_OK
}

#[no_mangle]
pub extern "C" fn ttnet_send(pid: u32, h: i32, buf: *const u8, len: usize) -> i64 {
    if len > 0 && buf.is_null() {
        return TTOS_ERR_INVAL as i64;
    }
    let st = unsafe { STATE.get_mut() };
    if !st.core.nic_present {
        return TTOS_ERR_NETDOWN as i64;
    }
    let Some(idx) = st.core.find_user_slot(pid, h) else {
        return TTOS_ERR_BADF as i64;
    };
    if st.core.killswitch || st.core.users[idx].mode == UserSockMode::Killed {
        return TTOS_ERR_NETDOWN as i64;
    }
    if st.core.users[idx].mode == UserSockMode::Reset {
        return TTOS_ERR_CONNRESET as i64;
    }
    if len == 0 {
        if st.core.users[idx].mode != UserSockMode::Connected {
            return TTOS_ERR_NOTCONN as i64;
        }
        return 0;
    }

    let proto = st.core.users[idx].proto;
    let Some(sh) = st.core.users[idx].smol_handle else {
        return TTOS_ERR_NOTCONN as i64;
    };

    if proto == TTOS_NET_UDP as u8 {
        if !st.core.users[idx].udp_has_default_peer {
            return TTOS_ERR_NOTCONN as i64;
        }
        if len > TTOS_NET_UDP_MAX {
            return TTOS_ERR_TOOBIG as i64;
        }
        let data = unsafe { slice::from_raw_parts(buf, len) };
        let peer_addr = st.core.users[idx].remote_addr;
        let peer_port = st.core.users[idx].remote_port;
        let now_ms = klog::uptime_ms();
        st.core.users[idx].record_recent_peer(peer_addr, peer_port, now_ms);

        let Some(sockets) = st.sockets.as_mut() else {
            return TTOS_ERR_NETDOWN as i64;
        };
        let ep = IpEndpoint::new(IpAddress::Ipv4(Ipv4Address::from(peer_addr)), peer_port);
        match sockets.get_mut::<udp::Socket>(sh).send_slice(data, ep) {
            Ok(()) => {
                st.core.users[idx].tx_bytes = st.core.users[idx].tx_bytes.wrapping_add(len as u64);
                st.poll_egress_now();
                return len as i64;
            }
            Err(udp::SendError::BufferFull) => return TTOS_ERR_AGAIN as i64,
            Err(_) => return TTOS_ERR_INVAL as i64,
        }
    }

    // TCP send
    if st.core.users[idx].mode != UserSockMode::Connected {
        return TTOS_ERR_NOTCONN as i64;
    }
    let take = len.min(TTOS_NET_IO_MAX);
    let data = unsafe { slice::from_raw_parts(buf, take) };
    let Some(sockets) = st.sockets.as_mut() else {
        return TTOS_ERR_NETDOWN as i64;
    };
    let sock = sockets.get_mut::<tcp::Socket>(sh);
    let tstate = sock.state();
    st.core.users[idx].tcp_state = map_tcp_state(tstate);
    if !sock.may_send() {
        st.core.users[idx].mode = UserSockMode::Reset;
        return TTOS_ERR_CONNRESET as i64;
    }
    if !sock.can_send() {
        return TTOS_ERR_AGAIN as i64;
    }
    match sock.send_slice(data) {
        Ok(0) => TTOS_ERR_AGAIN as i64,
        Ok(n) => {
            st.core.users[idx].tx_bytes = st.core.users[idx].tx_bytes.wrapping_add(n as u64);
            st.poll_egress_now();
            n as i64
        }
        Err(_) => {
            st.core.users[idx].mode = UserSockMode::Reset;
            TTOS_ERR_CONNRESET as i64
        }
    }
}

#[no_mangle]
pub extern "C" fn ttnet_recv(pid: u32, h: i32, buf: *mut u8, cap: usize) -> i64 {
    if cap > 0 && buf.is_null() {
        return TTOS_ERR_INVAL as i64;
    }
    let st = unsafe { STATE.get_mut() };
    if !st.core.nic_present {
        return TTOS_ERR_NETDOWN as i64;
    }
    let Some(idx) = st.core.find_user_slot(pid, h) else {
        return TTOS_ERR_BADF as i64;
    };
    if st.core.killswitch || st.core.users[idx].mode == UserSockMode::Killed {
        return TTOS_ERR_NETDOWN as i64;
    }
    if st.core.users[idx].mode == UserSockMode::Reset {
        return TTOS_ERR_CONNRESET as i64;
    }

    let proto = st.core.users[idx].proto;
    let Some(sh) = st.core.users[idx].smol_handle else {
        return TTOS_ERR_NOTCONN as i64;
    };
    let Some(sockets) = st.sockets.as_mut() else {
        return TTOS_ERR_NETDOWN as i64;
    };

    if proto == TTOS_NET_UDP as u8 {
        if st.core.users[idx].local_port == 0 {
            return TTOS_ERR_AGAIN as i64;
        }
        let filter_peer = st.core.users[idx].udp_has_default_peer;
        let exp_addr = st.core.users[idx].remote_addr;
        let exp_port = st.core.users[idx].remote_port;
        let udp_sock = sockets.get_mut::<udp::Socket>(sh);
        loop {
            match udp_sock.recv() {
                Ok((payload, meta)) => {
                    let IpAddress::Ipv4(v4) = meta.endpoint.addr;
                    if filter_peer && (v4.octets() != exp_addr || meta.endpoint.port != exp_port) {
                        continue;
                    }
                    let take = payload.len().min(cap).min(TTOS_NET_IO_MAX);
                    if take > 0 {
                        let out = unsafe { slice::from_raw_parts_mut(buf, take) };
                        out.copy_from_slice(&payload[..take]);
                    }
                    st.core.users[idx].rx_bytes =
                        st.core.users[idx].rx_bytes.wrapping_add(payload.len() as u64);
                    return take as i64;
                }
                Err(_) => return TTOS_ERR_AGAIN as i64,
            }
        }
    }

    // TCP recv
    if st.core.users[idx].mode != UserSockMode::Connected {
        return TTOS_ERR_NOTCONN as i64;
    }
    let sock = sockets.get_mut::<tcp::Socket>(sh);
    let tstate = sock.state();
    st.core.users[idx].tcp_state = map_tcp_state(tstate);
    if matches!(
        tstate,
        tcp::State::CloseWait | tcp::State::Closing | tcp::State::LastAck | tcp::State::TimeWait
    ) {
        st.core.users[idx].saw_close_wait = true;
    }

    if sock.can_recv() {
        let take = cap.min(TTOS_NET_IO_MAX);
        if take == 0 {
            return 0;
        }
        let out = unsafe { slice::from_raw_parts_mut(buf, take) };
        match sock.recv_slice(out) {
            Ok(n) => {
                st.core.users[idx].rx_bytes = st.core.users[idx].rx_bytes.wrapping_add(n as u64);
                return n as i64;
            }
            Err(tcp::RecvError::Finished) => return 0,
            Err(tcp::RecvError::InvalidState) => {
                if st.core.users[idx].saw_close_wait {
                    return 0;
                }
                st.core.users[idx].mode = UserSockMode::Reset;
                return TTOS_ERR_CONNRESET as i64;
            }
        }
    }

    if !sock.may_recv() {
        if st.core.users[idx].saw_close_wait {
            return 0; // Clean EOF
        }
        st.core.users[idx].mode = UserSockMode::Reset;
        return TTOS_ERR_CONNRESET as i64;
    }

    TTOS_ERR_AGAIN as i64
}

#[no_mangle]
pub extern "C" fn ttnet_sendto(
    pid: u32,
    h: i32,
    buf: *const u8,
    len: usize,
    to: *const TtosSockaddr,
) -> i64 {
    if to.is_null() || (len > 0 && buf.is_null()) {
        return TTOS_ERR_INVAL as i64;
    }
    let dst = unsafe { *to };
    if dst._pad != 0 {
        return TTOS_ERR_INVAL as i64;
    }

    let st = unsafe { STATE.get_mut() };
    if !st.core.nic_present {
        return TTOS_ERR_NETDOWN as i64;
    }
    let Some(idx) = st.core.find_user_slot(pid, h) else {
        return TTOS_ERR_BADF as i64;
    };
    if st.core.users[idx].proto != TTOS_NET_UDP as u8 {
        return TTOS_ERR_INVAL as i64;
    }
    if st.core.users[idx].mode == UserSockMode::Reset {
        return TTOS_ERR_CONNRESET as i64;
    }
    if !st.core.net_ready() || st.core.users[idx].mode == UserSockMode::Killed {
        return TTOS_ERR_NETDOWN as i64;
    }
    if dst.port == 0 || is_invalid_dest_ip(dst.addr) {
        return TTOS_ERR_INVAL as i64;
    }
    if len > TTOS_NET_UDP_MAX {
        return TTOS_ERR_TOOBIG as i64;
    }
    if !st.core.check_route(dst.addr) {
        return TTOS_ERR_UNREACH as i64;
    }

    let now_ms = klog::uptime_ms();
    let app = st.core.users[idx].app;
    let lport_cur = st.core.users[idx].local_port;
    if let Err((err, log_req)) = st.core.fw.check_outbound(
        TTOS_NET_UDP as u8,
        dst.addr,
        dst.port,
        lport_cur,
        pid,
        &app,
        now_ms,
    ) {
        if let Some(req) = log_req {
            emit_fw_log(&req);
        }
        return err as i64;
    }

    // Bind ephemeral port if unbound
    if st.core.users[idx].local_port == 0 {
        let Some(ep) = st.core.pick_ephemeral_port(TTOS_NET_UDP as u8) else {
            return TTOS_ERR_ADDRINUSE as i64;
        };
        let Some(sockets) = st.sockets.as_mut() else {
            return TTOS_ERR_NETDOWN as i64;
        };
        if let Some(sh) = st.core.users[idx].smol_handle {
            if sockets.get_mut::<udp::Socket>(sh).bind(ep).is_err() {
                return TTOS_ERR_INVAL as i64;
            }
        }
        st.core.users[idx].local_port = ep;
        if st.core.users[idx].mode == UserSockMode::Unbound {
            st.core.users[idx].mode = UserSockMode::Bound;
        }
    }

    st.core.users[idx].record_recent_peer(dst.addr, dst.port, now_ms);

    let data = if len == 0 {
        &[][..]
    } else {
        unsafe { slice::from_raw_parts(buf, len) }
    };

    let Some(sockets) = st.sockets.as_mut() else {
        return TTOS_ERR_NETDOWN as i64;
    };
    let Some(sh) = st.core.users[idx].smol_handle else {
        return TTOS_ERR_INVAL as i64;
    };
    let ep = IpEndpoint::new(IpAddress::Ipv4(Ipv4Address::from(dst.addr)), dst.port);
    match sockets.get_mut::<udp::Socket>(sh).send_slice(data, ep) {
        Ok(()) => {
            st.core.users[idx].tx_bytes = st.core.users[idx].tx_bytes.wrapping_add(len as u64);
            st.poll_egress_now();
            len as i64
        }
        Err(udp::SendError::BufferFull) => TTOS_ERR_AGAIN as i64,
        Err(_) => TTOS_ERR_INVAL as i64,
    }
}

#[no_mangle]
pub extern "C" fn ttnet_recvfrom(
    pid: u32,
    h: i32,
    buf: *mut u8,
    cap: usize,
    from: *mut TtosSockaddr,
) -> i64 {
    if cap > 0 && buf.is_null() {
        return TTOS_ERR_INVAL as i64;
    }
    let st = unsafe { STATE.get_mut() };
    if !st.core.nic_present {
        return TTOS_ERR_NETDOWN as i64;
    }
    let Some(idx) = st.core.find_user_slot(pid, h) else {
        return TTOS_ERR_BADF as i64;
    };
    if st.core.users[idx].proto != TTOS_NET_UDP as u8 {
        return TTOS_ERR_INVAL as i64;
    }
    if st.core.killswitch || st.core.users[idx].mode == UserSockMode::Killed {
        return TTOS_ERR_NETDOWN as i64;
    }
    if st.core.users[idx].mode == UserSockMode::Reset {
        return TTOS_ERR_CONNRESET as i64;
    }
    if st.core.users[idx].local_port == 0 {
        return TTOS_ERR_AGAIN as i64;
    }

    let Some(sockets) = st.sockets.as_mut() else {
        return TTOS_ERR_NETDOWN as i64;
    };
    let Some(sh) = st.core.users[idx].smol_handle else {
        return TTOS_ERR_INVAL as i64;
    };
    match sockets.get_mut::<udp::Socket>(sh).recv() {
        Ok((payload, meta)) => {
            let take = payload.len().min(cap).min(TTOS_NET_IO_MAX);
            if take > 0 {
                let out = unsafe { slice::from_raw_parts_mut(buf, take) };
                out.copy_from_slice(&payload[..take]);
            }
            if !from.is_null() {
                let IpAddress::Ipv4(v4) = meta.endpoint.addr;
                unsafe {
                    *from = TtosSockaddr {
                        addr: v4.octets(),
                        port: meta.endpoint.port,
                        _pad: 0,
                    };
                }
            }
            st.core.users[idx].rx_bytes =
                st.core.users[idx].rx_bytes.wrapping_add(payload.len() as u64);
            take as i64
        }
        Err(_) => TTOS_ERR_AGAIN as i64,
    }
}

#[no_mangle]
pub extern "C" fn ttnet_close(pid: u32, h: i32) -> i32 {
    let st = unsafe { STATE.get_mut() };
    let Some(idx) = st.core.find_user_slot(pid, h) else {
        return TTOS_ERR_BADF;
    };
    let now_ms = klog::uptime_ms();
    st.destroy_user_slot(idx, true, now_ms);
    st.poll_egress_now();
    TTOS_OK
}

#[no_mangle]
pub extern "C" fn ttnet_proc_exited(pid: u32) {
    if pid == 0 {
        return;
    }
    let st = unsafe { STATE.get_mut() };
    let now_ms = klog::uptime_ms();
    let mut i = 0;
    while i < TTOS_NET_SOCK_MAX {
        if st.core.users[i].in_use && st.core.users[i].pid == pid {
            st.destroy_user_slot(i, false, now_ms);
        }
        i += 1;
    }
    st.cancel_owner_ops(pid);
    if st.core.capture.owner() == pid {
        let _ = st.core.capture.release(pid, true);
    }
    if st.core.scanner.owner == pid {
        let _ = st.scan_release_inner(pid, true);
    }
}

#[no_mangle]
pub extern "C" fn ttnet_conn_list(out: *mut TtosNetConn, max: usize) -> usize {
    if out.is_null() || max == 0 {
        return 0;
    }
    let st = unsafe { STATE.get_mut() };
    let slice_out = unsafe { slice::from_raw_parts_mut(out, max) };
    st.collect_conns(Some(slice_out))
}

#[no_mangle]
pub extern "C" fn ttnet_conn_abort(conn_id: u32) -> i32 {
    if conn_id == 0 {
        return TTOS_ERR_INVAL;
    }
    let st = unsafe { STATE.get_mut() };
    let Some(sockets) = st.sockets.as_mut() else {
        return TTOS_ERR_NOENT;
    };

    let mut i = 0;
    while i < TTOS_NET_SOCK_MAX {
        if st.core.users[i].in_use && st.core.users[i].handle as u32 == conn_id {
            if let Some(sh) = st.core.users[i].smol_handle {
                if st.core.users[i].proto == TTOS_NET_TCP as u8 {
                    sockets.get_mut::<tcp::Socket>(sh).abort();
                    st.core.users[i].tcp_state = TTOS_TCP_CLOSED;
                } else {
                    sockets.get_mut::<udp::Socket>(sh).close();
                }
            }
            if let Some(psh) = st.core.users[i].pending_smol {
                sockets.get_mut::<tcp::Socket>(psh).abort();
                let _ = sockets.remove(psh);
                unsafe { buffers::free_user_tcp(st.core.users[i].pending_pool) };
                st.core.users[i].pending_smol = None;
                st.core.users[i].pending_pool = 0;
            }
            st.core.users[i].mode = UserSockMode::Reset;
            st.poll_egress_now();
            return TTOS_OK;
        }
        i += 1;
    }
    TTOS_ERR_NOENT
}

#[no_mangle]
pub extern "C" fn ttnet_resolve(
    owner: u32,
    name_ptr: *const u8,
    name_len: usize,
    first: bool,
    out_addr: *mut u8,
) -> i32 {
    if name_ptr.is_null() || out_addr.is_null() || name_len == 0 || name_len > TTOS_NET_NAME_MAX {
        return TTOS_ERR_INVAL;
    }
    let name_bytes = unsafe { slice::from_raw_parts(name_ptr, name_len) };
    for &c in name_bytes {
        if !(c.is_ascii_alphanumeric() || c == b'.' || c == b'-') {
            return TTOS_ERR_INVAL;
        }
    }

    // Dotted IPv4 literal resolves immediately without DNS
    if let Some(ip) = parse_dotted_ipv4(name_bytes) {
        let out = unsafe { slice::from_raw_parts_mut(out_addr, 4) };
        out.copy_from_slice(&ip);
        return TTOS_OK;
    }

    let st = unsafe { STATE.get_mut() };
    if !st.core.net_ready() || st.core.dns == [0, 0, 0, 0] {
        return TTOS_ERR_NETDOWN;
    }

    let (Some(iface), Some(sockets), Some(dns_h)) = (
        st.iface.as_mut(),
        st.sockets.as_mut(),
        st.core.dns_handle,
    ) else {
        return TTOS_ERR_NETDOWN;
    };

    let dns_sock = sockets.get_mut::<dns::Socket>(dns_h);

    if first {
        // Cancel any previous pending query for this owner
        for d in st.core.dns_owners.iter_mut() {
            if d.in_use && d.owner == owner {
                if let Some(qh) = d.qh {
                    dns_sock.cancel_query(qh);
                }
                *d = DnsOwnerEntry::empty();
            }
        }
        // Find free owner slot
        let mut free_idx = None;
        let mut k = 0;
        while k < MAX_DNS_OWNERS {
            if !st.core.dns_owners[k].in_use {
                free_idx = Some(k);
                break;
            }
            k += 1;
        }
        let Some(slot) = free_idx else {
            return TTOS_ERR_AGAIN;
        };

        let Ok(name_str) = core::str::from_utf8(name_bytes) else {
            return TTOS_ERR_INVAL;
        };

        match dns_sock.start_query(iface.context(), name_str, DnsQueryType::A) {
            Ok(qh) => {
                st.core.dns_owners[slot] = DnsOwnerEntry {
                    in_use: true,
                    owner,
                    qh: Some(qh),
                };
                st.poll_egress_now();
                return TTOS_ERR_AGAIN;
            }
            Err(dns::StartQueryError::NoFreeSlot) => return TTOS_ERR_AGAIN,
            Err(_) => return TTOS_ERR_INVAL,
        }
    }

    // Subsequent poll for existing query
    let mut found = None;
    let mut k = 0;
    while k < MAX_DNS_OWNERS {
        if st.core.dns_owners[k].in_use && st.core.dns_owners[k].owner == owner {
            found = Some(k);
            break;
        }
        k += 1;
    }
    let Some(slot) = found else {
        return TTOS_ERR_NOENT;
    };
    let Some(qh) = st.core.dns_owners[slot].qh else {
        st.core.dns_owners[slot] = DnsOwnerEntry::empty();
        return TTOS_ERR_NOENT;
    };

    match dns_sock.get_query_result(qh) {
        Err(dns::GetQueryResultError::Pending) => TTOS_ERR_AGAIN,
        Err(dns::GetQueryResultError::Failed) => {
            st.core.dns_owners[slot] = DnsOwnerEntry::empty();
            TTOS_ERR_NOENT
        }
        Ok(addrs) => {
            st.core.dns_owners[slot] = DnsOwnerEntry::empty();
            for a in addrs.iter() {
                let IpAddress::Ipv4(v4) = *a;
                let out = unsafe { slice::from_raw_parts_mut(out_addr, 4) };
                out.copy_from_slice(&v4.octets());
                return TTOS_OK;
            }
            TTOS_ERR_NOENT
        }
    }
}

#[no_mangle]
pub extern "C" fn ttnet_ping(owner: u32, addr: *const u8, first: bool) -> i32 {
    if addr.is_null() {
        return TTOS_ERR_INVAL;
    }
    let mut dst = [0u8; 4];
    unsafe {
        dst.copy_from_slice(slice::from_raw_parts(addr, 4));
    }

    let st = unsafe { STATE.get_mut() };
    if !st.core.net_ready() {
        return TTOS_ERR_NETDOWN;
    }
    if is_invalid_dest_ip(dst) {
        return TTOS_ERR_INVAL;
    }
    if !st.core.check_route(dst) {
        return TTOS_ERR_UNREACH;
    }

    if first {
        // Clear any old entry for this owner
        for p in st.core.pings.iter_mut() {
            if p.in_use && p.owner == owner {
                *p = PingEntry::empty();
            }
        }
        // Find free slot
        let mut free_idx = None;
        let mut i = 0;
        while i < MAX_PING_OWNERS {
            if !st.core.pings[i].in_use {
                free_idx = Some(i);
                break;
            }
            i += 1;
        }
        let Some(slot) = free_idx else {
            return TTOS_ERR_LIMIT;
        };

        let Some(sockets) = st.sockets.as_mut() else {
            return TTOS_ERR_NETDOWN;
        };
        let Some(ph) = st.core.ping_icmp_handle else {
            return TTOS_ERR_NETDOWN;
        };

        let seq = st.core.ping_seq;
        st.core.ping_seq = seq.wrapping_add(1);
        let data = [0x54u8; 32];
        let repr = Icmpv4Repr::EchoRequest {
            ident: ICMP_IDENT_PING,
            seq_no: seq,
            data: &data,
        };
        let icmp_sock = sockets.get_mut::<icmp::Socket>(ph);
        let Ok(buf) = icmp_sock.send(repr.buffer_len(), IpAddress::Ipv4(Ipv4Address::from(dst))) else {
            return TTOS_ERR_AGAIN;
        };
        let mut pkt = Icmpv4Packet::new_unchecked(buf);
        repr.emit(&mut pkt, &ChecksumCapabilities::default());

        st.core.pings[slot] = PingEntry {
            in_use: true,
            owner,
            addr: dst,
            seq,
            sent_ms: klog::uptime_ms(),
            done: false,
            rtt_ms: 0,
        };

        st.poll_egress_now();
        return TTOS_ERR_AGAIN;
    }

    // Poll existing ping
    for p in st.core.pings.iter_mut() {
        if p.in_use && p.owner == owner {
            if p.done {
                let rtt = p.rtt_ms;
                *p = PingEntry::empty();
                return rtt;
            }
            return TTOS_ERR_AGAIN;
        }
    }
    TTOS_ERR_NOENT
}

#[no_mangle]
pub extern "C" fn ttnet_cancel(owner: u32) {
    let st = unsafe { STATE.get_mut() };
    st.cancel_owner_ops(owner);
}

#[no_mangle]
pub extern "C" fn ttnet_set_killswitch(on: bool, by_pid: u32) {
    let st = unsafe { STATE.get_mut() };
    let prev = st.core.killswitch;
    st.core.killswitch = on;

    if on {
        st.core.fw.on_killswitch_activated();

        // Abort all TCP sockets (user sockets report NETDOWN afterwards)
        if let Some(sockets) = st.sockets.as_mut() {
            for u in st.core.users.iter_mut() {
                if !u.in_use {
                    continue;
                }
                if u.proto == TTOS_NET_TCP as u8 {
                    if let Some(sh) = u.smol_handle {
                        sockets.get_mut::<tcp::Socket>(sh).abort();
                    }
                    if let Some(psh) = u.pending_smol {
                        sockets.get_mut::<tcp::Socket>(psh).abort();
                        let _ = sockets.remove(psh);
                        unsafe { buffers::free_user_tcp(u.pending_pool) };
                        u.pending_smol = None;
                        u.pending_pool = 0;
                    }
                    u.tcp_state = TTOS_TCP_CLOSED;
                }
                u.mode = UserSockMode::Killed;
            }
            for c in st.core.closing.iter_mut() {
                if c.in_use {
                    if let Some(sh) = c.smol_handle {
                        sockets.get_mut::<tcp::Socket>(sh).abort();
                        let _ = sockets.remove(sh);
                        unsafe { buffers::free_user_tcp(c.pool_idx) };
                    }
                    *c = ClosingSlot::empty();
                }
            }
        }

        // Drop all pending pings & DNS queries
        for p in st.core.pings.iter_mut() {
            *p = PingEntry::empty();
        }
        if let (Some(sockets), Some(dns_h)) = (st.sockets.as_mut(), st.core.dns_handle) {
            let dns_sock = sockets.get_mut::<dns::Socket>(dns_h);
            for d in st.core.dns_owners.iter_mut() {
                if d.in_use {
                    if let Some(qh) = d.qh {
                        dns_sock.cancel_query(qh);
                    }
                    *d = DnsOwnerEntry::empty();
                }
            }
        }

        // Stop scanner
        st.stop_scanner();

        // Block AI bridge
        crate::ai_bridge::on_killswitch_changed(true);
    } else if prev {
        // Re-enable AI bridge (back to WAITING)
        crate::ai_bridge::on_killswitch_changed(false);
    }

    let mut lb = LogBuf::new();
    lb.push_str("TTOS_NET_KILLSWITCH on=");
    lb.push_str(if on { "1" } else { "0" });
    lb.push_str(" by=");
    lb.push_u32(by_pid);
    klog::log_bytes(lb.as_bytes());
}

#[no_mangle]
pub extern "C" fn ttnet_killswitch() -> bool {
    is_killswitch()
}

#[no_mangle]
pub extern "C" fn ttnet_fw_add(rule: *const TtnetFwRule) -> i32 {
    if rule.is_null() {
        return TTOS_ERR_INVAL;
    }
    let r = unsafe { *rule };
    let st = unsafe { STATE.get_mut() };
    let rc = st.core.fw.add_rule(&r);
    if rc > 0 && (r.flags & TTNET_FW_F_PERSIST) != 0 {
        sandbox::mark_db_dirty();
    }
    rc
}

#[no_mangle]
pub extern "C" fn ttnet_fw_remove(rule_id: u32) -> i32 {
    let st = unsafe { STATE.get_mut() };
    let (rc, was_persist) = st.core.fw.remove_rule_ex(rule_id);
    if rc == TTOS_OK && was_persist {
        sandbox::mark_db_dirty();
    }
    rc
}

#[no_mangle]
pub extern "C" fn ttnet_fw_list(out: *mut TtnetFwRule, max: usize) -> usize {
    if out.is_null() || max == 0 {
        return 0;
    }
    let st = unsafe { STATE.get_mut() };
    let slice_out = unsafe { slice::from_raw_parts_mut(out, max) };
    st.core.fw.list_rules(slice_out)
}

#[no_mangle]
pub extern "C" fn ttnet_fw_events(out: *mut TtnetFwEvent, max: usize) -> usize {
    if out.is_null() || max == 0 {
        return 0;
    }
    let st = unsafe { STATE.get_mut() };
    let slice_out = unsafe { slice::from_raw_parts_mut(out, max) };
    st.core.fw.list_events(slice_out)
}

impl NetState {
    fn sock_poll_inner(&self, pid: u32, h: i32) -> i32 {
        let Some(idx) = self.core.find_user_slot(pid, h) else {
            return TTOS_ERR_BADF;
        };
        let slot = &self.core.users[idx];

        if self.core.killswitch || slot.mode == UserSockMode::Killed {
            return TTNET_POLL_ERR | TTNET_POLL_HUP;
        }
        if slot.mode == UserSockMode::Reset {
            return TTNET_POLL_ERR;
        }

        if slot.proto == TTOS_NET_UDP as u8 {
            let mut mask = 0i32;
            if slot.local_port != 0 {
                mask |= TTNET_POLL_OUT;
                if let (Some(sockets), Some(sh)) = (self.sockets.as_ref(), slot.smol_handle) {
                    if sockets.get::<udp::Socket>(sh).can_recv() {
                        mask |= TTNET_POLL_IN;
                    }
                }
            }
            return mask;
        }

        // TCP socket readiness (spec rev 9 §4.10 Nr. 5, §8.14: non-blocking, no side effects)
        match slot.mode {
            UserSockMode::Unbound | UserSockMode::Bound => 0,
            UserSockMode::Listening => {
                if slot.pending_smol.is_some() {
                    TTNET_POLL_IN
                } else {
                    0
                }
            }
            UserSockMode::Connecting => {
                if !self.core.net_ready() {
                    return TTNET_POLL_OUT | TTNET_POLL_ERR;
                }
                let (Some(sockets), Some(sh)) = (self.sockets.as_ref(), slot.smol_handle) else {
                    return TTNET_POLL_OUT | TTNET_POLL_ERR;
                };
                match sockets.get::<tcp::Socket>(sh).state() {
                    tcp::State::SynSent | tcp::State::SynReceived => 0,
                    tcp::State::Closed => TTNET_POLL_OUT | TTNET_POLL_ERR,
                    tcp::State::CloseWait => TTNET_POLL_OUT | TTNET_POLL_HUP,
                    _ => TTNET_POLL_OUT,
                }
            }
            UserSockMode::Connected => {
                let (Some(sockets), Some(sh)) = (self.sockets.as_ref(), slot.smol_handle) else {
                    return TTNET_POLL_ERR;
                };
                let sock = sockets.get::<tcp::Socket>(sh);
                let tstate = sock.state();
                let peer_fin = slot.saw_close_wait
                    || matches!(
                        tstate,
                        tcp::State::CloseWait
                            | tcp::State::Closing
                            | tcp::State::LastAck
                            | tcp::State::TimeWait
                    );
                let mut mask = 0i32;
                if sock.can_recv() {
                    mask |= TTNET_POLL_IN;
                }
                if peer_fin {
                    mask |= TTNET_POLL_IN | TTNET_POLL_HUP;
                }
                if sock.can_send() {
                    mask |= TTNET_POLL_OUT;
                }
                if (!sock.may_recv() || tstate == tcp::State::Closed) && !peer_fin {
                    mask |= TTNET_POLL_ERR;
                }
                mask
            }
            UserSockMode::Reset => TTNET_POLL_ERR,
            UserSockMode::Killed => TTNET_POLL_ERR | TTNET_POLL_HUP,
        }
    }

    fn scan_acquire_inner(&mut self, owner: u32, r: TtnetScanReq) -> i32 {
        if owner == 0 {
            return TTOS_ERR_INVAL;
        }
        if self.core.scanner.owner != 0 && self.core.scanner.owner != owner {
            return TTOS_ERR_LIMIT;
        }

        // Validate request fields (spec rev 6 §8.4, §8.5)
        if r.host_count == 0
            || r.host_count > 256
            || r.parallel == 0
            || r.parallel > 8
            || r.timeout_ms < 50
            || r.timeout_ms > 5000
            || (r.mode != TTNET_SCAN_TCP && r.mode != TTNET_SCAN_PING)
        {
            return TTOS_ERR_INVAL;
        }
        let base_ip = u32::from_be_bytes(r.first_addr);
        if base_ip.checked_add((r.host_count - 1) as u32).is_none() {
            return TTOS_ERR_INVAL;
        }

        let probes_total: u32 = if r.mode == TTNET_SCAN_PING {
            r.host_count as u32
        } else {
            if r.range_count == 0 || r.range_count > 8 {
                return TTOS_ERR_INVAL;
            }
            let mut ports_per_host: u32 = 0;
            let mut i = 0usize;
            while i < r.range_count as usize {
                let lo = r.port_lo[i];
                let hi = r.port_hi[i];
                if lo == 0 || hi < lo {
                    return TTOS_ERR_INVAL;
                }
                let span = (hi as u32 - lo as u32) + 1;
                ports_per_host = match ports_per_host.checked_add(span) {
                    Some(v) => v,
                    None => return TTOS_ERR_INVAL,
                };
                i += 1;
            }
            match ports_per_host.checked_mul(r.host_count as u32) {
                Some(v) => v,
                None => return TTOS_ERR_INVAL,
            }
        };

        if probes_total == 0 || probes_total > TTNET_SCAN_PROBES_MAX {
            return TTOS_ERR_INVAL;
        }

        if self.core.scanner.running {
            return TTOS_ERR_AGAIN;
        }
        if !self.core.net_ready() {
            return TTOS_ERR_NETDOWN;
        }

        self.core.scanner.clear_results();
        self.core.scanner.owner = owner;
        self.core.scanner.req = r;
        self.core.scanner.probes_total = probes_total;
        self.core.scanner.probes_done = 0;
        self.core.scanner.open_count = 0;
        self.core.scanner.cur_host_idx = 0;
        self.core.scanner.cur_range_idx = 0;
        self.core.scanner.cur_port = if r.mode == TTNET_SCAN_TCP {
            r.port_lo[0]
        } else {
            0
        };
        self.core.scanner.finished_dispatch = false;
        self.core.scanner.results_len = 0;
        self.core.scanner.running = true;

        TTOS_OK
    }

    fn scan_release_inner(&mut self, owner: u32, clear: bool) -> i32 {
        if owner == 0 || self.core.scanner.owner != owner {
            return TTOS_ERR_NOENT;
        }
        self.stop_scanner();
        if clear {
            self.core.scanner.clear_results();
            self.core.scanner.owner = 0;
        }
        TTOS_OK
    }
}

#[no_mangle]
pub extern "C" fn ttnet_scan_start(req: *const TtnetScanReq) -> i32 {
    ttnet_scan_acquire(TTNET_OWNER_SEC, req)
}

#[no_mangle]
pub extern "C" fn ttnet_scan_stop() {
    let _ = ttnet_scan_release(TTNET_OWNER_SEC, false);
}

#[no_mangle]
pub extern "C" fn ttnet_scan_status(out: *mut TtnetScanStatus) {
    if out.is_null() {
        return;
    }
    let st = unsafe { STATE.get_mut() };
    unsafe {
        *out = TtnetScanStatus {
            running: if st.core.scanner.running { 1 } else { 0 },
            _pad: [0; 3],
            probes_total: st.core.scanner.probes_total,
            probes_done: st.core.scanner.probes_done,
            open_count: st.core.scanner.open_count,
        };
    }
}

#[no_mangle]
pub extern "C" fn ttnet_scan_results(
    out: *mut TtnetScanResult,
    start: usize,
    max: usize,
) -> usize {
    if out.is_null() || max == 0 {
        return 0;
    }
    let st = unsafe { STATE.get_mut() };
    if start >= st.core.scanner.results_len {
        return 0;
    }
    let avail = st.core.scanner.results_len - start;
    let take = avail.min(max);
    let dst = unsafe { slice::from_raw_parts_mut(out, take) };
    dst.copy_from_slice(&st.core.scanner.results[start..start + take]);
    take
}

#[no_mangle]
pub extern "C" fn ttnet_cap_start(filter: *const TtnetCapFilter) {
    let _ = ttnet_cap_acquire(TTNET_OWNER_SEC, filter);
}

#[no_mangle]
pub extern "C" fn ttnet_cap_stop() {
    let _ = ttnet_cap_release(TTNET_OWNER_SEC, false);
}

#[no_mangle]
pub extern "C" fn ttnet_cap_running() -> bool {
    let st = unsafe { STATE.get_mut() };
    st.core.capture.is_running()
}

#[no_mangle]
pub extern "C" fn ttnet_cap_clear() {
    let st = unsafe { STATE.get_mut() };
    let owner = st.core.capture.owner();
    if owner == 0 || owner == TTNET_OWNER_SEC {
        st.core.capture.clear();
    }
}

#[no_mangle]
pub extern "C" fn ttnet_cap_list(out: *mut TtnetCapMeta, max: usize) -> usize {
    if out.is_null() || max == 0 {
        return 0;
    }
    let st = unsafe { STATE.get_mut() };
    let dst = unsafe { slice::from_raw_parts_mut(out, max) };
    st.core.capture.list(dst)
}

#[no_mangle]
pub extern "C" fn ttnet_cap_data(seq: u32, out: *mut u8, cap: usize) -> i32 {
    if out.is_null() && cap > 0 {
        return TTOS_ERR_INVAL;
    }
    let st = unsafe { STATE.get_mut() };
    let dst = if cap == 0 {
        &mut [][..]
    } else {
        unsafe { slice::from_raw_parts_mut(out, cap) }
    };
    st.core.capture.data(seq, dst)
}

// =========================================================================
// IPv4 Configuration (abi/kernel_rust.h A.5b, spec rev 7 §8.5)
// =========================================================================

impl NetState {
    fn abort_active_tcp_for_reconfig(&mut self) {
        if let Some(sockets) = self.sockets.as_mut() {
            let mut i = 0;
            while i < TTOS_NET_SOCK_MAX {
                if self.core.users[i].in_use && self.core.users[i].proto == TTOS_NET_TCP as u8 {
                    if let Some(psh) = self.core.users[i].pending_smol {
                        sockets.get_mut::<tcp::Socket>(psh).abort();
                        let _ = sockets.remove(psh);
                        unsafe { buffers::free_user_tcp(self.core.users[i].pending_pool) };
                        self.core.users[i].pending_smol = None;
                        self.core.users[i].pending_pool = 0;
                        self.core.users[i].pending_peer_addr = [0; 4];
                        self.core.users[i].pending_peer_port = 0;
                        self.core.users[i].pending_tcp_state = TTOS_TCP_CLOSED;
                    }
                    if matches!(
                        self.core.users[i].mode,
                        UserSockMode::Connected | UserSockMode::Connecting
                    ) {
                        if let Some(sh) = self.core.users[i].smol_handle {
                            sockets.get_mut::<tcp::Socket>(sh).abort();
                        }
                        self.core.users[i].tcp_state = TTOS_TCP_CLOSED;
                        self.core.users[i].mode = UserSockMode::Reset;
                    }
                }
                i += 1;
            }
            let mut c = 0;
            while c < MAX_CLOSING_SLOTS {
                if self.core.closing[c].in_use {
                    if let Some(sh) = self.core.closing[c].smol_handle {
                        sockets.get_mut::<tcp::Socket>(sh).abort();
                        let _ = sockets.remove(sh);
                        unsafe { buffers::free_user_tcp(self.core.closing[c].pool_idx) };
                    }
                    self.core.closing[c] = ClosingSlot::empty();
                }
                c += 1;
            }
        }
        self.stop_scanner();
    }

    fn apply_ipcfg_inner(&mut self, cfg: &TtnetIpcfg, mark_dirty_on_persist: bool) -> i32 {
        if let Err(e) = ipcfg::validate_ipcfg(cfg) {
            return e;
        }
        if !self.core.nic_present {
            return TTOS_ERR_NETDOWN;
        }

        // Normalize persisted snapshot if requested
        let make_saved = |c: &TtnetIpcfg| -> TtnetIpcfg {
            if c.mode == TTNET_IPCFG_STATIC {
                TtnetIpcfg {
                    mode: TTNET_IPCFG_STATIC,
                    prefix_len: c.prefix_len,
                    persist: 1,
                    source: TTNET_IPCFG_SRC_DB,
                    ip: c.ip,
                    gateway: c.gateway,
                    dns: c.dns,
                }
            } else {
                TtnetIpcfg {
                    mode: TTNET_IPCFG_DHCP,
                    prefix_len: 0,
                    persist: 1,
                    source: TTNET_IPCFG_SRC_DB,
                    ip: [0; 4],
                    gateway: [0; 4],
                    dns: [0; 4],
                }
            }
        };

        // Precedence: CMDLINE wins over DB (USER always overrides)
        if cfg.source == TTNET_IPCFG_SRC_DB && self.core.ipcfg_source == TTNET_IPCFG_SRC_CMDLINE {
            if cfg.persist == 1 {
                self.core.saved_ipcfg = Some(make_saved(cfg));
            }
            klog::log_str("TTOS_NET_STATIC skipped=db");
            return TTOS_OK;
        }

        self.abort_active_tcp_for_reconfig();

        let (Some(iface), Some(sockets)) = (self.iface.as_mut(), self.sockets.as_mut()) else {
            return TTOS_ERR_NETDOWN;
        };

        if cfg.mode == TTNET_IPCFG_STATIC {
            // Stop / remove DHCP socket
            if let Some(dhcp_h) = self.core.dhcp_handle.take() {
                let _ = sockets.remove(dhcp_h);
            }

            iface.update_ip_addrs(|addrs| {
                addrs.clear();
                let _ = addrs.push(IpCidr::Ipv4(Ipv4Cidr::new(
                    Ipv4Address::from(cfg.ip),
                    cfg.prefix_len,
                )));
            });

            if cfg.gateway != [0, 0, 0, 0] {
                let _ = iface
                    .routes_mut()
                    .add_default_ipv4_route(Ipv4Address::from(cfg.gateway));
            } else {
                iface.routes_mut().remove_default_ipv4_route();
            }

            if let Some(dns_h) = self.core.dns_handle {
                let dns_sock = sockets.get_mut::<dns::Socket>(dns_h);
                if cfg.dns != [0, 0, 0, 0] {
                    let srv = [IpAddress::Ipv4(Ipv4Address::from(cfg.dns))];
                    dns_sock.update_servers(&srv);
                } else {
                    dns_sock.update_servers(&[]);
                }
            }

            self.core.ip = cfg.ip;
            self.core.prefix_len = cfg.prefix_len;
            self.core.gateway = cfg.gateway;
            self.core.dns = cfg.dns;
            self.core.configured = true;
            self.core.dhcp_state = TTOS_NET_DHCP_STATIC;
            self.core.ipcfg_source = cfg.source;

            let mut lb = LogBuf::new();
            lb.push_str("TTOS_NET_STATIC ip=");
            lb.push_ipv4(cfg.ip);
            lb.push_str("/");
            lb.push_u32(cfg.prefix_len as u32);
            lb.push_str(" gw=");
            lb.push_ipv4(cfg.gateway);
            lb.push_str(" dns=");
            lb.push_ipv4(cfg.dns);
            klog::log_bytes(lb.as_bytes());
        } else {
            // DHCP mode
            iface.update_ip_addrs(|addrs| addrs.clear());
            iface.routes_mut().remove_default_ipv4_route();
            if let Some(dns_h) = self.core.dns_handle {
                sockets.get_mut::<dns::Socket>(dns_h).update_servers(&[]);
            }

            if let Some(dhcp_h) = self.core.dhcp_handle {
                sockets.get_mut::<dhcpv4::Socket>(dhcp_h).reset();
            } else {
                let dhcp_h = sockets.add(dhcpv4::Socket::new());
                self.core.dhcp_handle = Some(dhcp_h);
            }

            self.core.ip = [0; 4];
            self.core.prefix_len = 0;
            self.core.gateway = [0; 4];
            self.core.dns = [0; 4];
            self.core.configured = false;
            self.core.dhcp_state = TTOS_NET_DHCP_RUNNING;
            self.core.ipcfg_source = cfg.source;

            klog::log_str("TTOS_NET_STATIC mode=dhcp");
        }

        if cfg.persist == 1 {
            self.core.saved_ipcfg = Some(make_saved(cfg));
            if mark_dirty_on_persist {
                sandbox::mark_db_dirty();
            }
        }

        TTOS_OK
    }
}

#[no_mangle]
pub extern "C" fn ttnet_set_ipcfg(cfg: *const TtnetIpcfg) -> i32 {
    if cfg.is_null() {
        return TTOS_ERR_INVAL;
    }
    let c = unsafe { *cfg };
    let st = unsafe { STATE.get_mut() };
    st.apply_ipcfg_inner(&c, true)
}

#[no_mangle]
pub extern "C" fn ttnet_get_ipcfg(out: *mut TtnetIpcfg) {
    if out.is_null() {
        return;
    }
    let st = unsafe { STATE.get_mut() };
    let mode = if st.core.dhcp_state == TTOS_NET_DHCP_STATIC {
        TTNET_IPCFG_STATIC
    } else {
        TTNET_IPCFG_DHCP
    };
    let info = TtnetIpcfg {
        mode,
        prefix_len: st.core.prefix_len,
        persist: if st.core.saved_ipcfg.is_some() { 1 } else { 0 },
        source: st.core.ipcfg_source,
        ip: st.core.ip,
        gateway: st.core.gateway,
        dns: st.core.dns,
    };
    unsafe {
        *out = info;
    }
}

// =========================================================================
// Ring-3 Network Tools & Socket Readiness (abi/kernel_rust.h A.5c, rev 9)
// =========================================================================

#[no_mangle]
pub extern "C" fn ttnet_sock_poll(pid: u32, h: i32) -> i32 {
    let st = unsafe { STATE.get_mut() };
    st.sock_poll_inner(pid, h)
}

#[no_mangle]
pub extern "C" fn ttnet_cap_acquire(owner: u32, filter: *const TtnetCapFilter) -> i32 {
    let f = if filter.is_null() {
        None
    } else {
        Some(unsafe { *filter })
    };
    let st = unsafe { STATE.get_mut() };
    st.core.capture.acquire(owner, f)
}

#[no_mangle]
pub extern "C" fn ttnet_cap_release(owner: u32, clear: bool) -> i32 {
    let st = unsafe { STATE.get_mut() };
    st.core.capture.release(owner, clear)
}

#[no_mangle]
pub extern "C" fn ttnet_cap_owner() -> u32 {
    let st = unsafe { STATE.get_mut() };
    st.core.capture.owner()
}

#[no_mangle]
pub extern "C" fn ttnet_scan_acquire(owner: u32, req: *const TtnetScanReq) -> i32 {
    if owner == 0 || req.is_null() {
        return TTOS_ERR_INVAL;
    }
    let r = unsafe { *req };
    let st = unsafe { STATE.get_mut() };
    st.scan_acquire_inner(owner, r)
}

#[no_mangle]
pub extern "C" fn ttnet_scan_release(owner: u32, clear: bool) -> i32 {
    let st = unsafe { STATE.get_mut() };
    st.scan_release_inner(owner, clear)
}

#[no_mangle]
pub extern "C" fn ttnet_scan_owner() -> u32 {
    let st = unsafe { STATE.get_mut() };
    st.core.scanner.owner
}

// =========================================================================
// Crate-Internal Hooks for sandbox.db & Zero-Trace Wipe
// =========================================================================

pub fn count_persistent_rules() -> u32 {
    let st = unsafe { STATE.get_mut() };
    st.core.fw.count_persistent()
}

pub fn list_persistent_rules(out: &mut [TtnetFwRule]) -> usize {
    let st = unsafe { STATE.get_mut() };
    st.core.fw.list_persistent(out)
}

pub fn add_rule_from_db(raw: &TtnetFwRule) {
    let st = unsafe { STATE.get_mut() };
    let mut r = *raw;
    r.flags = TTNET_FW_F_PERSIST;
    let _ = st.core.fw.add_rule(&r);
}

pub fn has_saved_ipcfg() -> bool {
    let st = unsafe { STATE.get_mut() };
    st.core.saved_ipcfg.is_some()
}

pub fn get_saved_ipcfg() -> Option<TtnetIpcfg> {
    let st = unsafe { STATE.get_mut() };
    st.core.saved_ipcfg
}

pub fn apply_db_ipcfg(cfg: &TtnetIpcfg) {
    let st = unsafe { STATE.get_mut() };
    let mut norm = *cfg;
    norm.persist = 1;
    norm.source = TTNET_IPCFG_SRC_DB;
    if st.core.nic_present {
        let _ = st.apply_ipcfg_inner(&norm, false);
    } else {
        st.core.saved_ipcfg = Some(norm);
    }
}

/// Zero-trace wipe of all net_sec state & buffers without stack temporaries (spec rev 7 §8.11).
pub fn wipe() {
    let st = unsafe { STATE.get_mut() };
    st.sockets = None;
    st.iface = None;

    unsafe {
        buffers::wipe();
    }

    zero_bytes(&mut st.rx_buf);
    zero_bytes(&mut st.tx_buf);

    st.core.capture.wipe();
    st.core.fw.wipe();

    // Scanner results, request & probes
    st.core.scanner.clear_results();
    let mut sp = 0;
    while sp < MAX_SCAN_PARALLEL {
        unsafe {
            zero_raw(
                (&mut st.core.scanner.probes[sp]) as *mut ScanProbe as *mut u8,
                core::mem::size_of::<ScanProbe>(),
            );
        }
        st.core.scanner.probes[sp].phase = ScanProbePhase::Idle;
        sp += 1;
    }
    st.core.scanner.running = false;
    st.core.scanner.owner = 0;

    // User, closing, ping, DNS slots
    let mut u = 0;
    while u < TTOS_NET_SOCK_MAX {
        unsafe {
            zero_raw(
                (&mut st.core.users[u]) as *mut UserSlot as *mut u8,
                core::mem::size_of::<UserSlot>(),
            );
        }
        st.core.users[u].in_use = false;
        st.core.users[u].smol_handle = None;
        st.core.users[u].pending_smol = None;
        u += 1;
    }
    let mut c = 0;
    while c < MAX_CLOSING_SLOTS {
        unsafe {
            zero_raw(
                (&mut st.core.closing[c]) as *mut ClosingSlot as *mut u8,
                core::mem::size_of::<ClosingSlot>(),
            );
        }
        st.core.closing[c].in_use = false;
        st.core.closing[c].smol_handle = None;
        c += 1;
    }
    let mut p = 0;
    while p < MAX_PING_OWNERS {
        st.core.pings[p] = PingEntry::empty();
        p += 1;
    }
    let mut d = 0;
    while d < MAX_DNS_OWNERS {
        st.core.dns_owners[d] = DnsOwnerEntry::empty();
        d += 1;
    }

    zero_bytes(&mut st.core.mac);
    zero_bytes(&mut st.core.nic_name);
    zero_bytes(&mut st.core.ip);
    zero_bytes(&mut st.core.gateway);
    zero_bytes(&mut st.core.dns);
    if let Some(ref mut saved) = st.core.saved_ipcfg {
        unsafe {
            zero_raw(
                saved as *mut TtnetIpcfg as *mut u8,
                core::mem::size_of::<TtnetIpcfg>(),
            );
        }
    }
    st.core.saved_ipcfg = None;
    st.core.nic_present = false;
    st.core.configured = false;
    st.core.dhcp_state = TTOS_NET_DHCP_OFF;
    st.core.prefix_len = 0;
    st.core.ipcfg_source = TTNET_IPCFG_SRC_USER;
    st.core.dhcp_handle = None;
    st.core.dns_handle = None;
    st.core.ping_icmp_handle = None;
    st.core.scan_icmp_handle = None;
}
