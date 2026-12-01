// TTOS 1.0 - Packet Capture Ring (spec rev 6 §8.5, §9.5)
// 64 entries x 1514 bytes snaplen, static storage, zero-filled on cap_clear.

use crate::abi::{
    zero_bytes, TtnetCapFilter, TtnetCapMeta, TTNET_CAP_RING, TTNET_CAP_SNAPLEN, TTNET_PROTO_ARP,
    TTOS_ERR_INVAL, TTOS_ERR_LIMIT, TTOS_ERR_NOENT, TTOS_OK,
};
use crate::net_sec::parse::ParsedFrame;

#[derive(Clone, Copy)]
struct CapEntry {
    valid: bool,
    meta: TtnetCapMeta,
    stored_len: usize,
    data: [u8; TTNET_CAP_SNAPLEN],
}

impl CapEntry {
    const fn empty() -> Self {
        Self {
            valid: false,
            meta: TtnetCapMeta {
                seq: 0,
                len: 0,
                time_ms: 0,
                dir: 0,
                proto: 0,
                verdict: 0,
                _pad: 0,
                src_addr: [0; 4],
                dst_addr: [0; 4],
                src_port: 0,
                dst_port: 0,
            },
            stored_len: 0,
            data: [0; TTNET_CAP_SNAPLEN],
        }
    }
}

pub struct CaptureRing {
    owner: u32,
    running: bool,
    filter: TtnetCapFilter,
    next_seq: u32,
    head: usize, // next write slot
    count: usize,
    entries: [CapEntry; TTNET_CAP_RING],
}

impl CaptureRing {
    pub const fn new() -> Self {
        Self {
            owner: 0,
            running: false,
            filter: TtnetCapFilter {
                proto: 0,
                has_addr: 0,
                port: 0,
                addr: [0; 4],
            },
            next_seq: 1,
            head: 0,
            count: 0,
            entries: [CapEntry::empty(); TTNET_CAP_RING],
        }
    }

    pub fn owner(&self) -> u32 {
        self.owner
    }

    pub fn acquire(&mut self, owner: u32, filter: Option<TtnetCapFilter>) -> i32 {
        if owner == 0 {
            return TTOS_ERR_INVAL;
        }
        if self.owner != 0 && self.owner != owner {
            return TTOS_ERR_LIMIT;
        }
        if let Some(f) = filter {
            if f.proto > TTNET_PROTO_ARP || f.has_addr > 1 {
                return TTOS_ERR_INVAL;
            }
            self.filter.proto = f.proto;
            self.filter.has_addr = f.has_addr;
            self.filter.port = f.port;
            self.filter.addr = f.addr;
        } else {
            self.filter.proto = 0;
            self.filter.has_addr = 0;
            self.filter.port = 0;
            self.filter.addr = [0; 4];
        }
        self.owner = owner;
        self.clear();
        self.running = true;
        TTOS_OK
    }

    pub fn release(&mut self, owner: u32, clear: bool) -> i32 {
        if owner == 0 || self.owner != owner {
            return TTOS_ERR_NOENT;
        }
        self.running = false;
        if clear {
            self.clear();
            self.owner = 0;
        }
        TTOS_OK
    }

    pub fn wipe(&mut self) {
        self.running = false;
        self.owner = 0;
        self.filter.proto = 0;
        self.filter.has_addr = 0;
        self.filter.port = 0;
        zero_bytes(&mut self.filter.addr);
        self.next_seq = 1;
        self.clear();
    }

    pub fn is_running(&self) -> bool {
        self.running
    }

    pub fn clear(&mut self) {
        for e in self.entries.iter_mut() {
            e.valid = false;
            e.stored_len = 0;
            e.meta = TtnetCapMeta {
                seq: 0,
                len: 0,
                time_ms: 0,
                dir: 0,
                proto: 0,
                verdict: 0,
                _pad: 0,
                src_addr: [0; 4],
                dst_addr: [0; 4],
                src_port: 0,
                dst_port: 0,
            };
            zero_bytes(&mut e.data);
        }
        self.head = 0;
        self.count = 0;
    }

    fn matches_filter(&self, parsed: &ParsedFrame) -> bool {
        if self.filter.proto != 0 && self.filter.proto != parsed.cap_proto {
            return false;
        }
        if self.filter.has_addr != 0
            && self.filter.addr != parsed.src_addr
            && self.filter.addr != parsed.dst_addr
        {
            return false;
        }
        if self.filter.port != 0
            && self.filter.port != parsed.src_port
            && self.filter.port != parsed.dst_port
        {
            return false;
        }
        true
    }

    pub fn record(&mut self, frame: &[u8], parsed: &ParsedFrame, dir: u8, verdict: u8, now_ms: u64) {
        if !self.running {
            return;
        }
        if !self.matches_filter(parsed) {
            return;
        }

        let seq = self.next_seq;
        self.next_seq = self.next_seq.wrapping_add(1);
        if self.next_seq == 0 {
            self.next_seq = 1;
        }

        let copy_len = frame.len().min(TTNET_CAP_SNAPLEN);
        let slot = &mut self.entries[self.head];
        slot.valid = true;
        slot.meta = TtnetCapMeta {
            seq,
            len: frame.len() as u32,
            time_ms: now_ms,
            dir,
            proto: parsed.cap_proto,
            verdict,
            _pad: 0,
            src_addr: parsed.src_addr,
            dst_addr: parsed.dst_addr,
            src_port: parsed.src_port,
            dst_port: parsed.dst_port,
        };
        slot.stored_len = copy_len;
        slot.data[..copy_len].copy_from_slice(&frame[..copy_len]);

        self.head = (self.head + 1) % TTNET_CAP_RING;
        if self.count < TTNET_CAP_RING {
            self.count += 1;
        }
    }

    /// Returns captured metadata oldest first (spec rev 6 §8.4).
    pub fn list(&self, out: &mut [TtnetCapMeta]) -> usize {
        let take = self.count.min(out.len());
        let oldest = if self.count < TTNET_CAP_RING {
            0
        } else {
            self.head
        };
        let mut i = 0;
        while i < take {
            let idx = (oldest + i) % TTNET_CAP_RING;
            out[i] = self.entries[idx].meta;
            i += 1;
        }
        take
    }

    pub fn data(&self, seq: u32, out: &mut [u8]) -> i32 {
        if seq == 0 {
            return TTOS_ERR_NOENT;
        }
        for e in self.entries.iter() {
            if e.valid && e.meta.seq == seq {
                let take = e.stored_len.min(out.len());
                out[..take].copy_from_slice(&e.data[..take]);
                return take as i32;
            }
        }
        TTOS_ERR_NOENT
    }
}
