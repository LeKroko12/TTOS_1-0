// TTOS 1.0 - AI Host Bridge over COM2 UART (spec rev 6 §7.15.1, §8.6)

pub mod parser;

use core::slice;

use crate::abi::{
    SyncCell, TTAI_REQ_DONE, TTAI_REQ_ERROR, TTAI_REQ_RUNNING, TTAI_STATE_BLOCKED,
    TTAI_STATE_CONNECTED, TTAI_STATE_NONE, TTAI_STATE_WAITING, TTOS_AI_ANSWER_MAX,
    TTOS_AI_PROMPT_MAX, TTOS_ERR_AGAIN, TTOS_ERR_INVAL, TTOS_ERR_NETDOWN, TTOS_ERR_NOENT,
    TTOS_ERR_TOOBIG,
};
use crate::klog::{self, LogBuf};
use parser::{BridgeParser, FrameEvent, MAX_MODEL_LEN};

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
    req_status: i32,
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
            req_status: TTAI_REQ_DONE,
            req_last_chunk_ms: 0,
            answer_buf: [0u8; TTOS_AI_ANSWER_MAX],
            answer_len: 0,
        }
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

    fn set_req_error(&mut self, msg: &[u8]) {
        self.req_status = TTAI_REQ_ERROR;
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
            self.set_req_error(b"Kill-Switch aktiv");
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
            self.set_req_error(b"Verbindung verloren");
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
                }
            }
            FrameEvent::EndErr { id, text, text_len } => {
                if self.state == TTAI_STATE_CONNECTED {
                    self.last_valid_rx_ms = now;
                }
                if id == self.cur_req_id && self.req_status == TTAI_REQ_RUNNING {
                    self.set_req_error(&text[..text_len]);
                }
            }
        }
    }
}

static STATE: SyncCell<AiBridgeState> = SyncCell::new(AiBridgeState::new());

/// Crate-internal hook called by `net_sec::ttnet_set_killswitch` for immediate state transition.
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

// =========================================================================
// C FFI Exports (abi/kernel_rust.h A.6)
// =========================================================================

#[no_mangle]
pub extern "C" fn ttai_init(com2_present: bool) {
    let st = unsafe { STATE.get_mut() };
    st.com2_present = com2_present;
    st.model = [0u8; MAX_MODEL_LEN];
    st.model_len = 0;
    st.last_hello_ms = 0;
    st.has_sent_hello = false;
    st.last_ping_ms = 0;
    st.last_valid_rx_ms = 0;
    st.parser.reset();
    st.tx_clear();
    st.next_req_id = 1;
    st.cur_req_id = 0;
    st.req_status = TTAI_REQ_DONE;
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
                    st.set_req_error(b"Zeitueberschreitung");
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
    if !st.com2_present || crate::net_sec::is_killswitch() || st.state != TTAI_STATE_CONNECTED {
        return TTOS_ERR_NETDOWN;
    }
    if st.cur_req_id > 0 && st.req_status == TTAI_REQ_RUNNING {
        return TTOS_ERR_AGAIN;
    }

    // Flush any pending bytes to maximize free staging room
    st.tx_flush();

    let id = st.next_req_id;
    let mut hdr = LogBuf::new();
    hdr.push_str("Q ");
    hdr.push_u32(id as u32);
    hdr.push_str(" ");
    hdr.push_u32(len as u32);
    hdr.push_str("\n");

    let needed = hdr.as_bytes().len() + len;
    if needed > st.tx_free() {
        return TTOS_ERR_AGAIN;
    }

    let prompt_slice = unsafe { slice::from_raw_parts(prompt, len) };
    let _ = st.tx_enqueue(hdr.as_bytes());
    let _ = st.tx_enqueue(prompt_slice);
    st.tx_flush();

    st.next_req_id = if id == i32::MAX { 1 } else { id + 1 };
    st.cur_req_id = id;
    st.req_status = TTAI_REQ_RUNNING;
    st.req_last_chunk_ms = klog::uptime_ms();
    st.answer_len = 0;

    id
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
    let st = unsafe { STATE.get_mut() };
    if id <= 0 || id != st.cur_req_id {
        return TTOS_ERR_NOENT as i64;
    }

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
    take as i64
}

#[no_mangle]
pub extern "C" fn ttai_cancel(id: i32) {
    let st = unsafe { STATE.get_mut() };
    if id <= 0 || id != st.cur_req_id || st.req_status != TTAI_REQ_RUNNING {
        return;
    }
    st.set_req_error(b"abgebrochen");
    if st.com2_present && !crate::net_sec::is_killswitch() && st.state == TTAI_STATE_CONNECTED {
        st.enqueue_cancel(id);
        st.tx_flush();
    }
}
