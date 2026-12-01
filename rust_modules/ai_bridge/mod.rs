// TTOS 1.0 - AI Host Bridge (COM2) & Local AI Engine Routing (spec rev 6 §7.15, rev 8 §8.12)
// Never logs prompt or answer contents (Rule R19).
// Large buffers reside strictly in static SyncCells (Rule R13 / §0.4.11).

pub mod local;
pub mod parser;
pub mod route;

use core::slice;

use crate::abi::{
    zero_bytes, SyncCell, TtosAiInfo, TtosAiJob, TtosAiParams, TTAI_REQ_DONE, TTAI_REQ_ERROR,
    TTAI_REQ_RUNNING, TTAI_STATE_BLOCKED, TTAI_STATE_CONNECTED, TTAI_STATE_NONE,
    TTAI_STATE_WAITING, TTOS_AI_ANSWER_MAX, TTOS_AI_MODEL_NAME_MAX, TTOS_AI_PROMPT_MAX,
    TTOS_AI_ROUTE_DEFAULT, TTOS_AI_ROUTE_HOST, TTOS_AI_ROUTE_LOCAL, TTOS_ERR_AGAIN,
    TTOS_ERR_INVAL, TTOS_ERR_IO, TTOS_ERR_NETDOWN, TTOS_ERR_NOENT, TTOS_ERR_PERM,
    TTOS_ERR_TOOBIG, TTOS_OK,
};
use crate::klog::{self, LogBuf};
use local::{DoneEvent, LocalEngineState, LocalPhase};
use parser::{BridgeParser, FrameEvent, MAX_MODEL_LEN};
use route::{resolve_local_params, route_name, validate_params, RouteState};

extern "C" {
    #[allow(dead_code)]
    fn c_com2_present() -> bool;
    fn c_com2_read(buf: *mut u8, cap: usize) -> usize;
    fn c_com2_write(buf: *const u8, len: usize) -> usize;
}

const TX_STAGING_CAP: usize = 4352; // 4.25 KiB (> 4096 prompt + Q header + control)
const RX_POLL_MAX: usize = 4096;
const HELLO_INTERVAL_MS: u64 = 2_000;
const PING_INTERVAL_MS: u64 = 5_000;
const KEEPALIVE_TIMEOUT_MS: u64 = 15_000;
const ANSWER_TIMEOUT_MS: u64 = 120_000;

struct AiBridgeState {
    com2_present: bool,
    state: i32,
    model: [u8; MAX_MODEL_LEN],
    model_len: usize,

    last_hello_ms: u64,
    has_sent_hello: bool,
    last_ping_ms: u64,
    last_valid_rx_ms: u64,

    parser: BridgeParser,

    tx_buf: [u8; TX_STAGING_CAP],
    tx_head: usize,
    tx_len: usize,

    rx_scratch: [u8; RX_POLL_MAX],

    next_req_id: i32,
    cur_req_id: i32,
    req_owner: u32,
    req_status: i32,
    req_err: i32,
    req_last_chunk_ms: u64,
    answer_buf: [u8; TTOS_AI_ANSWER_MAX],
    answer_len: usize,
}

impl AiBridgeState {
    const fn new() -> Self {
        Self {
            com2_present: false,
            state: TTAI_STATE_NONE,
            model: [0u8; MAX_MODEL_LEN],
            model_len: 0,
            last_hello_ms: 0,
            has_sent_hello: false,
            last_ping_ms: 0,
            last_valid_rx_ms: 0,
            parser: BridgeParser::new(),
            tx_buf: [0u8; TX_STAGING_CAP],
            tx_head: 0,
            tx_len: 0,
            rx_scratch: [0u8; RX_POLL_MAX],
            next_req_id: 1,
            cur_req_id: 0,
            req_owner: 0,
            req_status: TTAI_REQ_DONE,
            req_err: 0,
            req_last_chunk_ms: 0,
            answer_buf: [0u8; TTOS_AI_ANSWER_MAX],
            answer_len: 0,
        }
    }

