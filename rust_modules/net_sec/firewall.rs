// TTOS 1.0 - Kernel Firewall Policy Engine (spec rev 6 §9.7, §9.8)
// Inbound: 13-step Default-Deny stealth filter.
// Outbound: insertion-ordered rules per app/pid/proto/port.

use crate::abi::{
    zero_raw, TtnetFwEvent, TtnetFwRule, TTNET_DIR_IN, TTNET_DIR_OUT, TTNET_FW_ALLOW,
    TTNET_FW_BLOCK, TTNET_FW_EVENTS_MAX, TTNET_FW_F_PERSIST, TTNET_FW_RULES_MAX,
    TTNET_REASON_ICMP_IN, TTNET_REASON_IN_DEFAULT, TTNET_REASON_IN_NOSOCK,
    TTNET_REASON_KILLSWITCH, TTNET_REASON_OUT_RULE, TTOS_ERR_BLOCKED, TTOS_ERR_EXIST,
    TTOS_ERR_INVAL, TTOS_ERR_LIMIT, TTOS_ERR_NOENT, TTOS_NET_ICMP, TTOS_NET_TCP, TTOS_NET_UDP,
    TTOS_OK,
};
use crate::net_sec::parse::{FrameKind, ParsedFrame, IP_PROTO_ICMP, IP_PROTO_TCP, IP_PROTO_UDP, TCP_FLAG_ACK, TCP_FLAG_SYN};

pub const FW_LOG_THROTTLE_MS: u64 = 500;

#[derive(Clone, Copy, Debug)]
pub struct SockOwnerInfo {
    pub pid: u32,
    pub app: [u8; 32],
}

/// Callback interface allowing the firewall to query live socket state (and enabling pure host tests).
pub trait SocketLookup {
    /// True if a non-Listen TCP socket matches `(src_ip, src_port, dst_ip, dst_port)`.
    fn tcp_matches_established_flow(
        &self,
        src_ip: [u8; 4],
        src_port: u16,
        dst_ip: [u8; 4],
        dst_port: u16,
    ) -> bool;

    /// Returns owner info if a TCP Listen socket is actively accepting on `local_port`
    /// (i.e. listening and does NOT already have a pending accepted connection).
    fn tcp_listener_accepting(&self, local_port: u16) -> Option<SockOwnerInfo>;

    /// True if UDP packet is destined to a kernel-owned socket (DHCP port 68, or pending DNS reply).
    fn udp_is_kernel_socket(&self, src_ip: [u8; 4], src_port: u16, dst_port: u16) -> bool;

    /// Returns owner info + whether `(src_ip, src_port)` is in recent/default peers for a user UDP socket bound to `local_port`.
    fn udp_user_socket_info(
        &self,
        local_port: u16,
        src_ip: [u8; 4],
        src_port: u16,
        now_ms: u64,
    ) -> Option<(SockOwnerInfo, bool)>;
}

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum InboundDecision {
    Allow,
    /// Dropped and counted (`reason` != 0) or dropped silently (`reason` == 0).
    Drop {
        reason: u8,
        log_event: bool,
    },
}

#[derive(Clone, Copy)]
pub struct FwLogRequest {
    pub dir: u8,
    pub proto: u8,
    pub remote_addr: [u8; 4],
    pub remote_port: u16,
    pub local_port: u16,
    pub pid: u32,
    pub app: [u8; 32],
    pub reason: u8,
}

pub struct Firewall {
    rules: [Option<TtnetFwRule>; TTNET_FW_RULES_MAX],
    rule_count: usize,
    next_rule_id: u32,

    events: [TtnetFwEvent; TTNET_FW_EVENTS_MAX],
    event_head: usize, // next write index
    event_count: usize,

    pub in_blocked: u64,
    pub out_blocked: u64,
    pub last_block_ms: u64,

    ks_event_logged: bool,
    last_fw_log_ms: u64,
    has_fw_logged: bool,
}

impl Firewall {
    pub const fn new() -> Self {
        Self {
            rules: [None; TTNET_FW_RULES_MAX],
            rule_count: 0,
            next_rule_id: 1,
            events: [empty_event(); TTNET_FW_EVENTS_MAX],
            event_head: 0,
            event_count: 0,
            in_blocked: 0,
            out_blocked: 0,
            last_block_ms: 0,
            ks_event_logged: false,
            last_fw_log_ms: 0,
            has_fw_logged: false,
        }
    }

