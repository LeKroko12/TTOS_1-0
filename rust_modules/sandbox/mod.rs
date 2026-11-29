// TTOS 1.0 - Sandbox Capability Policy Engine & Manifest Parser (spec §9)

use core::slice;

use crate::abi::{
    SyncCell, TTOS_CAP_ALL_DEFINED, TTOS_CAP_AUTO_GRANT, TTOS_CAP_CONSOLE, TTOS_CAP_FS_READ,
    TTOS_CAP_FS_SYSTEM, TTOS_CAP_FS_WRITE, TTOS_CAP_GUI, TTOS_CAP_NET, TTOS_CAP_PROC,
    TTOS_CAP_SYSINFO, TTOS_CAP_VAULT, TTSB_ALLOW, TTSB_ASK, TTSB_DENY,
};
use crate::klog::{self, LogBuf};

const MAX_PROCS: usize = 32;
const MAX_NAME_LEN: usize = 31;
const MAX_MANIFEST_LEN: usize = 1024;

#[derive(Clone, Copy)]
struct ProcEntry {
    in_use: bool,
    pid: u32,
    name_len: u8,
    name: [u8; 32],
    declared: u64,
    granted: u64,
    denied: u64,
}

impl ProcEntry {
    const fn empty() -> Self {
        Self {
            in_use: false,
            pid: 0,
            name_len: 0,
            name: [0u8; 32],
            declared: 0,
            granted: 0,
            denied: 0,
        }
    }
}

struct SandboxState {
    procs: [ProcEntry; MAX_PROCS],
}

impl SandboxState {
    const fn new() -> Self {
        Self {
            procs: [ProcEntry::empty(); MAX_PROCS],
        }
    }

    fn find_idx(&self, pid: u32) -> Option<usize> {
        let mut i = 0usize;
        while i < MAX_PROCS {
            if self.procs[i].in_use && self.procs[i].pid == pid {
                return Some(i);
            }
            i += 1;
        }
        None
    }

    fn find_free_idx(&self) -> Option<usize> {
        let mut i = 0usize;
        while i < MAX_PROCS {
            if !self.procs[i].in_use {
                return Some(i);
            }
            i += 1;
        }
        None
    }
}

static STATE: SyncCell<SandboxState> = SyncCell::new(SandboxState::new());

// =========================================================================
// Internal Parsing & Path Helpers
// =========================================================================

fn trim_ascii(mut s: &[u8]) -> &[u8] {
    while !s.is_empty() && matches!(s[0], b' ' | b'\t' | b'\r') {
        s = &s[1..];
    }
    while !s.is_empty() && matches!(s[s.len() - 1], b' ' | b'\t' | b'\r') {
        s = &s[..s.len() - 1];
    }
    s
}

fn keyword_to_cap(tok: &[u8]) -> Option<u64> {
    match tok {
        b"console" => Some(TTOS_CAP_CONSOLE),
        b"gui" => Some(TTOS_CAP_GUI),
        b"fs_read" => Some(TTOS_CAP_FS_READ),
        b"fs_write" => Some(TTOS_CAP_FS_WRITE),
        b"fs_system" => Some(TTOS_CAP_FS_SYSTEM),
        b"proc" => Some(TTOS_CAP_PROC),
        b"sysinfo" => Some(TTOS_CAP_SYSINFO),
        b"net" => Some(TTOS_CAP_NET),
        b"vault" => Some(TTOS_CAP_VAULT),
        _ => None,
    }
}

fn log_unknown(prefix: &str, token: &[u8]) {
    let mut lb = LogBuf::new();
    lb.push_str(prefix);
    lb.push_bytes(token);
    klog::log_bytes(lb.as_bytes());
}