    fn alloc_req_id(&mut self, other_active_id: i32) -> i32 {
        let mut id = if self.next_req_id <= 0 {
            1
        } else {
            self.next_req_id
        };
        if id == self.cur_req_id || id == other_active_id {
            id = if id == i32::MAX { 1 } else { id + 1 };
        }
        if id == self.cur_req_id || id == other_active_id {
            id = if id == i32::MAX { 1 } else { id + 1 };
        }
        self.next_req_id = if id == i32::MAX { 1 } else { id + 1 };
        id
    }

    fn tx_clear(&mut self) {
        self.tx_head = 0;
        self.tx_len = 0;
    }

    fn tx_compact(&mut self) {
        if self.tx_head == 0 {
            return;
        }
        if self.tx_head >= self.tx_len {
            self.tx_head = 0;
            self.tx_len = 0;
            return;
        }
        let rem = self.tx_len - self.tx_head;
        self.tx_buf.copy_within(self.tx_head..self.tx_len, 0);
        self.tx_head = 0;
        self.tx_len = rem;
    }

    fn tx_free(&self) -> usize {
        TX_STAGING_CAP - (self.tx_len - self.tx_head)
    }

    fn tx_enqueue(&mut self, data: &[u8]) -> bool {
        if data.len() > self.tx_free() {
            return false;
        }
        if self.tx_len + data.len() > TX_STAGING_CAP {
            self.tx_compact();
        }
        self.tx_buf[self.tx_len..self.tx_len + data.len()].copy_from_slice(data);
        self.tx_len += data.len();
        true
    }

    fn tx_flush(&mut self) {
        if self.tx_head >= self.tx_len {
            self.tx_head = 0;
            self.tx_len = 0;
            return;
        }
        let rem = &self.tx_buf[self.tx_head..self.tx_len];
        let written = unsafe { c_com2_write(rem.as_ptr(), rem.len()) };
        self.tx_head += written.min(rem.len());
        if self.tx_head >= self.tx_len {
            self.tx_head = 0;
            self.tx_len = 0;
        }
    }

    fn set_req_error(&mut self, err_code: i32, msg: &[u8]) {
        self.req_status = TTAI_REQ_ERROR;
        self.req_err = err_code;
        let n = msg.len().min(TTOS_AI_ANSWER_MAX);
        self.answer_buf[..n].copy_from_slice(&msg[..n]);
        self.answer_len = n;
    }

    fn enqueue_cancel(&mut self, id: i32) {
        let mut hdr = LogBuf::new();
        hdr.push_str("C ");
        hdr.push_u32(id as u32);
        hdr.push_str("\n");
        let _ = self.tx_enqueue(hdr.as_bytes());
    }

    fn enter_blocked(&mut self) {
        if !self.com2_present || self.state == TTAI_STATE_BLOCKED {
            return;
        }
        self.state = TTAI_STATE_BLOCKED;
        self.tx_clear();
        self.parser.reset();
        if self.cur_req_id > 0 && self.req_status == TTAI_REQ_RUNNING {
            self.set_req_error(TTOS_ERR_NETDOWN, b"Kill-Switch aktiv");
        }
        klog::log_str("TTOS_AI_BRIDGE state=blocked");
    }

    fn enter_waiting(&mut self, log_it: bool) {
        if !self.com2_present {
            return;
        }
        self.state = TTAI_STATE_WAITING;
        self.has_sent_hello = false;
        self.tx_clear();
        self.parser.reset();
        if self.cur_req_id > 0 && self.req_status == TTAI_REQ_RUNNING {
            self.set_req_error(TTOS_ERR_NETDOWN, b"Verbindung verloren");
        }
        if log_it {
            klog::log_str("TTOS_AI_BRIDGE state=waiting");
        }
    }