    pub fn reset(&mut self) {
        let mut i = 0;
        while i < TTNET_FW_RULES_MAX {
            self.rules[i] = None;
            i += 1;
        }
        self.rule_count = 0;
        self.next_rule_id = 1;
        let mut j = 0;
        while j < TTNET_FW_EVENTS_MAX {
            self.events[j] = empty_event();
            j += 1;
        }
        self.event_head = 0;
        self.event_count = 0;
        self.in_blocked = 0;
        self.out_blocked = 0;
        self.last_block_ms = 0;
        self.ks_event_logged = false;
        self.last_fw_log_ms = 0;
        self.has_fw_logged = false;
    }

    pub fn wipe(&mut self) {
        let mut i = 0;
        while i < TTNET_FW_RULES_MAX {
            unsafe {
                zero_raw(
                    (&mut self.rules[i]) as *mut Option<TtnetFwRule> as *mut u8,
                    core::mem::size_of::<Option<TtnetFwRule>>(),
                );
            }
            self.rules[i] = None;
            i += 1;
        }
        let mut j = 0;
        while j < TTNET_FW_EVENTS_MAX {
            unsafe {
                zero_raw(
                    (&mut self.events[j]) as *mut TtnetFwEvent as *mut u8,
                    core::mem::size_of::<TtnetFwEvent>(),
                );
            }
            j += 1;
        }
        self.rule_count = 0;
        self.next_rule_id = 1;
        self.event_head = 0;
        self.event_count = 0;
        self.in_blocked = 0;
        self.out_blocked = 0;
        self.last_block_ms = 0;
        self.ks_event_logged = false;
        self.last_fw_log_ms = 0;
        self.has_fw_logged = false;
    }

    pub fn on_killswitch_activated(&mut self) {
        self.ks_event_logged = false;
    }

    fn push_event(&mut self, ev: TtnetFwEvent) {
        self.events[self.event_head] = ev;
        self.event_head = (self.event_head + 1) % TTNET_FW_EVENTS_MAX;
        if self.event_count < TTNET_FW_EVENTS_MAX {
            self.event_count += 1;
        }
    }

    fn should_emit_log(&mut self, now_ms: u64) -> bool {
        if !self.has_fw_logged || now_ms.saturating_sub(self.last_fw_log_ms) >= FW_LOG_THROTTLE_MS {
            self.last_fw_log_ms = now_ms;
            self.has_fw_logged = true;
            true
        } else {
            false
        }
    }