fn parse_manifest(manifest: &[u8], name_out: &mut [u8; 32], name_len_out: &mut u8) -> u64 {
    if manifest.len() > MAX_MANIFEST_LEN {
        klog::log_str("sandbox: manifest exceeds 1024 bytes, truncating");
    }
    let data = &manifest[..manifest.len().min(MAX_MANIFEST_LEN)];
    let mut declared: u64 = 0;

    let mut pos = 0usize;
    while pos < data.len() {
        let line_start = pos;
        while pos < data.len() && data[pos] != b'\n' {
            pos += 1;
        }
        let mut line = &data[line_start..pos];
        if pos < data.len() && data[pos] == b'\n' {
            pos += 1;
        }

        // Strip '#' comment
        let mut cpos = 0usize;
        while cpos < line.len() {
            if line[cpos] == b'#' {
                line = &line[..cpos];
                break;
            }
            cpos += 1;
        }

        let trimmed = trim_ascii(line);
        if trimmed.is_empty() {
            continue;
        }

        // Find '=' separator
        let mut eq_idx: Option<usize> = None;
        let mut k = 0usize;
        while k < trimmed.len() {
            if trimmed[k] == b'=' {
                eq_idx = Some(k);
                break;
            }
            k += 1;
        }

        let Some(eq) = eq_idx else {
            log_unknown("sandbox: malformed manifest line: ", trimmed);
            continue;
        };

        let key = trim_ascii(&trimmed[..eq]);
        let val = trim_ascii(&trimmed[eq + 1..]);

        if key == b"name" {
            if !val.is_empty() {
                let nlen = val.len().min(MAX_NAME_LEN);
                *name_out = [0u8; 32];
                name_out[..nlen].copy_from_slice(&val[..nlen]);
                *name_len_out = nlen as u8;
            }
        } else if key == b"caps" {
            let mut vpos = 0usize;
            while vpos < val.len() {
                let tok_start = vpos;
                while vpos < val.len() && val[vpos] != b',' {
                    vpos += 1;
                }
                let tok = trim_ascii(&val[tok_start..vpos]);
                if vpos < val.len() && val[vpos] == b',' {
                    vpos += 1;
                }
                if tok.is_empty() {
                    continue;
                }
                if let Some(bit) = keyword_to_cap(tok) {
                    declared |= bit;
                } else {
                    log_unknown("sandbox: unknown manifest cap: ", tok);
                }
            }
        } else if key == b"description" {
            // Valid metadata key; ignored by runtime policy.
        } else {
            log_unknown("sandbox: unknown manifest key: ", key);
        }
    }

    declared
}

/// Component-aware path prefix match: `"/homex"` does NOT match `"/home"`.
fn path_matches_prefix(path: &[u8], prefix: &[u8]) -> bool {
    if path.len() < prefix.len() {
        return false;
    }
    if &path[..prefix.len()] != prefix {
        return false;
    }
    path.len() == prefix.len() || path[prefix.len()] == b'/'
}

fn copy_out(text: &[u8], out: *mut u8, cap_len: usize) -> usize {
    if out.is_null() || cap_len == 0 {
        return 0;
    }
    let n = text.len().min(cap_len);
    let dst = unsafe { slice::from_raw_parts_mut(out, n) };
    dst.copy_from_slice(&text[..n]);
    n
}

// =========================================================================
// C FFI Exports (abi/kernel_rust.h A.3)
// =========================================================================

#[no_mangle]
pub extern "C" fn ttsb_init() {
    let st = unsafe { STATE.get_mut() };
    for entry in st.procs.iter_mut() {
        *entry = ProcEntry::empty();
    }
}