    fn handle_event(&mut self, ev: FrameEvent, now: u64) {
        match ev {
            FrameEvent::Hello { model, model_len } => {
                let was_connected = self.state == TTAI_STATE_CONNECTED;
                let model_changed = !was_connected
                    || self.model_len != model_len
                    || self.model[..model_len] != model[..model_len];
                self.model = model;
                self.model_len = model_len;
                self.state = TTAI_STATE_CONNECTED;
                self.last_valid_rx_ms = now;
                self.last_ping_ms = now;
                if model_changed {
                    let mut lb = LogBuf::new();
                    lb.push_str("TTOS_AI_BRIDGE state=connected model=");
                    lb.push_bytes(&self.model[..self.model_len]);
                    klog::log_bytes(lb.as_bytes());
                }
            }
            FrameEvent::Pong => {
                if self.state == TTAI_STATE_CONNECTED {
                    self.last_valid_rx_ms = now;
                }
            }
            FrameEvent::ChunkStart { id, len: _ } => {
                if self.state == TTAI_STATE_CONNECTED {
                    self.last_valid_rx_ms = now;
                }
                if id == self.cur_req_id && self.req_status == TTAI_REQ_RUNNING {
                    self.req_last_chunk_ms = now;
                }
            }
            FrameEvent::ChunkByte { id, byte } => {
                if id == self.cur_req_id && self.req_status == TTAI_REQ_RUNNING {
                    if self.answer_len < TTOS_AI_ANSWER_MAX {
                        self.answer_buf[self.answer_len] = byte;
                        self.answer_len += 1;
                    }
                    self.req_last_chunk_ms = now;
                }
            }
            FrameEvent::EndOk { id } => {
                if self.state == TTAI_STATE_CONNECTED {
                    self.last_valid_rx_ms = now;
                }
                if id == self.cur_req_id && self.req_status == TTAI_REQ_RUNNING {
                    self.req_status = TTAI_REQ_DONE;
                    self.req_err = 0;
                }
            }
            FrameEvent::EndErr { id, text, text_len } => {
                if self.state == TTAI_STATE_CONNECTED {
                    self.last_valid_rx_ms = now;
                }
                if id == self.cur_req_id && self.req_status == TTAI_REQ_RUNNING {
                    self.set_req_error(TTOS_ERR_IO, &text[..text_len]);
                }
            }
        }
    }

    fn submit_host_inner(&mut self, owner_pid: u32, prompt: &[u8], other_active_id: i32) -> i32 {
        if !self.com2_present
            || crate::net_sec::is_killswitch()
            || self.state != TTAI_STATE_CONNECTED
        {
            return TTOS_ERR_NETDOWN;
        }
        if self.cur_req_id > 0 && self.req_status == TTAI_REQ_RUNNING {
            return TTOS_ERR_AGAIN;
        }

        // Flush any pending bytes to maximize free staging room
        self.tx_flush();

        // Peek candidate ID without advancing counter until tx_free check passes
        let mut id = if self.next_req_id <= 0 {
            1
        } else {
            self.next_req_id
        };
        if id == self.cur_req_id || id == other_active_id {
            id = if id == i32::MAX { 1 } else { id + 1 };
        }
        if id == self.cur_req_id || id == other_active_id {
            id = if id == i32::MAX { 1 } else { id + 1 };
        }

        let mut hdr = LogBuf::new();
        hdr.push_str("Q ");
        hdr.push_u32(id as u32);
        hdr.push_str(" ");
        hdr.push_u32(prompt.len() as u32);
        hdr.push_str("\n");

        let needed = hdr.as_bytes().len() + prompt.len();
        if needed > self.tx_free() {
            return TTOS_ERR_AGAIN;
        }

        let id = self.alloc_req_id(other_active_id);
        let _ = self.tx_enqueue(hdr.as_bytes());
        let _ = self.tx_enqueue(prompt);
        self.tx_flush();

        self.cur_req_id = id;
        self.req_owner = owner_pid;
        self.req_status = TTAI_REQ_RUNNING;
        self.req_err = 0;
        self.req_last_chunk_ms = klog::uptime_ms();
        self.answer_len = 0;

        id
    }
}

static STATE: SyncCell<AiBridgeState> = SyncCell::new(AiBridgeState::new());
static ROUTE: SyncCell<RouteState> = SyncCell::new(RouteState::new());
static LOCAL: SyncCell<LocalEngineState> = SyncCell::new(LocalEngineState::new());

fn log_local_fail(id: i32, err: i32) {
    let mut lb = LogBuf::new();
    lb.push_str("TTOS_AI_LOCAL fail id=");
    lb.push_i32(id);
    lb.push_str(" err=");
    lb.push_i32(err);
    klog::log_bytes(lb.as_bytes());
}