    /// Evaluates inbound Ethernet frame strictly following the 13-step table in spec rev 6 §9.7.
    /// Returns `(decision, optional throttled log request)`.
    pub fn check_inbound<L: SocketLookup>(
        &mut self,
        parsed: &ParsedFrame,
        killswitch: bool,
        now_ms: u64,
        lookup: &L,
    ) -> (InboundDecision, Option<FwLogRequest>) {
        // Step 1: Kill-Switch active
        if killswitch {
            self.in_blocked = self.in_blocked.wrapping_add(1);
            self.last_block_ms = now_ms;
            if !self.ks_event_logged {
                self.ks_event_logged = true;
                let proto = match parsed.kind {
                    FrameKind::Tcp { .. } => TTOS_NET_TCP as u8,
                    FrameKind::Udp { .. } => TTOS_NET_UDP as u8,
                    FrameKind::Icmp { .. } => TTOS_NET_ICMP as u8,
                    _ => 0,
                };
                self.push_event(TtnetFwEvent {
                    time_ms: now_ms,
                    dir: TTNET_DIR_IN,
                    proto,
                    reason: TTNET_REASON_KILLSWITCH,
                    _pad: 0,
                    remote_addr: parsed.src_addr,
                    remote_port: parsed.src_port,
                    local_port: parsed.dst_port,
                    pid: 0,
                    app: [0; 32],
                });
            }
            return (
                InboundDecision::Drop {
                    reason: TTNET_REASON_KILLSWITCH,
                    log_event: false,
                },
                None,
            );
        }

        // Step 2: ARP -> Allow
        if matches!(parsed.kind, FrameKind::Arp { .. }) {
            return (InboundDecision::Allow, None);
        }

        // Step 3: Neither IPv4 nor ARP, or malformed IPv4, or IP fragment
        match parsed.kind {
            FrameKind::InvalidOrOther | FrameKind::OtherIpv4 { .. } => {
                // Silently dropped, NOT counted
                return (
                    InboundDecision::Drop {
                        reason: 0,
                        log_event: false,
                    },
                    None,
                );
            }
            FrameKind::IpFragment {
                src_ip, ip_proto, ..
            } => {
                let proto = match ip_proto {
                    IP_PROTO_TCP => TTOS_NET_TCP as u8,
                    IP_PROTO_UDP => TTOS_NET_UDP as u8,
                    IP_PROTO_ICMP => TTOS_NET_ICMP as u8,
                    _ => 0,
                };
                return self.record_in_drop(
                    now_ms,
                    proto,
                    TTNET_REASON_IN_NOSOCK,
                    src_ip,
                    0,
                    0,
                    0,
                    [0; 32],
                );
            }
            _ => {}
        }

        // Steps 4 & 5: ICMP
        if let FrameKind::Icmp {
            src_ip, icmp_type, ..
        } = parsed.kind
        {
            // Step 4: ICMP type 0 (Echo Reply), 3 (Dest Unreach), 11 (Time Exceeded) -> Allow
            if matches!(icmp_type, 0 | 3 | 11) {
                return (InboundDecision::Allow, None);
            }
            // Step 5: Other ICMP (esp. type 8 Echo Request) -> Drop, ICMP_IN
            return self.record_in_drop(
                now_ms,
                TTOS_NET_ICMP as u8,
                TTNET_REASON_ICMP_IN,
                src_ip,
                0,
                0,
                0,
                [0; 32],
            );
        }

        // Steps 6, 7, 8: TCP
        if let FrameKind::Tcp {
            src_ip,
            dst_ip,
            src_port,
            dst_port,
            flags,
        } = parsed.kind
        {
            // Step 6: Matches existing non-Listen TCP socket (4-tuple)
            if lookup.tcp_matches_established_flow(src_ip, src_port, dst_ip, dst_port) {
                return (InboundDecision::Allow, None);
            }

            // Step 7: TCP SYN (without ACK) to a port with an actively accepting Listen socket
            let is_syn_only = (flags & TCP_FLAG_SYN) != 0 && (flags & TCP_FLAG_ACK) == 0;
            if is_syn_only {
                if let Some(owner) = lookup.tcp_listener_accepting(dst_port) {
                    if self.match_in_allow(TTOS_NET_TCP as u8, dst_port, owner.pid, &owner.app) {
                        return (InboundDecision::Allow, None);
                    }
                    return self.record_in_drop(
                        now_ms,
                        TTOS_NET_TCP as u8,
                        TTNET_REASON_IN_DEFAULT,
                        src_ip,
                        src_port,
                        dst_port,
                        owner.pid,
                        owner.app,
                    );
                }
            }

            // Step 8: Other TCP -> Drop, IN_NOSOCK (stealth: no RST)
            return self.record_in_drop(
                now_ms,
                TTOS_NET_TCP as u8,
                TTNET_REASON_IN_NOSOCK,
                src_ip,
                src_port,
                dst_port,
                0,
                [0; 32],
            );
        }

        // Steps 9, 10, 11, 12, 13: UDP
        if let FrameKind::Udp {
            src_ip,
            src_port,
            dst_port,
            ..
        } = parsed.kind
        {
            // Step 9: UDP to a bound port owned by pid 0 (DHCP, DNS)
            if lookup.udp_is_kernel_socket(src_ip, src_port, dst_port) {
                return (InboundDecision::Allow, None);
            }

            // Steps 10, 11, 12: UDP to a user-bound port
            if let Some((owner, is_known_peer)) =
                lookup.udp_user_socket_info(dst_port, src_ip, src_port, now_ms)
            {
                // Step 10: Sender in recent peers or equals default peer
                if is_known_peer {
                    return (InboundDecision::Allow, None);
                }
                // Step 11: Matching IN/ALLOW rule
                if self.match_in_allow(TTOS_NET_UDP as u8, dst_port, owner.pid, &owner.app) {
                    return (InboundDecision::Allow, None);
                }
                // Step 12: Bound port otherwise -> IN_DEFAULT
                return self.record_in_drop(
                    now_ms,
                    TTOS_NET_UDP as u8,
                    TTNET_REASON_IN_DEFAULT,
                    src_ip,
                    src_port,
                    dst_port,
                    owner.pid,
                    owner.app,
                );
            }

            // Step 13: UDP to an unbound port -> IN_NOSOCK (stealth: no ICMP)
            return self.record_in_drop(
                now_ms,
                TTOS_NET_UDP as u8,
                TTNET_REASON_IN_NOSOCK,
                src_ip,
                src_port,
                dst_port,
                0,
                [0; 32],
            );
        }

        (
            InboundDecision::Drop {
                reason: 0,
                log_event: false,
            },
            None,
        )
    }

