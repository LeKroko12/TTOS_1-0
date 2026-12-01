// TTOS 1.0 - Sandbox Capability Policy Engine, Manifest Parser & Persistent DB (spec rev 7 §8.9, §8.10, §9)

pub mod db;

use core::slice;

use crate::abi::{
    zero_bytes, zero_raw, SyncCell, TtnetFwRule, TtsbDbEntry, TTNET_FW_RULES_MAX,
    TTOS_CAP_AI, TTOS_CAP_ALL_DEFINED, TTOS_CAP_AUTO_GRANT, TTOS_CAP_CLIPBOARD, TTOS_CAP_CONSOLE,
    TTOS_CAP_FS_READ, TTOS_CAP_FS_SYSTEM, TTOS_CAP_FS_WRITE, TTOS_CAP_GUI, TTOS_CAP_NET,
    TTOS_CAP_NET_RAW, TTOS_CAP_PROC, TTOS_CAP_SYSINFO, TTOS_CAP_SYS_ADMIN, TTOS_CAP_VAULT,
    TTOS_ERR_INVAL, TTOS_ERR_IO, TTOS_ERR_LIMIT, TTOS_ERR_NOENT, TTOS_OK, TTSB_ALLOW, TTSB_ASK,
    TTSB_DB_ENTRIES_MAX, TTSB_DENY, TTSB_PERSISTABLE, TTSB_SYSTEM_GRANT,
};
use crate::crypto::ct_eq;
use crate::klog::{self, LogBuf};

const MAX_PROCS: usize = 32;
const MAX_NAME_LEN: usize = 31;
const MAX_PATH_LEN: usize = 255;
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
    denied_permanent: u64,
    is_system: bool,
    has_identity: bool,
    path_len: u16,
    path: [u8; 256],
    elf_sha256: [u8; 32],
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
            denied_permanent: 0,
            is_system: false,
            has_identity: false,
            path_len: 0,
            path: [0u8; 256],
            elf_sha256: [0u8; 32],
        }
    }

    fn reset_inplace(&mut self) {
        self.in_use = false;
        self.pid = 0;
        self.name_len = 0;
        self.name.fill(0);
        self.declared = 0;
        self.granted = 0;
        self.denied = 0;
        self.denied_permanent = 0;
        self.is_system = false;
        self.has_identity = false;
        self.path_len = 0;
        self.path.fill(0);
        self.elf_sha256.fill(0);
    }
}

const fn empty_db_entry() -> TtsbDbEntry {
    TtsbDbEntry {
        app: [0u8; 32],
        path: [0u8; 256],
        elf_sha256: [0u8; 32],
        allow: 0,
        deny: 0,
        updated: 0,
    }
}

fn clear_db_entry_inplace(e: &mut TtsbDbEntry) {
    e.app.fill(0);
    e.path.fill(0);
    e.elf_sha256.fill(0);
    e.allow = 0;
    e.deny = 0;
    e.updated = 0;
}

const fn empty_fw_rule() -> TtnetFwRule {
    TtnetFwRule {
        id: 0,
        dir: 0,
        action: 0,
        proto: 0,
        flags: 0,
        port: 0,
        _pad1: 0,
        pid: 0,
        app: [0u8; 32],
        hits: 0,
    }
}

struct SandboxState {
    procs: [ProcEntry; MAX_PROCS],
    db_entries: [TtsbDbEntry; TTSB_DB_ENTRIES_MAX],
    db_count: usize,
    db_dirty: bool,
}