fn log_local_cancel(id: i32) {
    let mut lb = LogBuf::new();
    lb.push_str("TTOS_AI_LOCAL cancel id=");
    lb.push_i32(id);
    klog::log_bytes(lb.as_bytes());
}

fn log_local_done(id: i32, pieces: u32, bytes: usize, ms: u64) {
    let mut lb = LogBuf::new();
    lb.push_str("TTOS_AI_LOCAL done id=");
    lb.push_i32(id);
    lb.push_str(" pieces=");
    lb.push_u32(pieces);
    lb.push_str(" bytes=");
    lb.push_u64(bytes as u64);
    lb.push_str(" ms=");
    lb.push_u64(ms);
    klog::log_bytes(lb.as_bytes());
}

fn draw_nonzero_seed() -> u64 {
    let mut bytes = [0u8; 8];
    crate::crypto::ttcrypto_random(bytes.as_mut_ptr(), bytes.len());
    let s = u64::from_le_bytes(bytes);
    if s == 0 {
        1
    } else {
        s
    }
}

/// Crate-internal hook called by `net_sec::ttnet_set_killswitch` for immediate state transition.
/// Kill-switch affects ONLY the host slot (spec rev 8 §8.12).
pub fn on_killswitch_changed(on: bool) {
    let st = unsafe { STATE.get_mut() };
    if !st.com2_present {
        return;
    }
    if on {
        st.enter_blocked();
    } else if st.state == TTAI_STATE_BLOCKED {
        st.enter_waiting(true);
    }
}

/// Crate-internal hook called by `sandbox::ttsb_db_serialize` (spec rev 8 §8.10).
pub fn get_saved_route() -> u8 {
    let rt = unsafe { ROUTE.get_mut() };
    rt.saved_route
}

/// Crate-internal hook called by `sandbox::ttsb_db_load` when Byte 21 is 1 or 2 (spec rev 8 §8.12).
pub fn apply_db_route(v: u32) {
    let rt = unsafe { ROUTE.get_mut() };
    if rt.apply_db(v) {
        let mut lb = LogBuf::new();
        lb.push_str("TTOS_AI_ROUTE route=");
        lb.push_str(route_name(rt.route));
        lb.push_str(" source=db");
        klog::log_bytes(lb.as_bytes());
    }
}

// =========================================================================
// C FFI Exports (abi/kernel_rust.h A.6)
// =========================================================================

#[no_mangle]
pub extern "C" fn ttai_init(com2_present: bool) {
    let st = unsafe { STATE.get_mut() };
    st.com2_present = com2_present;
    st.model.fill(0);
    st.model_len = 0;
    st.last_hello_ms = 0;
    st.has_sent_hello = false;
    st.last_ping_ms = 0;
    st.last_valid_rx_ms = 0;
    st.parser.reset();
    st.tx_clear();
    st.next_req_id = 1;
    st.cur_req_id = 0;
    st.req_owner = 0;
    st.req_status = TTAI_REQ_DONE;
    st.req_err = 0;
    st.answer_len = 0;

    if !com2_present {
        st.state = TTAI_STATE_NONE;
    } else if crate::net_sec::is_killswitch() {
        st.state = TTAI_STATE_BLOCKED;
    } else {
        st.state = TTAI_STATE_WAITING;
    }
}