    #[allow(clippy::too_many_arguments)]
    fn record_in_drop(
        &mut self,
        now_ms: u64,
        proto: u8,
        reason: u8,
        remote_addr: [u8; 4],
        remote_port: u16,
        local_port: u16,
        pid: u32,
        app: [u8; 32],
    ) -> (InboundDecision, Option<FwLogRequest>) {
        self.in_blocked = self.in_blocked.wrapping_add(1);
        self.last_block_ms = now_ms;
        self.push_event(TtnetFwEvent {
            time_ms: now_ms,
            dir: TTNET_DIR_IN,
            proto,
            reason,
            _pad: 0,
            remote_addr,
            remote_port,
            local_port,
            pid,
            app,
        });
        let log_req = if self.should_emit_log(now_ms) {
            Some(FwLogRequest {
                dir: TTNET_DIR_IN,
                proto,
                remote_addr,
                remote_port,
                local_port,
                pid,
                app,
                reason,
            })
        } else {
            None
        };
        (
            InboundDecision::Drop {
                reason,
                log_event: true,
            },
            log_req,
        )
    }

    fn match_in_allow(&mut self, proto: u8, local_port: u16, pid: u32, app: &[u8; 32]) -> bool {
        let mut i = 0;
        while i < self.rule_count {
            if let Some(ref mut r) = self.rules[i] {
                if r.dir == TTNET_DIR_IN
                    && r.action == TTNET_FW_ALLOW
                    && (r.proto == 0 || r.proto == proto)
                    && r.port == local_port
                    && (r.pid == 0 || r.pid == pid)
                    && cstr32_eq(&r.app, app)
                {
                    r.hits = r.hits.wrapping_add(1);
                    return true;
                }
            }
            i += 1;
        }
        false
    }

    /// Evaluates outbound rules for Ring-3 (`pid != 0`) connect/sendto (spec rev 6 §9.7).
    /// Returns `Ok(())` if allowed, or `Err((TTOS_ERR_BLOCKED, optional log request))` if blocked.
    pub fn check_outbound(
        &mut self,
        proto: u8,
        dst_addr: [u8; 4],
        dst_port: u16,
        local_port: u16,
        pid: u32,
        app: &[u8; 32],
        now_ms: u64,
    ) -> Result<(), (i32, Option<FwLogRequest>)> {
        if pid == 0 {
            return Ok(());
        }
        let mut i = 0;
        while i < self.rule_count {
            if let Some(ref mut r) = self.rules[i] {
                if r.dir == TTNET_DIR_OUT
                    && (r.proto == 0 || r.proto == proto)
                    && (r.port == 0 || r.port == dst_port)
                    && (r.pid == 0 || r.pid == pid)
                    && (r.app[0] == 0 || cstr32_eq(&r.app, app))
                {
                    r.hits = r.hits.wrapping_add(1);
                    if r.action == TTNET_FW_BLOCK {
                        self.out_blocked = self.out_blocked.wrapping_add(1);
                        self.last_block_ms = now_ms;
                        self.push_event(TtnetFwEvent {
                            time_ms: now_ms,
                            dir: TTNET_DIR_OUT,
                            proto,
                            reason: TTNET_REASON_OUT_RULE,
                            _pad: 0,
                            remote_addr: dst_addr,
                            remote_port: dst_port,
                            local_port,
                            pid,
                            app: *app,
                        });
                        let log_req = if self.should_emit_log(now_ms) {
                            Some(FwLogRequest {
                                dir: TTNET_DIR_OUT,
                                proto,
                                remote_addr: dst_addr,
                                remote_port: dst_port,
                                local_port,
                                pid,
                                app: *app,
                                reason: TTNET_REASON_OUT_RULE,
                            })
                        } else {
                            None
                        };
                        return Err((TTOS_ERR_BLOCKED, log_req));
                    }
                    return Ok(());
                }
            }
            i += 1;
        }
        Ok(())
    }

