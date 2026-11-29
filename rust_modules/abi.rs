// TTOS 1.0 - Shared Rust ABI definitions
// Single source of truth in Rust for kernel/include/ttos/abi/{types,fs,caps,net,kernel_rust}.h.

use core::cell::UnsafeCell;
use core::mem::{offset_of, size_of};
use core::sync::atomic::{compiler_fence, Ordering};

// =========================================================================
// Status & Error Codes (abi/types.h)
// =========================================================================

pub const TTOS_OK: i32 = 0;
pub const TTOS_ERR_PERM: i32 = -1;
pub const TTOS_ERR_NOENT: i32 = -2;
pub const TTOS_ERR_EXIST: i32 = -3;
pub const TTOS_ERR_NOTDIR: i32 = -4;
pub const TTOS_ERR_ISDIR: i32 = -5;
pub const TTOS_ERR_NOSPC: i32 = -6;
pub const TTOS_ERR_LOCKED: i32 = -7;
pub const TTOS_ERR_ROFS: i32 = -8;
pub const TTOS_ERR_INVAL: i32 = -9;
pub const TTOS_ERR_TOOBIG: i32 = -10;
pub const TTOS_ERR_NOTEMPTY: i32 = -11;
pub const TTOS_ERR_IO: i32 = -12;
pub const TTOS_ERR_NOMEM: i32 = -13;
pub const TTOS_ERR_BADF: i32 = -14;
pub const TTOS_ERR_FAULT: i32 = -15;
pub const TTOS_ERR_NOSYS: i32 = -16;
pub const TTOS_ERR_SRCH: i32 = -17;
pub const TTOS_ERR_LIMIT: i32 = -18;
pub const TTOS_ERR_AGAIN: i32 = -19;
pub const TTOS_ERR_TIMEOUT: i32 = -20;
pub const TTOS_ERR_NOEXEC: i32 = -21;
pub const TTOS_ERR_NAMETOOLONG: i32 = -22;
pub const TTOS_ERR_NETDOWN: i32 = -23;
pub const TTOS_ERR_CONNREFUSED: i32 = -24;
pub const TTOS_ERR_CONNRESET: i32 = -25;
pub const TTOS_ERR_NOTCONN: i32 = -26;
pub const TTOS_ERR_ADDRINUSE: i32 = -27;
pub const TTOS_ERR_UNREACH: i32 = -28;
pub const TTOS_ERR_BLOCKED: i32 = -29;

// =========================================================================
// Path & File Limits (abi/types.h)
// =========================================================================

pub const TTOS_PATH_MAX: usize = 256;
pub const TTOS_NAME_MAX: usize = 63;
pub const TTOS_FILE_MAX: usize = 48 * 1024;

// =========================================================================
// Capabilities & Sandbox Constants (abi/caps.h)
// =========================================================================

pub const TTOS_CAP_CONSOLE: u64 = 1u64 << 0;
pub const TTOS_CAP_GUI: u64 = 1u64 << 1;
pub const TTOS_CAP_FS_READ: u64 = 1u64 << 2;
pub const TTOS_CAP_FS_WRITE: u64 = 1u64 << 3;
pub const TTOS_CAP_FS_SYSTEM: u64 = 1u64 << 4;
pub const TTOS_CAP_PROC: u64 = 1u64 << 5;
pub const TTOS_CAP_SYSINFO: u64 = 1u64 << 6;
pub const TTOS_CAP_NET: u64 = 1u64 << 7;
pub const TTOS_CAP_VAULT: u64 = 1u64 << 8;

pub const TTOS_CAP_ALL_DEFINED: u64 = 0x1FF;
pub const TTOS_CAP_AUTO_GRANT: u64 = TTOS_CAP_CONSOLE | TTOS_CAP_GUI | TTOS_CAP_SYSINFO;

pub const TTSB_ALLOW: i32 = 0;
pub const TTSB_DENY: i32 = 1;
pub const TTSB_ASK: i32 = 2;

pub const TTOS_PROMPT_TIMEOUT_MS: u32 = 30_000;

// =========================================================================
// File Types & Permission Flags (abi/fs.h)
// =========================================================================

