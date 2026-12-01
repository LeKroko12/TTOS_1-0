// TTOS 1.0 - Pure COM2 AI Host Bridge Protocol 1 Parser (spec rev 6 §7.15.1)
// Host -> Guest frames:
//   HELLO BRIDGE 1 <model>\n
//   PONG\n
//   T <id> <len>\n<bytes>
//   E <id> OK\n
//   E <id> ERR <text>\n

pub const MAX_HEADER_LEN: usize = 80; // including '\n'
pub const MAX_MODEL_LEN: usize = 48;
pub const MAX_CHUNK_LEN: usize = 1024;
pub const MAX_ERR_TEXT_LEN: usize = 60;

#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum FrameEvent {
    Hello {
        model: [u8; MAX_MODEL_LEN],
        model_len: usize,
    },
    Pong,
    ChunkStart {
        id: i32,
        len: usize,
    },
    ChunkByte {
        id: i32,
        byte: u8,
    },
    EndOk {
        id: i32,
    },
    EndErr {
        id: i32,
        text: [u8; MAX_ERR_TEXT_LEN],
        text_len: usize,
    },
}

#[derive(Clone, Copy, PartialEq, Eq)]
enum RxMode {
    Line,
    SkipLine,
    Payload { id: i32, remaining: usize },
}

pub struct BridgeParser {
    mode: RxMode,
    line_buf: [u8; MAX_HEADER_LEN],
    line_len: usize,
}

impl BridgeParser {
    pub const fn new() -> Self {
        Self {
            mode: RxMode::Line,
            line_buf: [0u8; MAX_HEADER_LEN],
            line_len: 0,
        }
    }

    pub fn reset(&mut self) {
        self.mode = RxMode::Line;
        self.line_len = 0;
    }

    pub fn wipe(&mut self) {
        crate::abi::zero_bytes(&mut self.line_buf);
        self.mode = RxMode::Line;
        self.line_len = 0;
    }

    /// Feeds one byte from COM2 into the parser. Returns `Some(FrameEvent)` when a
    /// complete header or payload byte is produced.
    pub fn feed_byte(&mut self, b: u8) -> Option<FrameEvent> {
        match self.mode {
            RxMode::SkipLine => {
                if b == b'\n' {
                    self.mode = RxMode::Line;
                    self.line_len = 0;
                }
                None
            }
            RxMode::Payload { id, remaining } => {
                let rem = remaining - 1;
                if rem == 0 {
                    self.mode = RxMode::Line;
                    self.line_len = 0;
                } else {
                    self.mode = RxMode::Payload { id, remaining: rem };
                }
                Some(FrameEvent::ChunkByte { id, byte: b })
            }
            RxMode::Line => {
                if b == b'\n' {
                    let len = self.line_len;
                    self.line_len = 0;
                    // Strip a single trailing '\r' if present for robustness
                    let eff_len = if len > 0 && self.line_buf[len - 1] == b'\r' {
                        len - 1
                    } else {
                        len
                    };
                    let mut copy = [0u8; MAX_HEADER_LEN];
                    copy[..eff_len].copy_from_slice(&self.line_buf[..eff_len]);
                    let ev = parse_header_line(&copy[..eff_len]);
                    if let Some(FrameEvent::ChunkStart { id, len: plen }) = ev {
                        self.mode = RxMode::Payload { id, remaining: plen };
                    }
                    ev
                } else {
                    // Header line including '\n' must be <= MAX_HEADER_LEN (80)
                    if self.line_len + 1 >= MAX_HEADER_LEN {
                        self.line_len = 0;
                        self.mode = RxMode::SkipLine;
                        return None;
                    }
                    self.line_buf[self.line_len] = b;
                    self.line_len += 1;
                    None
                }
            }
        }
    }
}

fn parse_u32_strict(s: &[u8]) -> Option<u32> {
    if s.is_empty() || s.len() > 10 {
        return None;
    }
    let mut val: u64 = 0;
    for &c in s {
        if !c.is_ascii_digit() {
            return None;
        }
        val = val * 10 + (c - b'0') as u64;
        if val > u32::MAX as u64 {
            return None;
        }
    }
    Some(val as u32)
}

fn parse_i32_pos(s: &[u8]) -> Option<i32> {
    let v = parse_u32_strict(s)?;
    if v == 0 || v > i32::MAX as u32 {
        return None;
    }
    Some(v as i32)
}

fn is_valid_model_char(c: u8) -> bool {
    c.is_ascii_alphanumeric() || matches!(c, b'.' | b'_' | b':' | b'/' | b'-')
}

pub fn parse_header_line(line: &[u8]) -> Option<FrameEvent> {
    if line.is_empty() {
        return None;
    }

    if line == b"PONG" {
        return Some(FrameEvent::Pong);
    }

    if let Some(rest) = line.strip_prefix(b"HELLO BRIDGE 1 ") {
        if rest.is_empty() || rest.len() > MAX_MODEL_LEN {
            return None;
        }
        for &c in rest {
            if !is_valid_model_char(c) {
                return None;
            }
        }
        let mut model = [0u8; MAX_MODEL_LEN];
        model[..rest.len()].copy_from_slice(rest);
        return Some(FrameEvent::Hello {
            model,
            model_len: rest.len(),
        });
    }

    if let Some(rest) = line.strip_prefix(b"T ") {
        let sp = rest.iter().position(|&c| c == b' ')?;
        let id_bytes = &rest[..sp];
        let len_bytes = &rest[sp + 1..];
        let id = parse_i32_pos(id_bytes)?;
        let len = parse_u32_strict(len_bytes)? as usize;
        if len == 0 || len > MAX_CHUNK_LEN {
            return None;
        }
        return Some(FrameEvent::ChunkStart { id, len });
    }

    if let Some(rest) = line.strip_prefix(b"E ") {
        let sp = rest.iter().position(|&c| c == b' ')?;
        let id_bytes = &rest[..sp];
        let tail = &rest[sp + 1..];
        let id = parse_i32_pos(id_bytes)?;
        if tail == b"OK" {
            return Some(FrameEvent::EndOk { id });
        }
        if let Some(err_txt) = tail.strip_prefix(b"ERR ") {
            if err_txt.is_empty() {
                return None;
            }
            let take = err_txt.len().min(MAX_ERR_TEXT_LEN);
            let mut text = [0u8; MAX_ERR_TEXT_LEN];
            let mut i = 0;
            while i < take {
                let c = err_txt[i];
                text[i] = if (0x20..=0x7E).contains(&c) { c } else { b'?' };
                i += 1;
            }
            return Some(FrameEvent::EndErr {
                id,
                text,
                text_len: take,
            });
        }
    }

    None
}