    pub fn add_rule(&mut self, raw: &TtnetFwRule) -> i32 {
        if (raw.flags & !TTNET_FW_F_PERSIST) != 0 {
            return TTOS_ERR_INVAL;
        }
        // Validate app name: NUL-terminated within 32 bytes, chars in [a-z0-9_-]
        let Some(app_len) = validate_app_name(&raw.app) else {
            return TTOS_ERR_INVAL;
        };
        let mut norm_app = [0u8; 32];
        norm_app[..app_len].copy_from_slice(&raw.app[..app_len]);

        match raw.dir {
            TTNET_DIR_IN => {
                if raw.action != TTNET_FW_ALLOW
                    || (raw.proto != TTOS_NET_TCP as u8 && raw.proto != TTOS_NET_UDP as u8)
                    || raw.port == 0
                    || app_len == 0
                {
                    return TTOS_ERR_INVAL;
                }
            }
            TTNET_DIR_OUT => {
                if (raw.action != TTNET_FW_ALLOW && raw.action != TTNET_FW_BLOCK)
                    || (raw.proto != 0
                        && raw.proto != TTOS_NET_TCP as u8
                        && raw.proto != TTOS_NET_UDP as u8
                        && raw.proto != TTOS_NET_ICMP as u8)
                {
                    return TTOS_ERR_INVAL;
                }
            }
            _ => return TTOS_ERR_INVAL,
        }

        // Duplicate check (ignores flags per spec rev 7 §8.5)
        let mut i = 0;
        while i < self.rule_count {
            if let Some(ref existing) = self.rules[i] {
                if existing.dir == raw.dir
                    && existing.action == raw.action
                    && existing.proto == raw.proto
                    && existing.port == raw.port
                    && existing.pid == raw.pid
                    && existing.app == norm_app
                {
                    return TTOS_ERR_EXIST;
                }
            }
            i += 1;
        }

        if self.rule_count >= TTNET_FW_RULES_MAX {
            return TTOS_ERR_LIMIT;
        }

        let id = self.next_rule_id;
        self.next_rule_id = self.next_rule_id.wrapping_add(1);
        if self.next_rule_id == 0 {
            self.next_rule_id = 1;
        }

        self.rules[self.rule_count] = Some(TtnetFwRule {
            id,
            dir: raw.dir,
            action: raw.action,
            proto: raw.proto,
            flags: raw.flags,
            port: raw.port,
            _pad1: 0,
            pid: raw.pid,
            app: norm_app,
            hits: 0,
        });
        self.rule_count += 1;
        id as i32
    }

    pub fn remove_rule_ex(&mut self, rule_id: u32) -> (i32, bool) {
        if rule_id == 0 {
            return (TTOS_ERR_INVAL, false);
        }
        let mut i = 0;
        while i < self.rule_count {
            if let Some(ref r) = self.rules[i] {
                if r.id == rule_id {
                    let was_persist = (r.flags & TTNET_FW_F_PERSIST) != 0;
                    // Preserve insertion order by shifting subsequent rules left
                    let mut j = i;
                    while j + 1 < self.rule_count {
                        self.rules[j] = self.rules[j + 1];
                        j += 1;
                    }
                    self.rules[self.rule_count - 1] = None;
                    self.rule_count -= 1;
                    return (TTOS_OK, was_persist);
                }
            }
            i += 1;
        }
        (TTOS_ERR_NOENT, false)
    }