#[no_mangle]
pub extern "C" fn ttsb_proc_register(
    pid: u32,
    name_ptr: *const u8,
    name_len: usize,
    manifest_ptr: *const u8,
    manifest_len: usize,
) -> u64 {
    if pid == 0 {
        return 0;
    }
    if name_ptr.is_null() && name_len > 0 {
        return 0;
    }
    if manifest_ptr.is_null() && manifest_len > 0 {
        return 0;
    }

    let st = unsafe { STATE.get_mut() };
    let slot_idx = match st.find_idx(pid) {
        Some(idx) => idx,
        None => match st.find_free_idx() {
            Some(idx) => idx,
            None => {
                klog::log_str("sandbox: process table full");
                return 0;
            }
        },
    };

    let mut name_buf = [0u8; 32];
    let mut stored_name_len = 0u8;
    if !name_ptr.is_null() && name_len > 0 {
        let name_slice = unsafe { slice::from_raw_parts(name_ptr, name_len) };
        let n = name_slice.len().min(MAX_NAME_LEN);
        name_buf[..n].copy_from_slice(&name_slice[..n]);
        stored_name_len = n as u8;
    }

    let declared = if manifest_ptr.is_null() || manifest_len == 0 {
        TTOS_CAP_CONSOLE
    } else {
        let manifest_slice = unsafe { slice::from_raw_parts(manifest_ptr, manifest_len) };
        parse_manifest(manifest_slice, &mut name_buf, &mut stored_name_len)
    };

    let granted = declared & TTOS_CAP_AUTO_GRANT;

    st.procs[slot_idx] = ProcEntry {
        in_use: true,
        pid,
        name_len: stored_name_len,
        name: name_buf,
        declared,
        granted,
        denied: 0,
    };

    declared
}

#[no_mangle]
pub extern "C" fn ttsb_proc_unregister(pid: u32) {
    if pid == 0 {
        return;
    }
    let st = unsafe { STATE.get_mut() };
    if let Some(idx) = st.find_idx(pid) {
        st.procs[idx] = ProcEntry::empty();
    }
}

#[no_mangle]
pub extern "C" fn ttsb_check(pid: u32, cap: u64) -> i32 {
    // Rule 1: kernel context (pid 0) is always allowed
    if pid == 0 {
        return TTSB_ALLOW;
    }
    // Rule 2: cap must be exactly one defined capability bit
    if cap == 0 || (cap & !TTOS_CAP_ALL_DEFINED) != 0 || cap.count_ones() != 1 {
        return TTSB_DENY;
    }
    // Rule 3: unknown pid -> DENY
    let st = unsafe { STATE.get_mut() };
    let Some(idx) = st.find_idx(pid) else {
        return TTSB_DENY;
    };
    // Rule 4: FS_SYSTEM is hard-denied for Ring-3 processes (spec rev 6 §9.1: NET is now ASK)
    if cap == TTOS_CAP_FS_SYSTEM {
        return TTSB_DENY;
    }
    let entry = &st.procs[idx];
    // Rule 5: not declared in manifest -> DENY
    if (entry.declared & cap) == 0 {
        return TTSB_DENY;
    }
    // Rule 6: already granted -> ALLOW
    if (entry.granted & cap) != 0 {
        return TTSB_ALLOW;
    }
    // Rule 7: already denied -> DENY
    if (entry.denied & cap) != 0 {
        return TTSB_DENY;
    }
    // Rule 8: declared, undecided -> ASK
    TTSB_ASK
}

#[no_mangle]
pub extern "C" fn ttsb_resolve(pid: u32, cap: u64, allow: bool) {
    if pid == 0 {
        return;
    }
    let mask = cap & TTOS_CAP_ALL_DEFINED;
    if mask == 0 {
        return;
    }
    let st = unsafe { STATE.get_mut() };
    if let Some(idx) = st.find_idx(pid) {
        let entry = &mut st.procs[idx];
        if allow {
            // Only grant declared capabilities that are not hard-denied (spec rev 6 §9.4: only FS_SYSTEM excluded)
            let eff = mask & entry.declared & !TTOS_CAP_FS_SYSTEM;
            entry.granted |= eff;
            entry.denied &= !eff;
        } else {
            entry.denied |= mask;
            entry.granted &= !mask;
        }
    }
}

/// Crate-internal helper for net_sec (spec rev 6 §8.5): copies the NUL-terminated
/// manifest app name of `pid` into `out` ("kernel" for pid 0) and returns its length.
pub fn app_name(pid: u32, out: &mut [u8; 32]) -> usize {
    *out = [0u8; 32];
    if pid == 0 {
        let k = b"kernel";
        out[..k.len()].copy_from_slice(k);
        return k.len();
    }
    let st = unsafe { STATE.get_mut() };
    if let Some(idx) = st.find_idx(pid) {
        let entry = &st.procs[idx];
        let n = (entry.name_len as usize).min(MAX_NAME_LEN);
        out[..n].copy_from_slice(&entry.name[..n]);
        out[n] = 0;
        return n;
    }
    0
}