#[no_mangle]
pub extern "C" fn ttai_poll() {
    let st = unsafe { STATE.get_mut() };
    if !st.com2_present {
        return;
    }

    let kill = crate::net_sec::is_killswitch();
    if kill {
        st.enter_blocked();
        // Discard any incoming bytes while blocked (up to 4096 bytes per poll)
        let _ = unsafe { c_com2_read(st.rx_scratch.as_mut_ptr(), RX_POLL_MAX) };
        return;
    } else if st.state == TTAI_STATE_BLOCKED {
        st.enter_waiting(true);
    }

    let now = klog::uptime_ms();

    // Read up to 4096 bytes from COM2 RX ring
    let n = unsafe { c_com2_read(st.rx_scratch.as_mut_ptr(), RX_POLL_MAX) };
    let count = n.min(RX_POLL_MAX);
    let mut i = 0usize;
    while i < count {
        let b = st.rx_scratch[i];
        if let Some(ev) = st.parser.feed_byte(b) {
            st.handle_event(ev, now);
        }
        i += 1;
    }

    // Check keepalive and answer timeouts, schedule HELLO/PING
    match st.state {
        TTAI_STATE_WAITING => {
            if !st.has_sent_hello || now.saturating_sub(st.last_hello_ms) >= HELLO_INTERVAL_MS {
                if st.tx_enqueue(b"HELLO TTOS/1.0 1\n") {
                    st.last_hello_ms = now;
                    st.has_sent_hello = true;
                }
            }
        }
        TTAI_STATE_CONNECTED => {
            if now.saturating_sub(st.last_valid_rx_ms) >= KEEPALIVE_TIMEOUT_MS {
                st.enter_waiting(true);
            } else {
                if st.cur_req_id > 0
                    && st.req_status == TTAI_REQ_RUNNING
                    && now.saturating_sub(st.req_last_chunk_ms) >= ANSWER_TIMEOUT_MS
                {
                    let cid = st.cur_req_id;
                    st.set_req_error(TTOS_ERR_IO, b"Zeitueberschreitung");
                    st.enqueue_cancel(cid);
                }
                if now.saturating_sub(st.last_ping_ms) >= PING_INTERVAL_MS {
                    if st.tx_enqueue(b"PING\n") {
                        st.last_ping_ms = now;
                    }
                }
            }
        }
        _ => {}
    }

    st.tx_flush();
}

#[no_mangle]
pub extern "C" fn ttai_state() -> i32 {
    let st = unsafe { STATE.get_mut() };
    if !st.com2_present {
        return TTAI_STATE_NONE;
    }
    if crate::net_sec::is_killswitch() {
        return TTAI_STATE_BLOCKED;
    }
    st.state
}

#[no_mangle]
pub extern "C" fn ttai_model(out: *mut u8, cap: usize) -> usize {
    if out.is_null() || cap == 0 {
        return 0;
    }
    let st = unsafe { STATE.get_mut() };
    if st.state != TTAI_STATE_CONNECTED || st.model_len == 0 {
        return 0;
    }
    let take = st.model_len.min(cap);
    let dst = unsafe { slice::from_raw_parts_mut(out, take) };
    dst.copy_from_slice(&st.model[..take]);
    take
}

#[no_mangle]
pub extern "C" fn ttai_submit(prompt: *const u8, len: usize) -> i32 {
    if len == 0 {
        return TTOS_ERR_INVAL;
    }
    if len > TTOS_AI_PROMPT_MAX {
        return TTOS_ERR_TOOBIG;
    }
    if prompt.is_null() {
        return TTOS_ERR_INVAL;
    }

    let st = unsafe { STATE.get_mut() };
    let loc = unsafe { LOCAL.get_mut() };
    let prompt_slice = unsafe { slice::from_raw_parts(prompt, len) };
    st.submit_host_inner(0, prompt_slice, loc.slot.id)
}

#[no_mangle]
pub extern "C" fn ttai_read(
    id: i32,
    offset: usize,
    out: *mut u8,
    cap: usize,
    status: *mut i32,
) -> i64 {
    if status.is_null() || (cap > 0 && out.is_null()) {
        return TTOS_ERR_INVAL as i64;
    }
    if id <= 0 {
        return TTOS_ERR_NOENT as i64;
    }

    let st = unsafe { STATE.get_mut() };
    if id == st.cur_req_id {
        unsafe {
            *status = st.req_status;
        }
        if offset >= st.answer_len || cap == 0 {
            return 0;
        }
        let avail = st.answer_len - offset;
        let take = avail.min(cap);
        let dst = unsafe { slice::from_raw_parts_mut(out, take) };
        dst.copy_from_slice(&st.answer_buf[offset..offset + take]);
        return take as i64;
    }

    let loc = unsafe { LOCAL.get_mut() };
    let dst = if cap == 0 {
        &mut []
    } else {
        unsafe { slice::from_raw_parts_mut(out, cap) }
    };
    if let Some((written, req_status)) = loc.read(id, offset, dst) {
        unsafe {
            *status = req_status;
        }
        return written as i64;
    }

    TTOS_ERR_NOENT as i64
}

