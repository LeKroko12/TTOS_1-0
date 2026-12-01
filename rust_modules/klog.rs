// TTOS 1.0 - Kernel log & uptime FFI wrappers (abi/kernel_rust.h Section B)

extern "C" {
    fn ttos_k_log(msg_ptr: *const u8, msg_len: usize);
    fn ttos_k_uptime_ms() -> u64;
    fn ttos_k_unix_time() -> u64;
}

/// Logs raw ASCII bytes through the kernel serial logger (`[TTOS][RUST] ...`).
#[inline]
pub fn log_bytes(msg: &[u8]) {
    if msg.is_empty() {
        return;
    }
    unsafe {
        ttos_k_log(msg.as_ptr(), msg.len());
    }
}

/// Logs an ASCII string slice through the kernel serial logger.
#[inline]
pub fn log_str(msg: &str) {
    log_bytes(msg.as_bytes());
}

/// Returns kernel uptime in milliseconds.
#[inline]
pub fn uptime_ms() -> u64 {
    unsafe { ttos_k_uptime_ms() }
}

/// Returns wall-clock unix seconds (0 if unknown).
#[inline]
pub fn unix_time() -> u64 {
    unsafe { ttos_k_unix_time() }
}

/// Fixed-size stack buffer for panic-free, allocation-free log formatting.
pub struct LogBuf {
    buf: [u8; 256],
    len: usize,
}

impl LogBuf {
    pub const fn new() -> Self {
        Self {
            buf: [0u8; 256],
            len: 0,
        }
    }

    pub fn push_bytes(&mut self, bytes: &[u8]) {
        let avail = self.buf.len().saturating_sub(self.len);
        let take = bytes.len().min(avail);
        if take > 0 {
            self.buf[self.len..self.len + take].copy_from_slice(&bytes[..take]);
            self.len += take;
        }
    }

    pub fn push_str(&mut self, s: &str) {
        self.push_bytes(s.as_bytes());
    }

    pub fn push_u32(&mut self, mut val: u32) {
        if val == 0 {
            self.push_bytes(b"0");
            return;
        }
        let mut tmp = [0u8; 10];
        let mut i = tmp.len();
        while val > 0 && i > 0 {
            i -= 1;
            tmp[i] = b'0' + (val % 10) as u8;
            val /= 10;
        }
        self.push_bytes(&tmp[i..]);
    }

    pub fn push_u16(&mut self, val: u16) {
        self.push_u32(val as u32);
    }

    pub fn push_u64(&mut self, mut val: u64) {
        if val == 0 {
            self.push_bytes(b"0");
            return;
        }
        let mut tmp = [0u8; 20];
        let mut i = tmp.len();
        while val > 0 && i > 0 {
            i -= 1;
            tmp[i] = b'0' + (val % 10) as u8;
            val /= 10;
        }
        self.push_bytes(&tmp[i..]);
    }

    pub fn push_i32(&mut self, val: i32) {
        if val < 0 {
            self.push_bytes(b"-");
            self.push_u32(val.unsigned_abs());
        } else {
            self.push_u32(val as u32);
        }
    }

    pub fn push_hex_u64(&mut self, mut val: u64) {
        if val == 0 {
            self.push_bytes(b"0");
            return;
        }
        const HEX: &[u8; 16] = b"0123456789abcdef";
        let mut tmp = [0u8; 16];
        let mut i = tmp.len();
        while val > 0 && i > 0 {
            i -= 1;
            tmp[i] = HEX[(val & 0xF) as usize];
            val >>= 4;
        }
        self.push_bytes(&tmp[i..]);
    }

    pub fn push_ipv4(&mut self, ip: [u8; 4]) {
        self.push_u32(ip[0] as u32);
        self.push_bytes(b".");
        self.push_u32(ip[1] as u32);
        self.push_bytes(b".");
        self.push_u32(ip[2] as u32);
        self.push_bytes(b".");
        self.push_u32(ip[3] as u32);
    }

    pub fn as_bytes(&self) -> &[u8] {
        &self.buf[..self.len]
    }
}