    pub fn remove_rule(&mut self, rule_id: u32) -> i32 {
        self.remove_rule_ex(rule_id).0
    }

    pub fn count_persistent(&self) -> u32 {
        let mut n = 0u32;
        let mut i = 0;
        while i < self.rule_count {
            if let Some(ref r) = self.rules[i] {
                if (r.flags & TTNET_FW_F_PERSIST) != 0 {
                    n += 1;
                }
            }
            i += 1;
        }
        n
    }

    pub fn list_persistent(&self, out: &mut [TtnetFwRule]) -> usize {
        let mut n = 0usize;
        let mut i = 0;
        while i < self.rule_count && n < out.len() {
            if let Some(mut r) = self.rules[i] {
                if (r.flags & TTNET_FW_F_PERSIST) != 0 {
                    r.id = 0;
                    r.hits = 0;
                    r.flags = TTNET_FW_F_PERSIST;
                    r._pad1 = 0;
                    out[n] = r;
                    n += 1;
                }
            }
            i += 1;
        }
        n
    }

    pub fn list_rules(&self, out: &mut [TtnetFwRule]) -> usize {
        let take = self.rule_count.min(out.len());
        let mut i = 0;
        while i < take {
            if let Some(r) = self.rules[i] {
                out[i] = r;
            }
            i += 1;
        }
        take
    }

    /// Writes recorded firewall events into `out`, newest first (spec rev 6 §8.4, §9.7).
    pub fn list_events(&self, out: &mut [TtnetFwEvent]) -> usize {
        let take = self.event_count.min(out.len());
        let mut i = 0;
        while i < take {
            let idx = (self.event_head + TTNET_FW_EVENTS_MAX - 1 - i) % TTNET_FW_EVENTS_MAX;
            out[i] = self.events[idx];
            i += 1;
        }
        take
    }
}

const fn empty_event() -> TtnetFwEvent {
    TtnetFwEvent {
        time_ms: 0,
        dir: 0,
        proto: 0,
        reason: 0,
        _pad: 0,
        remote_addr: [0; 4],
        remote_port: 0,
        local_port: 0,
        pid: 0,
        app: [0; 32],
    }
}

/// Pure rule validator matching `Firewall::add_rule` (used by `sandbox/db.rs` atomic load).
pub fn validate_fw_rule(raw: &TtnetFwRule) -> bool {
    if (raw.flags & !TTNET_FW_F_PERSIST) != 0 {
        return false;
    }
    let Some(app_len) = validate_app_name(&raw.app) else {
        return false;
    };
    match raw.dir {
        TTNET_DIR_IN => {
            raw.action == TTNET_FW_ALLOW
                && (raw.proto == TTOS_NET_TCP as u8 || raw.proto == TTOS_NET_UDP as u8)
                && raw.port != 0
                && app_len > 0
        }
        TTNET_DIR_OUT => {
            (raw.action == TTNET_FW_ALLOW || raw.action == TTNET_FW_BLOCK)
                && (raw.proto == 0
                    || raw.proto == TTOS_NET_TCP as u8
                    || raw.proto == TTOS_NET_UDP as u8
                    || raw.proto == TTOS_NET_ICMP as u8)
        }
        _ => false,
    }
}

fn validate_app_name(buf: &[u8; 32]) -> Option<usize> {
    let mut len = 0usize;
    while len < 32 {
        let c = buf[len];
        if c == 0 {
            return Some(len);
        }
        if !(c.is_ascii_lowercase() || c.is_ascii_digit() || c == b'_' || c == b'-') {
            return None;
        }
        len += 1;
    }
    // Missing NUL terminator (length > 31)
    None
}

pub fn cstr32_eq(a: &[u8; 32], b: &[u8; 32]) -> bool {
    let mut i = 0;
    while i < 32 {
        if a[i] != b[i] {
            return false;
        }
        if a[i] == 0 {
            return true;
        }
        i += 1;
    }
    true
}

pub fn cstr32_slice(a: &[u8; 32]) -> &[u8] {
    let mut len = 0;
    while len < 32 && a[len] != 0 {
        len += 1;
    }
    &a[..len]
}