#[no_mangle]
pub extern "C" fn ttai_cancel(id: i32) {
    if id <= 0 {
        return;
    }

    let st = unsafe { STATE.get_mut() };
    if id == st.cur_req_id && st.req_status == TTAI_REQ_RUNNING {
        st.set_req_error(TTOS_ERR_NOENT, b"abgebrochen");
        if st.com2_present && !crate::net_sec::is_killswitch() && st.state == TTAI_STATE_CONNECTED {
            st.enqueue_cancel(id);
            st.tx_flush();
        }
        return;
    }

    let loc = unsafe { LOCAL.get_mut() };
    if loc.cancel(id) {
        log_local_cancel(id);
    }
}

// =========================================================================
// C FFI Exports (abi/kernel_rust.h A.6b - Local AI engine & routing)
// =========================================================================

#[no_mangle]
pub extern "C" fn ttai_local_init(available: bool, stealth: bool) {
    let st = unsafe { STATE.get_mut() };
    let rt = unsafe { ROUTE.get_mut() };
    let loc = unsafe { LOCAL.get_mut() };

    loc.init(available);
    rt.init_default(st.com2_present, stealth);

    let mut lb = LogBuf::new();
    lb.push_str("TTOS_AI_ROUTE route=");
    lb.push_str(route_name(rt.route));
    lb.push_str(" source=default local=");
    lb.push_str(if available { "idle" } else { "none" });
    klog::log_bytes(lb.as_bytes());
}

#[no_mangle]
pub extern "C" fn ttai_set_route(route: u32, persist: bool) -> i32 {
    let rt = unsafe { ROUTE.get_mut() };
    if let Err(e) = rt.set_user(route, persist) {
        return e;
    }
    if persist {
        crate::sandbox::mark_db_dirty();
    }

    let mut lb = LogBuf::new();
    lb.push_str("TTOS_AI_ROUTE route=");
    lb.push_str(route_name(rt.route));
    lb.push_str(" source=user persist=");
    lb.push_str(if persist { "1" } else { "0" });
    klog::log_bytes(lb.as_bytes());
    TTOS_OK
}

#[no_mangle]
pub extern "C" fn ttai_route() -> u32 {
    let rt = unsafe { ROUTE.get_mut() };
    rt.route
}

#[no_mangle]
pub extern "C" fn ttai_get_info(out: *mut TtosAiInfo) {
    if out.is_null() {
        return;
    }
    let st = unsafe { STATE.get_mut() };
    let rt = unsafe { ROUTE.get_mut() };
    let loc = unsafe { LOCAL.get_mut() };
    let host_state = ttai_state();

    let mut host_model = [0u8; 48];
    if host_state == TTAI_STATE_CONNECTED && st.model_len > 0 {
        let n = st.model_len.min(47);
        host_model[..n].copy_from_slice(&st.model[..n]);
    }

    let mut local_model = [0u8; TTOS_AI_MODEL_NAME_MAX];
    if loc.local_model_len > 0 {
        let n = loc.local_model_len.min(TTOS_AI_MODEL_NAME_MAX - 1);
        local_model[..n].copy_from_slice(&loc.local_model[..n]);
    }

    let info = TtosAiInfo {
        route: rt.route as u8,
        route_source: rt.route_source,
        local_state: loc.local_state,
        host_state: host_state as u8,
        stealth: if rt.stealth { 1 } else { 0 },
        route_saved: if rt.saved_route != 0 { 1 } else { 0 },
        _pad: [0u8; 2],
        local_requests: loc.local_requests,
        local_tok_s_x10: loc.local_tok_s_x10,
        local_model,
        host_model,
    };

    unsafe {
        *out = info;
    }
}