#[no_mangle]
pub extern "C" fn ttsb_granted(pid: u32) -> u64 {
    if pid == 0 {
        return TTOS_CAP_ALL_DEFINED;
    }
    let st = unsafe { STATE.get_mut() };
    match st.find_idx(pid) {
        Some(idx) => st.procs[idx].granted,
        None => 0,
    }
}

#[no_mangle]
pub extern "C" fn ttsb_declared(pid: u32) -> u64 {
    if pid == 0 {
        return TTOS_CAP_ALL_DEFINED;
    }
    let st = unsafe { STATE.get_mut() };
    match st.find_idx(pid) {
        Some(idx) => st.procs[idx].declared,
        None => 0,
    }
}

#[no_mangle]
pub extern "C" fn ttsb_cap_for_path(abs_path_ptr: *const u8, len: usize, write: bool) -> u64 {
    if abs_path_ptr.is_null() || len == 0 {
        return TTOS_CAP_FS_SYSTEM;
    }
    let path = unsafe { slice::from_raw_parts(abs_path_ptr, len) };
    if path[0] != b'/' {
        return TTOS_CAP_FS_SYSTEM;
    }

    // Spec §9.3 / A1: component-based path to capability mapping
    if path_matches_prefix(path, b"/home/vault") {
        return TTOS_CAP_VAULT;
    }
    if path_matches_prefix(path, b"/system") || path_matches_prefix(path, b"/models") {
        return TTOS_CAP_FS_SYSTEM;
    }
    if path_matches_prefix(path, b"/home") || path_matches_prefix(path, b"/tmp") {
        return if write {
            TTOS_CAP_FS_WRITE
        } else {
            TTOS_CAP_FS_READ
        };
    }

    // All other paths (/, /apps..., /bin..., /share..., other top-level paths)
    if write {
        TTOS_CAP_FS_SYSTEM
    } else {
        TTOS_CAP_FS_READ
    }
}

#[no_mangle]
pub extern "C" fn ttsb_cap_describe(cap: u64, out: *mut u8, cap_len: usize) -> usize {
    let desc: &[u8] = match cap {
        TTOS_CAP_CONSOLE => b"Konsole verwenden (Ein-/Ausgabe)",
        TTOS_CAP_GUI => b"Fenster auf dem Desktop oeffnen",
        TTOS_CAP_FS_READ => b"Dateien lesen",
        TTOS_CAP_FS_WRITE => b"Dateien in /home und /tmp aendern",
        TTOS_CAP_FS_SYSTEM => b"Systembereiche aendern (/system, /apps, /models)",
        TTOS_CAP_PROC => b"Programme starten und beenden",
        TTOS_CAP_SYSINFO => b"Systeminformationen und Prozessliste lesen",
        TTOS_CAP_NET => b"Netzwerk und KI-Host-Bridge nutzen",
        TTOS_CAP_VAULT => b"Auf den Tresor /home/vault zugreifen",
        _ => return 0,
    };
    copy_out(desc, out, cap_len)
}

#[no_mangle]
pub extern "C" fn ttsb_cap_keyword(cap: u64, out: *mut u8, cap_len: usize) -> usize {
    let kw: &[u8] = match cap {
        TTOS_CAP_CONSOLE => b"console",
        TTOS_CAP_GUI => b"gui",
        TTOS_CAP_FS_READ => b"fs_read",
        TTOS_CAP_FS_WRITE => b"fs_write",
        TTOS_CAP_FS_SYSTEM => b"fs_system",
        TTOS_CAP_PROC => b"proc",
        TTOS_CAP_SYSINFO => b"sysinfo",
        TTOS_CAP_NET => b"net",
        TTOS_CAP_VAULT => b"vault",
        _ => return 0,
    };
    copy_out(kw, out, cap_len)
}