pub const TTOS_FT_NONE: u8 = 0;
pub const TTOS_FT_FILE: u8 = 1;
pub const TTOS_FT_DIR: u8 = 2;
pub const TTOS_FT_LINK: u8 = 3;
pub const TTOS_FT_APP: u8 = 4;

pub const TTOS_PERM_SYSTEM_ONLY: u32 = 0x0001;
pub const TTOS_PERM_USER_READ: u32 = 0x0002;
pub const TTOS_PERM_USER_WRITE: u32 = 0x0004;
pub const TTOS_PERM_VAULT_ENC: u32 = 0x0008;

// =========================================================================
// Network ABI Constants (abi/net.h)
// =========================================================================

pub const TTOS_NET_TCP: u32 = 1;
pub const TTOS_NET_UDP: u32 = 2;
pub const TTOS_NET_ICMP: u32 = 3;

pub const TTOS_NET_SOCK_MAX_PROC: usize = 8;
pub const TTOS_NET_SOCK_MAX: usize = 16;
pub const TTOS_NET_IO_MAX: usize = 8192;
pub const TTOS_NET_UDP_MAX: usize = 1472;
pub const TTOS_NET_CONN_MAX: usize = 32;
pub const TTOS_NET_NAME_MAX: usize = 253;
pub const TTOS_NET_EPHEMERAL_LO: u16 = 49152;
pub const TTOS_AI_PROMPT_MAX: usize = 4096;
pub const TTOS_AI_ANSWER_MAX: usize = 16384;

pub const TTOS_NET_NOWAIT: i64 = 0;
pub const TTOS_NET_FOREVER: i64 = -1;
pub const TTOS_NET_TIMEOUT_MAX: i64 = 600_000;

pub const TTOS_NET_KILL_ON: u32 = 1;

pub const TTOS_TCP_CLOSED: u8 = 0;
pub const TTOS_TCP_LISTEN: u8 = 1;
pub const TTOS_TCP_SYN_SENT: u8 = 2;
pub const TTOS_TCP_SYN_RECEIVED: u8 = 3;
pub const TTOS_TCP_ESTABLISHED: u8 = 4;
pub const TTOS_TCP_FIN_WAIT_1: u8 = 5;
pub const TTOS_TCP_FIN_WAIT_2: u8 = 6;
pub const TTOS_TCP_CLOSE_WAIT: u8 = 7;
pub const TTOS_TCP_CLOSING: u8 = 8;
pub const TTOS_TCP_LAST_ACK: u8 = 9;
pub const TTOS_TCP_TIME_WAIT: u8 = 10;

pub const TTOS_NET_DHCP_OFF: u8 = 0;
pub const TTOS_NET_DHCP_RUNNING: u8 = 1;
pub const TTOS_NET_DHCP_BOUND: u8 = 2;

// =========================================================================
// Kernel-Internal Network, Firewall, Scanner, Capture & AI Constants (abi/kernel_rust.h)
// =========================================================================

pub const TTNET_DIR_IN: u8 = 1;
pub const TTNET_DIR_OUT: u8 = 2;
pub const TTNET_FW_ALLOW: u8 = 1;
pub const TTNET_FW_BLOCK: u8 = 2;
pub const TTNET_FW_RULES_MAX: usize = 32;
pub const TTNET_FW_EVENTS_MAX: usize = 32;
pub const TTNET_PROTO_ARP: u8 = 4;
pub const TTNET_PROTO_OTHER: u8 = 5;
pub const TTNET_REASON_IN_DEFAULT: u8 = 1;
pub const TTNET_REASON_IN_NOSOCK: u8 = 2;
pub const TTNET_REASON_ICMP_IN: u8 = 3;
pub const TTNET_REASON_OUT_RULE: u8 = 4;
pub const TTNET_REASON_KILLSWITCH: u8 = 5;
pub const TTNET_SCAN_TCP: u8 = 1;
pub const TTNET_SCAN_PING: u8 = 2;
pub const TTNET_SCAN_RESULTS_MAX: usize = 256;
pub const TTNET_SCAN_PROBES_MAX: u32 = 16384;
pub const TTNET_PROBE_OPEN: u8 = 1;
pub const TTNET_PROBE_CLOSED: u8 = 2;
pub const TTNET_PROBE_FILTERED: u8 = 3;
pub const TTNET_PROBE_UP: u8 = 4;
pub const TTNET_CAP_RING: usize = 64;
pub const TTNET_CAP_SNAPLEN: usize = 1514;
pub const TTNET_OWNER_TERM: u32 = 0x8000_0001;
pub const TTNET_OWNER_SEC: u32 = 0x8000_0002;
pub const TTNET_OWNER_AI: u32 = 0x8000_0003;