impl SandboxState {
    const fn new() -> Self {
        Self {
            procs: [ProcEntry::empty(); MAX_PROCS],
            db_entries: [empty_db_entry(); TTSB_DB_ENTRIES_MAX],
            db_count: 0,
            db_dirty: false,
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

    fn find_db_by_path(&self, path: &[u8]) -> Option<usize> {
        let mut i = 0usize;
        while i < self.db_count {
            if db::entry_path_slice(&self.db_entries[i]) == path {
                return Some(i);
            }
            i += 1;
        }
        None
    }
}

static STATE: SyncCell<SandboxState> = SyncCell::new(SandboxState::new());

// Static scratch buffer for serializing persistent firewall rules (R13: never on stack)
static SERIALIZE_RULES_BUF: SyncCell<[TtnetFwRule; TTNET_FW_RULES_MAX]> =
    SyncCell::new([empty_fw_rule(); TTNET_FW_RULES_MAX]);

/// Crate-internal hook called by `net_sec` when persistent firewall rules or IP config change.
pub fn mark_db_dirty() {
    let st = unsafe { STATE.get_mut() };
    st.db_dirty = true;
}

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
        b"clipboard" => Some(TTOS_CAP_CLIPBOARD),
        b"ai" => Some(TTOS_CAP_AI),
        b"net_raw" => Some(TTOS_CAP_NET_RAW),
        b"sys_admin" => Some(TTOS_CAP_SYS_ADMIN),
        _ => None,
    }
}

fn cap_keyword_slice(cap: u64) -> Option<&'static [u8]> {
    match cap {
        TTOS_CAP_CONSOLE => Some(b"console"),
        TTOS_CAP_GUI => Some(b"gui"),
        TTOS_CAP_FS_READ => Some(b"fs_read"),
        TTOS_CAP_FS_WRITE => Some(b"fs_write"),
        TTOS_CAP_FS_SYSTEM => Some(b"fs_system"),
        TTOS_CAP_PROC => Some(b"proc"),
        TTOS_CAP_SYSINFO => Some(b"sysinfo"),
        TTOS_CAP_NET => Some(b"net"),
        TTOS_CAP_VAULT => Some(b"vault"),
        TTOS_CAP_CLIPBOARD => Some(b"clipboard"),
        TTOS_CAP_AI => Some(b"ai"),
        TTOS_CAP_NET_RAW => Some(b"net_raw"),
        TTOS_CAP_SYS_ADMIN => Some(b"sys_admin"),
        _ => None,
    }
}

fn log_unknown(prefix: &str, token: &[u8]) {
    let mut lb = LogBuf::new();
    lb.push_str(prefix);
    lb.push_bytes(token);
    klog::log_bytes(lb.as_bytes());
}