#[no_mangle]
pub extern "C" fn ttai_submit_ex(
    owner_pid: u32,
    params: *const TtosAiParams,
    prompt: *const u8,
    len: usize,
) -> i32 {
    if params.is_null() || len == 0 {
        return TTOS_ERR_INVAL;
    }
    if len > TTOS_AI_PROMPT_MAX {
        return TTOS_ERR_TOOBIG;
    }
    if prompt.is_null() {
        return TTOS_ERR_INVAL;
    }

    let p = unsafe { *params };
    let model_len = match validate_params(&p) {
        Ok(n) => n,
        Err(e) => return e,
    };

    let rt = unsafe { ROUTE.get_mut() };
    let resolved_route = if p.route == TTOS_AI_ROUTE_DEFAULT {
        rt.route
    } else {
        p.route
    };

    let prompt_slice = unsafe { slice::from_raw_parts(prompt, len) };
    let st = unsafe { STATE.get_mut() };
    let loc = unsafe { LOCAL.get_mut() };

    if resolved_route == TTOS_AI_ROUTE_HOST {
        if rt.route == TTOS_AI_ROUTE_LOCAL {
            return TTOS_ERR_PERM;
        }
        return st.submit_host_inner(owner_pid, prompt_slice, loc.slot.id);
    }

    // LOCAL route
    if let Err(e) = loc.check_can_submit() {
        return e;
    }

    let rand_seed = if p.seed == 0 { draw_nonzero_seed() } else { 0 };
    let resolved = resolve_local_params(&p, model_len, rand_seed);
    let id = st.alloc_req_id(loc.slot.id);
    let now = klog::uptime_ms();
    loc.enqueue(id, owner_pid, resolved, prompt_slice, now);
    id
}

#[no_mangle]
pub extern "C" fn ttai_request_owner(id: i32) -> i64 {
    if id <= 0 {
        return TTOS_ERR_NOENT as i64;
    }
    let st = unsafe { STATE.get_mut() };
    if id == st.cur_req_id {
        return st.req_owner as i64;
    }
    let loc = unsafe { LOCAL.get_mut() };
    if let Some(owner) = loc.request_owner(id) {
        return owner as i64;
    }
    TTOS_ERR_NOENT as i64
}

#[no_mangle]
pub extern "C" fn ttai_request_error(id: i32) -> i32 {
    if id <= 0 {
        return 0;
    }
    let st = unsafe { STATE.get_mut() };
    if id == st.cur_req_id {
        return if st.req_status == TTAI_REQ_ERROR {
            st.req_err
        } else {
            0
        };
    }
    let loc = unsafe { LOCAL.get_mut() };
    loc.request_error(id).unwrap_or(0)
}

#[no_mangle]
pub extern "C" fn ttai_proc_exited(pid: u32) {
    if pid == 0 {
        return;
    }

    // Cancel any running host request owned by `pid`
    let host_cancel_id = {
        let st = unsafe { STATE.get_mut() };
        if st.cur_req_id > 0 && st.req_status == TTAI_REQ_RUNNING && st.req_owner == pid {
            Some(st.cur_req_id)
        } else {
            None
        }
    };
    if let Some(id) = host_cancel_id {
        ttai_cancel(id);
    }

    // Cancel any queued/taken local request owned by `pid`
    let local_cancel_id = {
        let loc = unsafe { LOCAL.get_mut() };
        if loc.slot.id > 0
            && matches!(loc.slot.phase, LocalPhase::Queued | LocalPhase::Taken)
            && loc.slot.owner == pid
        {
            Some(loc.slot.id)
        } else {
            None
        }
    };
    if let Some(id) = local_cancel_id {
        ttai_cancel(id);
    }

    // Detach local engine if `pid == engine_pid`
    let loc = unsafe { LOCAL.get_mut() };
    if loc.engine_pid != 0 && pid == loc.engine_pid {
        let outcome = loc.on_engine_exited();
        if let Some((fail_id, err)) = outcome.fail_id {
            log_local_fail(fail_id, err);
        }
    }
}

#[no_mangle]
pub extern "C" fn ttai_local_wanted() -> bool {
    let loc = unsafe { LOCAL.get_mut() };
    loc.wanted()
}

#[no_mangle]
pub extern "C" fn ttai_local_attach(pid: u32) {
    let loc = unsafe { LOCAL.get_mut() };
    loc.attach(pid);
}

#[no_mangle]
pub extern "C" fn ttai_local_start_failed(err: i32) {
    let loc = unsafe { LOCAL.get_mut() };
    if let Some(fail_id) = loc.start_failed() {
        log_local_fail(fail_id, err);
    }
}