pub const TTAI_STATE_NONE: i32 = 0;
pub const TTAI_STATE_WAITING: i32 = 1;
pub const TTAI_STATE_CONNECTED: i32 = 2;
pub const TTAI_STATE_BLOCKED: i32 = 3;
pub const TTAI_REQ_RUNNING: i32 = 0;
pub const TTAI_REQ_DONE: i32 = 1;
pub const TTAI_REQ_ERROR: i32 = 2;

// =========================================================================
// Shared FFI Structs (abi/net.h & abi/kernel_rust.h)
// =========================================================================

#[repr(C)]
#[derive(Clone, Copy)]
pub struct TtfsStats {
    pub total_blocks: u64,
    pub used_blocks: u64,
    pub free_blocks: u64,
    pub inode_count: u64,
    pub used_inodes: u64,
    pub verified_reads: u64,
    pub encrypted_writes: u64,
    pub stealth_mode: bool,
    pub unlocked: bool,
    pub _pad: [u8; 6],
}

#[repr(C)]
#[derive(Clone, Copy)]
pub struct TtfsNode {
    pub inode_id: u64,
    pub parent_id: u64,
    pub file_type: u8,
    pub _pad: [u8; 3],
    pub permissions: u32,
    pub size_bytes: u64,
    pub name: [u8; 64],
}

#[repr(C)]
#[derive(Clone, Copy)]
pub struct TtosSockaddr {
    pub addr: [u8; 4],
    pub port: u16,
    pub _pad: u16,
}

#[repr(C)]
#[derive(Clone, Copy)]
pub struct TtosNetInfo {
    pub present: u8,
    pub link_up: u8,
    pub configured: u8,
    pub killswitch: u8,
    pub mac: [u8; 6],
    pub prefix_len: u8,
    pub dhcp_state: u8,
    pub ip: [u8; 4],
    pub gateway: [u8; 4],
    pub dns: [u8; 4],
    pub active_conns: u32,
    pub _pad0: u32,
    pub rx_packets: u64,
    pub tx_packets: u64,
    pub rx_bytes: u64,
    pub tx_bytes: u64,
    pub in_blocked: u64,
    pub out_blocked: u64,
    pub rx_rate: u32,
    pub tx_rate: u32,
    pub last_block_ms: u64,
    pub nic: [u8; 16],
}

#[repr(C)]
#[derive(Clone, Copy)]
pub struct TtosNetConn {
    pub id: u32,
    pub pid: u32,
    pub proto: u8,
    pub state: u8,
    pub local_port: u16,
    pub remote_addr: [u8; 4],
    pub remote_port: u16,
    pub _pad0: u16,
    pub _pad1: u32,
    pub rx_bytes: u64,
    pub tx_bytes: u64,
    pub app: [u8; 32],
}

#[repr(C)]
#[derive(Clone, Copy)]
pub struct TtnetFwRule {
    pub id: u32,
    pub dir: u8,
    pub action: u8,
    pub proto: u8,
    pub _pad0: u8,
    pub port: u16,
    pub _pad1: u16,
    pub pid: u32,
    pub app: [u8; 32],
    pub hits: u64,
}

#[repr(C)]
#[derive(Clone, Copy)]
pub struct TtnetFwEvent {
    pub time_ms: u64,
    pub dir: u8,
    pub proto: u8,
    pub reason: u8,
    pub _pad: u8,
    pub remote_addr: [u8; 4],
    pub remote_port: u16,
    pub local_port: u16,
    pub pid: u32,
    pub app: [u8; 32],
}

#[repr(C)]
#[derive(Clone, Copy)]
pub struct TtnetScanReq {
    pub first_addr: [u8; 4],
    pub host_count: u16,
    pub mode: u8,
    pub parallel: u8,
    pub timeout_ms: u16,
    pub range_count: u8,
    pub grab_banner: u8,
    pub port_lo: [u16; 8],
    pub port_hi: [u16; 8],
}