pub fn parse_manifest(
    manifest: &[u8],
    name_out: &mut [u8; 32],
    name_len_out: &mut u8,
    is_system_out: &mut bool,
) -> u64 {
    *is_system_out = false;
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
        } else if key == b"system" {
            // Spec rev 9 §9.2, §9.11: only system=1 sets the flag; other values ignored.
            if val == b"1" {
                *is_system_out = true;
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
    let mut i = 0;
    while i < MAX_PROCS {
        st.procs[i].reset_inplace();
        i += 1;
    }
    let mut j = 0;
    while j < TTSB_DB_ENTRIES_MAX {
        clear_db_entry_inplace(&mut st.db_entries[j]);
        j += 1;
    }
    st.db_count = 0;
    st.db_dirty = false;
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

    let mut is_system = false;
    let declared = if manifest_ptr.is_null() || manifest_len == 0 {
        TTOS_CAP_CONSOLE
    } else {
        let manifest_slice = unsafe { slice::from_raw_parts(manifest_ptr, manifest_len) };
        parse_manifest(
            manifest_slice,
            &mut name_buf,
            &mut stored_name_len,
            &mut is_system,
        )
    };

    let granted = declared & TTOS_CAP_AUTO_GRANT;

    let slot = &mut st.procs[slot_idx];
    slot.reset_inplace();
    slot.in_use = true;
    slot.pid = pid;
    slot.name_len = stored_name_len;
    slot.name = name_buf;
    slot.declared = declared;
    slot.granted = granted;
    slot.is_system = is_system;

    declared
}

#[no_mangle]
pub extern "C" fn ttsb_proc_unregister(pid: u32) {
    if pid == 0 {
        return;
    }
    let st = unsafe { STATE.get_mut() };
    if let Some(idx) = st.find_idx(pid) {
        st.procs[idx].reset_inplace();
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
    // Rule 4: FS_SYSTEM is hard-denied for Ring-3 processes
    if cap == TTOS_CAP_FS_SYSTEM {
        return TTSB_DENY;
    }
    let entry = &st.procs[idx];
    // Rule 5: not declared in manifest -> DENY
    if (entry.declared & cap) == 0 {
        return TTSB_DENY;
    }
    // Rule 5b: permanently denied in sandbox.db -> DENY (spec rev 7 §8.9)
    if (entry.denied_permanent & cap) != 0 {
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
            // Permanently denied caps cannot be granted via resolve (spec rev 7 §8.9)
            let eff = mask & entry.declared & !TTOS_CAP_FS_SYSTEM & !entry.denied_permanent;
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

    // Spec rev 8 §9.3 / A83: component-based path to capability mapping
    if path_matches_prefix(path, b"/home/vault") {
        return TTOS_CAP_VAULT;
    }
    if path_matches_prefix(path, b"/system") {
        return TTOS_CAP_FS_SYSTEM;
    }
    if path_matches_prefix(path, b"/models") {
        return if write {
            TTOS_CAP_FS_SYSTEM
        } else {
            TTOS_CAP_AI
        };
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
        TTOS_CAP_CLIPBOARD => b"Zwischenablage lesen und schreiben",
        TTOS_CAP_AI => b"KI-Assistent und lokale Modelle verwenden",
        TTOS_CAP_NET_RAW => b"Netzwerkverkehr mitschneiden und Netze scannen",
        TTOS_CAP_SYS_ADMIN => b"System verwalten (Firewall, Rechte, Prozesse, Ausschalten)",
        _ => return 0,
    };
    copy_out(desc, out, cap_len)
}

#[no_mangle]
pub extern "C" fn ttsb_cap_keyword(cap: u64, out: *mut u8, cap_len: usize) -> usize {
    let Some(kw) = cap_keyword_slice(cap) else {
        return 0;
    };
    copy_out(kw, out, cap_len)
}

// =========================================================================
// C FFI Exports - Section A.3b (Persistent Decisions & sandbox.db, §8.9, §8.10)
// =========================================================================

#[no_mangle]
pub extern "C" fn ttsb_proc_identity(
    pid: u32,
    path_ptr: *const u8,
    path_len: usize,
    elf_sha256: *const u8,
) {
    if pid == 0 || path_ptr.is_null() || elf_sha256.is_null() || path_len == 0 || path_len > MAX_PATH_LEN
    {
        return;
    }
    let path = unsafe { slice::from_raw_parts(path_ptr, path_len) };
    if path[0] != b'/' || path.contains(&0) {
        return;
    }
    let hash_slice = unsafe { slice::from_raw_parts(elf_sha256, 32) };

    let st = unsafe { STATE.get_mut() };
    let Some(proc_idx) = st.find_idx(pid) else {
        return;
    };

    st.procs[proc_idx].has_identity = true;
    st.procs[proc_idx].path_len = path_len as u16;
    st.procs[proc_idx].path.fill(0);
    st.procs[proc_idx].path[..path_len].copy_from_slice(path);
    st.procs[proc_idx].elf_sha256.copy_from_slice(hash_slice);

    if let Some(db_idx) = st.find_db_by_path(path) {
        let db_hash = st.db_entries[db_idx].elf_sha256;
        let db_allow = st.db_entries[db_idx].allow;
        let db_deny = st.db_entries[db_idx].deny;
        let db_app_buf = st.db_entries[db_idx].app;
        let db_app_len = db::cstr_len_checked(&db_app_buf).unwrap_or(0);

        let proc_name_len = (st.procs[proc_idx].name_len as usize).min(MAX_NAME_LEN);
        let app_bytes: &[u8] = if db_app_len > 0 {
            &db_app_buf[..db_app_len]
        } else {
            &st.procs[proc_idx].name[..proc_name_len]
        };

        if ct_eq(&db_hash, hash_slice) {
            let declared = st.procs[proc_idx].declared;
            let eff_allow = db_allow & declared & TTSB_PERSISTABLE;
            let eff_deny = db_deny & declared;
            st.procs[proc_idx].granted |= eff_allow;
            st.procs[proc_idx].denied_permanent |= eff_deny;
            st.procs[proc_idx].granted &= !eff_deny;

            let mut lb = LogBuf::new();
            lb.push_str("TTOS_SBDB_APPLY app=");
            lb.push_bytes(app_bytes);
            lb.push_str(" allow=0x");
            lb.push_hex_u64(eff_allow);
            lb.push_str(" deny=0x");
            lb.push_hex_u64(eff_deny);
            lb.push_str(" pid=");
            lb.push_u32(pid);
            klog::log_bytes(lb.as_bytes());
        } else {
            let mut lb = LogBuf::new();
            lb.push_str("TTOS_SBDB_STALE app=");
            lb.push_bytes(app_bytes);
            lb.push_str(" path=");
            lb.push_bytes(path);
            klog::log_bytes(lb.as_bytes());
        }
    }
}

#[no_mangle]
pub extern "C" fn ttsb_can_persist(pid: u32, cap: u64) -> bool {
    if pid == 0 || cap == 0 || cap.count_ones() != 1 || (cap & TTSB_PERSISTABLE) == 0 {
        return false;
    }
    let st = unsafe { STATE.get_mut() };
    let Some(idx) = st.find_idx(pid) else {
        return false;
    };
    let p = &st.procs[idx];
    p.has_identity && (p.declared & cap) != 0
}

#[no_mangle]
pub extern "C" fn ttsb_persist(pid: u32, cap: u64, allow: bool) -> i32 {
    if !ttsb_can_persist(pid, cap) {
        return TTOS_ERR_INVAL;
    }
    let st = unsafe { STATE.get_mut() };
    let Some(proc_idx) = st.find_idx(pid) else {
        return TTOS_ERR_INVAL;
    };

    let path_len = (st.procs[proc_idx].path_len as usize).min(MAX_PATH_LEN);
    let mut path_copy = [0u8; 256];
    path_copy[..path_len].copy_from_slice(&st.procs[proc_idx].path[..path_len]);
    let hash = st.procs[proc_idx].elf_sha256;
    let name_len = (st.procs[proc_idx].name_len as usize).min(MAX_NAME_LEN);
    let mut app_copy = [0u8; 32];
    app_copy[..name_len].copy_from_slice(&st.procs[proc_idx].name[..name_len]);

    let now = klog::unix_time();

    let slot_idx = if let Some(existing) = st.find_db_by_path(&path_copy[..path_len]) {
        if !ct_eq(&st.db_entries[existing].elf_sha256, &hash) {
            // Different hash -> start fresh entry for this path with new hash
            st.db_entries[existing].elf_sha256 = hash;
            st.db_entries[existing].allow = 0;
            st.db_entries[existing].deny = 0;
        }
        st.db_entries[existing].app = app_copy;
        existing
    } else {
        if st.db_count >= TTSB_DB_ENTRIES_MAX {
            return TTOS_ERR_LIMIT;
        }
        let idx = st.db_count;
        st.db_count += 1;
        let e = &mut st.db_entries[idx];
        clear_db_entry_inplace(e);
        e.app = app_copy;
        e.path = path_copy;
        e.elf_sha256 = hash;
        idx
    };

    let e = &mut st.db_entries[slot_idx];
    if allow {
        e.allow |= cap;
        e.deny &= !cap;
    } else {
        e.deny |= cap;
        e.allow &= !cap;
    }
    e.updated = now;
    st.db_dirty = true;

    let mut lb = LogBuf::new();
    lb.push_str("TTOS_SBDB_PERSIST app=");
    lb.push_bytes(&app_copy[..name_len]);
    lb.push_str(" cap=");
    if let Some(kw) = cap_keyword_slice(cap) {
        lb.push_bytes(kw);
    }
    lb.push_str(" allow=");
    lb.push_str(if allow { "1" } else { "0" });
    klog::log_bytes(lb.as_bytes());

    TTOS_OK
}

#[no_mangle]
pub extern "C" fn ttsb_db_list(out: *mut TtsbDbEntry, max: usize) -> usize {
    if out.is_null() || max == 0 {
        return 0;
    }
    let st = unsafe { STATE.get_mut() };
    let take = st.db_count.min(max);
    let dst = unsafe { slice::from_raw_parts_mut(out, take) };
    let mut i = 0;
    while i < take {
        dst[i] = st.db_entries[i];
        i += 1;
    }
    take
}

#[no_mangle]
pub extern "C" fn ttsb_db_set(entry: *const TtsbDbEntry) -> i32 {
    if entry.is_null() {
        return TTOS_ERR_INVAL;
    }
    let mut item = unsafe { *entry };
    if let Err(e) = db::normalize_db_entry(&mut item) {
        return e;
    }
    let path_len = db::cstr_len_checked(&item.path).unwrap_or(0);

    let st = unsafe { STATE.get_mut() };
    if let Some(existing) = st.find_db_by_path(&item.path[..path_len]) {
        st.db_entries[existing] = item;
    } else {
        if st.db_count >= TTSB_DB_ENTRIES_MAX {
            return TTOS_ERR_LIMIT;
        }
        st.db_entries[st.db_count] = item;
        st.db_count += 1;
    }
    st.db_dirty = true;
    TTOS_OK
}

#[no_mangle]
pub extern "C" fn ttsb_db_remove(path_ptr: *const u8, path_len: usize) -> i32 {
    if path_ptr.is_null() || path_len == 0 || path_len > MAX_PATH_LEN {
        return TTOS_ERR_NOENT;
    }
    let path = unsafe { slice::from_raw_parts(path_ptr, path_len) };
    let st = unsafe { STATE.get_mut() };
    let Some(idx) = st.find_db_by_path(path) else {
        return TTOS_ERR_NOENT;
    };

    let mut j = idx;
    while j + 1 < st.db_count {
        st.db_entries[j] = st.db_entries[j + 1];
        j += 1;
    }
    st.db_count -= 1;
    clear_db_entry_inplace(&mut st.db_entries[st.db_count]);
    st.db_dirty = true;
    TTOS_OK
}

#[no_mangle]
pub extern "C" fn ttsb_db_clear() {
    let st = unsafe { STATE.get_mut() };
    let mut i = 0;
    while i < TTSB_DB_ENTRIES_MAX {
        clear_db_entry_inplace(&mut st.db_entries[i]);
        i += 1;
    }
    st.db_count = 0;
    st.db_dirty = true;
}

#[no_mangle]
pub extern "C" fn ttsb_db_dirty() -> bool {
    let st = unsafe { STATE.get_mut() };
    st.db_dirty
}

#[no_mangle]
pub extern "C" fn ttsb_db_serialize(out: *mut u8, cap: usize) -> i64 {
    if out.is_null() {
        return TTOS_ERR_INVAL as i64;
    }
    let st = unsafe { STATE.get_mut() };
    let rules_buf = unsafe { SERIALIZE_RULES_BUF.get_mut() };
    let rcount = crate::net_sec::list_persistent_rules(rules_buf);
    let netcfg = crate::net_sec::get_saved_ipcfg();
    let ai_route = crate::ai_bridge::get_saved_route();

    let out_slice = unsafe { slice::from_raw_parts_mut(out, cap) };
    let res = db::serialize_db(
        &st.db_entries[..st.db_count],
        &rules_buf[..rcount],
        netcfg.as_ref(),
        ai_route,
        out_slice,
    );

    // Wipe scratch rules buffer
    let mut k = 0;
    while k < TTNET_FW_RULES_MAX {
        unsafe {
            zero_raw(
                (&mut rules_buf[k]) as *mut TtnetFwRule as *mut u8,
                core::mem::size_of::<TtnetFwRule>(),
            );
        }
        k += 1;
    }

    match res {
        Ok(total) => {
            st.db_dirty = false;
            total as i64
        }
        Err(e) => e as i64,
    }
}

#[no_mangle]
pub extern "C" fn ttsb_db_load(data: *const u8, len: usize) -> i32 {
    if data.is_null() {
        return TTOS_ERR_IO;
    }
    let slice_in = unsafe { slice::from_raw_parts(data, len) };

    // Strict atomic validation BEFORE mutating any state (spec rev 7 §8.10)
    let hdr = match db::validate_db_image(slice_in) {
        Ok(h) => h,
        Err(e) => return e,
    };

    // Apply grant entries
    let st = unsafe { STATE.get_mut() };
    let mut i = 0;
    while i < hdr.grant_count {
        let mut e = db::read_entry_at(slice_in, hdr.entries_off + i * db::SBDB_ENTRY_SIZE);
        let _ = db::normalize_db_entry(&mut e);
        st.db_entries[i] = e;
        i += 1;
    }
    while i < TTSB_DB_ENTRIES_MAX {
        clear_db_entry_inplace(&mut st.db_entries[i]);
        i += 1;
    }
    st.db_count = hdr.grant_count;

    // Apply persistent firewall rules (EXIST ignored, dirty remains false)
    let mut r = 0;
    while r < hdr.rule_count {
        let rule = db::read_rule_at(slice_in, hdr.rules_off + r * db::SBDB_RULE_SIZE);
        crate::net_sec::add_rule_from_db(&rule);
        r += 1;
    }

    // Apply IPv4 configuration with source = DB (dirty remains false)
    if hdr.has_netcfg {
        let cfg = db::read_ipcfg_at(slice_in, hdr.netcfg_off);
        crate::net_sec::apply_db_ipcfg(&cfg);
    }

    // Apply saved AI route with source = DB if stored (1 = local, 2 = host; 0 = unset)
    if hdr.ai_route == 1 || hdr.ai_route == 2 {
        crate::ai_bridge::apply_db_route(hdr.ai_route as u32);
    }

    st.db_dirty = false;
    TTOS_OK
}

#[no_mangle]
pub extern "C" fn ttsb_db_counts(grants: *mut u32, rules: *mut u32, netcfg: *mut u32) {
    let st = unsafe { STATE.get_mut() };
    if !grants.is_null() {
        unsafe {
            *grants = st.db_count as u32;
        }
    }
    if !rules.is_null() {
        unsafe {
            *rules = crate::net_sec::count_persistent_rules();
        }
    }
    if !netcfg.is_null() {
        unsafe {
            *netcfg = if crate::net_sec::has_saved_ipcfg() {
                1
            } else {
                0
            };
        }
    }
}

// =========================================================================
// C FFI Exports - Section A.3c (System Apps, spec rev 9 §8.14, §9.11)
// =========================================================================

#[no_mangle]
pub extern "C" fn ttsb_proc_system_grant(pid: u32) -> u64 {
    if pid == 0 {
        return 0;
    }
    let st = unsafe { STATE.get_mut() };
    let Some(idx) = st.find_idx(pid) else {
        return 0;
    };
    let entry = &mut st.procs[idx];
    if !entry.is_system {
        return 0;
    }
    let g = entry.declared & TTSB_SYSTEM_GRANT & !entry.denied_permanent;
    entry.granted |= g;
    entry.denied &= !g;
    g
}

/// Zero-trace wipe of all sandbox process tables, identities, DB entries, and scratch buffers (§8.11).
pub fn wipe() {
    let st = unsafe { STATE.get_mut() };
    let mut i = 0;
    while i < MAX_PROCS {
        zero_bytes(&mut st.procs[i].name);
        zero_bytes(&mut st.procs[i].path);
        zero_bytes(&mut st.procs[i].elf_sha256);
        st.procs[i].in_use = false;
        st.procs[i].pid = 0;
        st.procs[i].name_len = 0;
        st.procs[i].declared = 0;
        st.procs[i].granted = 0;
        st.procs[i].denied = 0;
        st.procs[i].denied_permanent = 0;
        st.procs[i].is_system = false;
        st.procs[i].has_identity = false;
        st.procs[i].path_len = 0;
        i += 1;
    }
    let mut j = 0;
    while j < TTSB_DB_ENTRIES_MAX {
        zero_bytes(&mut st.db_entries[j].app);
        zero_bytes(&mut st.db_entries[j].path);
        zero_bytes(&mut st.db_entries[j].elf_sha256);
        st.db_entries[j].allow = 0;
        st.db_entries[j].deny = 0;
        st.db_entries[j].updated = 0;
        j += 1;
    }
    st.db_count = 0;
    st.db_dirty = false;

    let rules_buf = unsafe { SERIALIZE_RULES_BUF.get_mut() };
    let mut k = 0;
    while k < TTNET_FW_RULES_MAX {
        unsafe {
            zero_raw(
                (&mut rules_buf[k]) as *mut TtnetFwRule as *mut u8,
                core::mem::size_of::<TtnetFwRule>(),
            );
        }
        k += 1;
    }
}