#[no_mangle]
pub extern "C" fn ttai_serve_ready(pid: u32, model: *const u8, len: usize) -> i32 {
    let loc = unsafe { LOCAL.get_mut() };
    if loc.engine_pid == 0 || pid != loc.engine_pid {
        return TTOS_ERR_PERM;
    }
    if len == 0 || model.is_null() {
        return TTOS_ERR_INVAL;
    }
    let name = unsafe { slice::from_raw_parts(model, len) };
    let rc = loc.serve_ready(pid, name);
    if rc == TTOS_OK {
        let mut lb = LogBuf::new();
        lb.push_str("TTOS_LLM_READY model=");
        lb.push_bytes(&loc.local_model[..loc.local_model_len]);
        klog::log_bytes(lb.as_bytes());
    }
    rc
}

#[no_mangle]
pub extern "C" fn ttai_serve_take(
    pid: u32,
    out: *mut TtosAiJob,
    prompt: *mut u8,
    cap: usize,
) -> i32 {
    let loc = unsafe { LOCAL.get_mut() };
    if loc.engine_pid == 0 || pid != loc.engine_pid {
        return TTOS_ERR_PERM;
    }
    if out.is_null() || (cap > 0 && prompt.is_null()) {
        return TTOS_ERR_INVAL;
    }
    let out_job = unsafe { &mut *out };
    let prompt_buf = if cap == 0 {
        &mut []
    } else {
        unsafe { slice::from_raw_parts_mut(prompt, cap) }
    };
    let (rc, forgotten) = loc.serve_take(pid, out_job, prompt_buf);
    if let Some(fid) = forgotten {
        log_local_fail(fid, TTOS_ERR_IO);
    }
    rc
}

#[no_mangle]
pub extern "C" fn ttai_serve_emit(pid: u32, id: i32, data: *const u8, len: usize) -> i32 {
    let loc = unsafe { LOCAL.get_mut() };
    if loc.engine_pid == 0 || pid != loc.engine_pid {
        return TTOS_ERR_PERM;
    }
    if len == 0 || data.is_null() {
        return TTOS_ERR_INVAL;
    }
    let slice_in = unsafe { slice::from_raw_parts(data, len) };
    loc.serve_emit(pid, id, slice_in)
}

#[no_mangle]
pub extern "C" fn ttai_serve_done(pid: u32, id: i32, err: *const u8, err_len: usize) -> i32 {
    let loc = unsafe { LOCAL.get_mut() };
    if loc.engine_pid == 0 || pid != loc.engine_pid {
        return TTOS_ERR_PERM;
    }
    if err_len > 0 && err.is_null() {
        return TTOS_ERR_INVAL;
    }
    let err_slice = if err_len == 0 {
        &[]
    } else {
        unsafe { slice::from_raw_parts(err, err_len) }
    };
    let now = klog::uptime_ms();
    match loc.serve_done(pid, id, err_slice, now) {
        Ok(DoneEvent::Succeeded {
            id: done_id,
            pieces,
            bytes,
            ms,
        }) => {
            log_local_done(done_id, pieces, bytes, ms);
            TTOS_OK
        }
        Ok(DoneEvent::Failed {
            id: fail_id,
            err: fail_err,
        }) => {
            log_local_fail(fail_id, fail_err);
            TTOS_OK
        }
        Ok(DoneEvent::Ignored) => TTOS_OK,
        Err(e) => e,
    }
}

/// Zero-trace wipe of all AI bridge buffers, local slot, model names, and route state (spec rev 8 §8.11).
pub fn wipe() {
    let st = unsafe { STATE.get_mut() };
    zero_bytes(&mut st.model);
    zero_bytes(&mut st.tx_buf);
    zero_bytes(&mut st.rx_scratch);
    zero_bytes(&mut st.answer_buf);
    st.parser.wipe();
    st.com2_present = false;
    st.state = TTAI_STATE_NONE;
    st.model_len = 0;
    st.tx_head = 0;
    st.tx_len = 0;
    st.next_req_id = 0;
    st.cur_req_id = 0;
    st.req_owner = 0;
    st.req_status = TTAI_REQ_DONE;
    st.req_err = 0;
    st.answer_len = 0;

    let loc = unsafe { LOCAL.get_mut() };
    loc.wipe();

    let rt = unsafe { ROUTE.get_mut() };
    rt.wipe();
}