#[repr(C)]
#[derive(Clone, Copy)]
pub struct TtnetScanStatus {
    pub running: u8,
    pub _pad: [u8; 3],
    pub probes_total: u32,
    pub probes_done: u32,
    pub open_count: u32,
}

#[repr(C)]
#[derive(Clone, Copy)]
pub struct TtnetScanResult {
    pub addr: [u8; 4],
    pub port: u16,
    pub state: u8,
    pub banner_len: u8,
    pub rtt_ms: u32,
    pub banner: [u8; 64],
}

#[repr(C)]
#[derive(Clone, Copy)]
pub struct TtnetCapFilter {
    pub proto: u8,
    pub has_addr: u8,
    pub port: u16,
    pub addr: [u8; 4],
}

#[repr(C)]
#[derive(Clone, Copy)]
pub struct TtnetCapMeta {
    pub seq: u32,
    pub len: u32,
    pub time_ms: u64,
    pub dir: u8,
    pub proto: u8,
    pub verdict: u8,
    pub _pad: u8,
    pub src_addr: [u8; 4],
    pub dst_addr: [u8; 4],
    pub src_port: u16,
    pub dst_port: u16,
}

// Compile-time ABI layout verification (size and field offsets)
const _: () = {
    assert!(size_of::<TtfsStats>() == 64);
    assert!(offset_of!(TtfsStats, total_blocks) == 0);
    assert!(offset_of!(TtfsStats, used_blocks) == 8);
    assert!(offset_of!(TtfsStats, free_blocks) == 16);
    assert!(offset_of!(TtfsStats, inode_count) == 24);
    assert!(offset_of!(TtfsStats, used_inodes) == 32);
    assert!(offset_of!(TtfsStats, verified_reads) == 40);
    assert!(offset_of!(TtfsStats, encrypted_writes) == 48);
    assert!(offset_of!(TtfsStats, stealth_mode) == 56);
    assert!(offset_of!(TtfsStats, unlocked) == 57);
    assert!(offset_of!(TtfsStats, _pad) == 58);

    assert!(size_of::<TtfsNode>() == 96);
    assert!(offset_of!(TtfsNode, inode_id) == 0);
    assert!(offset_of!(TtfsNode, parent_id) == 8);
    assert!(offset_of!(TtfsNode, file_type) == 16);
    assert!(offset_of!(TtfsNode, _pad) == 17);
    assert!(offset_of!(TtfsNode, permissions) == 20);
    assert!(offset_of!(TtfsNode, size_bytes) == 24);
    assert!(offset_of!(TtfsNode, name) == 32);

    assert!(size_of::<TtosSockaddr>() == 8);
    assert!(offset_of!(TtosSockaddr, addr) == 0);
    assert!(offset_of!(TtosSockaddr, port) == 4);
    assert!(offset_of!(TtosSockaddr, _pad) == 6);

    assert!(size_of::<TtosNetInfo>() == 112);
    assert!(offset_of!(TtosNetInfo, present) == 0);
    assert!(offset_of!(TtosNetInfo, mac) == 4);
    assert!(offset_of!(TtosNetInfo, ip) == 12);
    assert!(offset_of!(TtosNetInfo, active_conns) == 24);
    assert!(offset_of!(TtosNetInfo, rx_packets) == 32);
    assert!(offset_of!(TtosNetInfo, rx_rate) == 80);
    assert!(offset_of!(TtosNetInfo, last_block_ms) == 88);
    assert!(offset_of!(TtosNetInfo, nic) == 96);

    assert!(size_of::<TtosNetConn>() == 72);
    assert!(offset_of!(TtosNetConn, id) == 0);
    assert!(offset_of!(TtosNetConn, pid) == 4);
    assert!(offset_of!(TtosNetConn, proto) == 8);
    assert!(offset_of!(TtosNetConn, local_port) == 10);
    assert!(offset_of!(TtosNetConn, remote_addr) == 12);
    assert!(offset_of!(TtosNetConn, remote_port) == 16);
    assert!(offset_of!(TtosNetConn, rx_bytes) == 24);
    assert!(offset_of!(TtosNetConn, tx_bytes) == 32);
    assert!(offset_of!(TtosNetConn, app) == 40);

    assert!(size_of::<TtnetFwRule>() == 56);
    assert!(offset_of!(TtnetFwRule, id) == 0);
    assert!(offset_of!(TtnetFwRule, port) == 8);
    assert!(offset_of!(TtnetFwRule, pid) == 12);
    assert!(offset_of!(TtnetFwRule, app) == 16);
    assert!(offset_of!(TtnetFwRule, hits) == 48);

    assert!(size_of::<TtnetFwEvent>() == 56);
    assert!(offset_of!(TtnetFwEvent, time_ms) == 0);
    assert!(offset_of!(TtnetFwEvent, dir) == 8);
    assert!(offset_of!(TtnetFwEvent, remote_addr) == 12);
    assert!(offset_of!(TtnetFwEvent, remote_port) == 16);
    assert!(offset_of!(TtnetFwEvent, local_port) == 18);
    assert!(offset_of!(TtnetFwEvent, pid) == 20);
    assert!(offset_of!(TtnetFwEvent, app) == 24);

    assert!(size_of::<TtnetScanReq>() == 44);
    assert!(offset_of!(TtnetScanReq, first_addr) == 0);
    assert!(offset_of!(TtnetScanReq, host_count) == 4);
    assert!(offset_of!(TtnetScanReq, timeout_ms) == 8);
    assert!(offset_of!(TtnetScanReq, port_lo) == 12);
    assert!(offset_of!(TtnetScanReq, port_hi) == 28);

    assert!(size_of::<TtnetScanStatus>() == 16);
    assert!(offset_of!(TtnetScanStatus, probes_total) == 4);
    assert!(offset_of!(TtnetScanStatus, probes_done) == 8);
    assert!(offset_of!(TtnetScanStatus, open_count) == 12);

    assert!(size_of::<TtnetScanResult>() == 76);
    assert!(offset_of!(TtnetScanResult, addr) == 0);
    assert!(offset_of!(TtnetScanResult, port) == 4);
    assert!(offset_of!(TtnetScanResult, rtt_ms) == 8);
    assert!(offset_of!(TtnetScanResult, banner) == 12);

    assert!(size_of::<TtnetCapFilter>() == 8);
    assert!(offset_of!(TtnetCapFilter, proto) == 0);
    assert!(offset_of!(TtnetCapFilter, port) == 2);
    assert!(offset_of!(TtnetCapFilter, addr) == 4);

    assert!(size_of::<TtnetCapMeta>() == 32);
    assert!(offset_of!(TtnetCapMeta, seq) == 0);
    assert!(offset_of!(TtnetCapMeta, len) == 4);
    assert!(offset_of!(TtnetCapMeta, time_ms) == 8);
    assert!(offset_of!(TtnetCapMeta, dir) == 16);
    assert!(offset_of!(TtnetCapMeta, src_addr) == 20);
    assert!(offset_of!(TtnetCapMeta, dst_addr) == 24);
    assert!(offset_of!(TtnetCapMeta, src_port) == 28);
    assert!(offset_of!(TtnetCapMeta, dst_port) == 30);
};

// =========================================================================
// Single-CPU Kernel State Container & Secure Zeroing (Rule R11)
// =========================================================================

pub struct SyncCell<T>(UnsafeCell<T>);

// Safety: TTOS is single-CPU with strict mutual exclusion between pid 0
// and Ring-3 syscalls (spec §4.3 E5, E13); IRQ handlers never call into Rust.
unsafe impl<T> Sync for SyncCell<T> {}

impl<T> SyncCell<T> {
    pub const fn new(val: T) -> Self {
        Self(UnsafeCell::new(val))
    }

    #[inline]
    pub unsafe fn get_mut(&self) -> &mut T {
        &mut *self.0.get()
    }
}

/// Overwrites sensitive key material with zeros using volatile writes so the
/// compiler cannot elide the wipe (spec §8.1 R11).
#[inline(never)]
pub fn zero_bytes(buf: &mut [u8]) {
    for byte in buf.iter_mut() {
        unsafe {
            core::ptr::write_volatile(byte, 0);
        }
    }
    compiler_fence(Ordering::SeqCst);
}
