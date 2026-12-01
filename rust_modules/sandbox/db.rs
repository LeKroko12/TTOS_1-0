// TTOS 1.0 - /system/sandbox.db Binary Codec & Validation (spec rev 7 §8.9, §8.10)
// Format: TTSBDB01, version 1, LE C-layout structs, trailing SHA-256.
// Pure no_std functions with small stack frames (R13) for kernel and host tests.

use core::mem::size_of;
use core::ptr;

use crate::abi::{
    TtnetFwRule, TtnetIpcfg, TtsbDbEntry, TTNET_FW_F_PERSIST, TTNET_FW_RULES_MAX,
    TTNET_IPCFG_SRC_DB, TTOS_CAP_ALL_DEFINED, TTOS_ERR_INVAL, TTOS_ERR_IO, TTOS_ERR_TOOBIG,
    TTSB_DB_ENTRIES_MAX, TTSB_PERSISTABLE,
};
use crate::crypto::{ct_eq, sha256};
use crate::net_sec::firewall::validate_fw_rule;
use crate::net_sec::ipcfg::validate_ipcfg;

pub const SBDB_MAGIC: [u8; 8] = *b"TTSBDB01";
pub const SBDB_VERSION: u32 = 1;
pub const SBDB_HEADER_LEN: usize = 32;
pub const SBDB_DIGEST_LEN: usize = 32;
pub const SBDB_ENTRY_SIZE: usize = size_of::<TtsbDbEntry>(); // 344
pub const SBDB_RULE_SIZE: usize = size_of::<TtnetFwRule>(); // 56
pub const SBDB_IPCFG_SIZE: usize = size_of::<TtnetIpcfg>(); // 16
pub const SBDB_MIN_LEN: usize = SBDB_HEADER_LEN + SBDB_DIGEST_LEN; // 64
pub const SBDB_MAX_LEN: usize = SBDB_HEADER_LEN
    + SBDB_ENTRY_SIZE * TTSB_DB_ENTRIES_MAX
    + SBDB_RULE_SIZE * TTNET_FW_RULES_MAX
    + SBDB_IPCFG_SIZE
    + SBDB_DIGEST_LEN; // 12880

const _: () = {
    assert!(SBDB_ENTRY_SIZE == 344);
    assert!(SBDB_RULE_SIZE == 56);
    assert!(SBDB_IPCFG_SIZE == 16);
    assert!(SBDB_MAX_LEN == 12880);
};

/// Returns length before NUL terminator if `buf` is NUL-terminated within its capacity.
pub fn cstr_len_checked(buf: &[u8]) -> Option<usize> {
    let mut i = 0usize;
    while i < buf.len() {
        if buf[i] == 0 {
            return Some(i);
        }
        i += 1;
    }
    None
}

/// Checks that `path` is a normalized absolute path (starts with '/', no '//',
/// no trailing '/' unless "/", and no '.' or '..' components).
pub fn is_normalized_abs_path(path: &[u8]) -> bool {
    if path.is_empty() || path[0] != b'/' {
        return false;
    }
    if path.len() == 1 {
        return true;
    }
    if path[path.len() - 1] == b'/' {
        return false;
    }
    let mut i = 1usize;
    while i < path.len() {
        let start = i;
        while i < path.len() && path[i] != b'/' {
            i += 1;
        }
        let seg = &path[start..i];
        if seg.is_empty() || seg == b"." || seg == b".." {
            return false;
        }
        if i < path.len() && path[i] == b'/' {
            i += 1;
        }
    }
    true
}

/// Validates a single `TtsbDbEntry` per spec rev 7 §8.10 & rev 9 §4.12, §8.14.
pub fn validate_db_entry(entry: &TtsbDbEntry) -> Result<(usize, usize), i32> {
    let Some(app_len) = cstr_len_checked(&entry.app) else {
        return Err(TTOS_ERR_INVAL);
    };
    let Some(path_len) = cstr_len_checked(&entry.path) else {
        return Err(TTOS_ERR_INVAL);
    };
    if !is_normalized_abs_path(&entry.path[..path_len]) {
        return Err(TTOS_ERR_INVAL);
    }
    if (entry.allow & !TTSB_PERSISTABLE) != 0 || (entry.deny & !TTOS_CAP_ALL_DEFINED) != 0 {
        return Err(TTOS_ERR_INVAL);
    }
    if (entry.allow & entry.deny) != 0 {
        return Err(TTOS_ERR_INVAL);
    }
    Ok((app_len, path_len))
}

/// Normalizes trailing bytes after NUL in `app` and `path` to zero.
pub fn normalize_db_entry(entry: &mut TtsbDbEntry) -> Result<(), i32> {
    let (app_len, path_len) = validate_db_entry(entry)?;
    let mut i = app_len;
    while i < entry.app.len() {
        entry.app[i] = 0;
        i += 1;
    }
    let mut j = path_len;
    while j < entry.path.len() {
        entry.path[j] = 0;
        j += 1;
    }
    Ok(())
}

pub fn entry_path_slice(entry: &TtsbDbEntry) -> &[u8] {
    let len = cstr_len_checked(&entry.path).unwrap_or(0);
    &entry.path[..len]
}

pub fn entry_app_slice(entry: &TtsbDbEntry) -> &[u8] {
    let len = cstr_len_checked(&entry.app).unwrap_or(0);
    &entry.app[..len]
}

pub fn read_entry_at(data: &[u8], off: usize) -> TtsbDbEntry {
    unsafe { ptr::read_unaligned(data.as_ptr().add(off) as *const TtsbDbEntry) }
}

pub fn read_rule_at(data: &[u8], off: usize) -> TtnetFwRule {
    unsafe { ptr::read_unaligned(data.as_ptr().add(off) as *const TtnetFwRule) }
}

pub fn read_ipcfg_at(data: &[u8], off: usize) -> TtnetIpcfg {
    unsafe { ptr::read_unaligned(data.as_ptr().add(off) as *const TtnetIpcfg) }
}

/// Serializes grants, persistent firewall rules, optional saved IP config, and saved AI route into `out`.
/// Returns total byte count on success, or `Err(TTOS_ERR_TOOBIG)` / `Err(TTOS_ERR_INVAL)`.
pub fn serialize_db(
    entries: &[TtsbDbEntry],
    rules: &[TtnetFwRule],
    netcfg: Option<&TtnetIpcfg>,
    ai_route: u8,
    out: &mut [u8],
) -> Result<usize, i32> {
    if entries.len() > TTSB_DB_ENTRIES_MAX || rules.len() > TTNET_FW_RULES_MAX || ai_route > 2 {
        return Err(TTOS_ERR_INVAL);
    }
    let g = entries.len();
    let r = rules.len();
    let n = if netcfg.is_some() { 1usize } else { 0usize };
    let total_len = SBDB_HEADER_LEN
        + g * SBDB_ENTRY_SIZE
        + r * SBDB_RULE_SIZE
        + n * SBDB_IPCFG_SIZE
        + SBDB_DIGEST_LEN;

    if out.len() < total_len {
        return Err(TTOS_ERR_TOOBIG);
    }

    // Header (32 bytes, spec rev 8 §8.10: byte 21 = ai_route, bytes 22..32 = 0)
    out[0..8].copy_from_slice(&SBDB_MAGIC);
    out[8..12].copy_from_slice(&SBDB_VERSION.to_le_bytes());
    out[12..16].copy_from_slice(&(total_len as u32).to_le_bytes());
    out[16..18].copy_from_slice(&(g as u16).to_le_bytes());
    out[18..20].copy_from_slice(&(r as u16).to_le_bytes());
    out[20] = n as u8;
    out[21] = ai_route;
    out[22..32].fill(0);

    let mut off = SBDB_HEADER_LEN;

    // Entries
    let mut i = 0usize;
    while i < g {
        unsafe {
            ptr::write_unaligned(out.as_mut_ptr().add(off) as *mut TtsbDbEntry, entries[i]);
        }
        off += SBDB_ENTRY_SIZE;
        i += 1;
    }

    // Persistent firewall rules (id = 0, hits = 0, flags = TTNET_FW_F_PERSIST)
    let mut j = 0usize;
    while j < r {
        let mut rule = rules[j];
        rule.id = 0;
        rule.hits = 0;
        rule.flags = TTNET_FW_F_PERSIST;
        rule._pad1 = 0;
        unsafe {
            ptr::write_unaligned(out.as_mut_ptr().add(off) as *mut TtnetFwRule, rule);
        }
        off += SBDB_RULE_SIZE;
        j += 1;
    }

    // Optional IPv4 config (persist = 1, source = DB)
    if let Some(cfg_ref) = netcfg {
        let mut cfg = *cfg_ref;
        cfg.persist = 1;
        cfg.source = TTNET_IPCFG_SRC_DB;
        unsafe {
            ptr::write_unaligned(out.as_mut_ptr().add(off) as *mut TtnetIpcfg, cfg);
        }
        off += SBDB_IPCFG_SIZE;
    }

    debug_assert!(off + SBDB_DIGEST_LEN == total_len);

    let digest = sha256(&out[..off]);
    out[off..off + SBDB_DIGEST_LEN].copy_from_slice(&digest);
    Ok(total_len)
}

pub struct ValidatedDbHeader {
    pub grant_count: usize,
    pub rule_count: usize,
    pub has_netcfg: bool,
    pub ai_route: u8,
    pub entries_off: usize,
    pub rules_off: usize,
    pub netcfg_off: usize,
}

/// Validates an entire serialized `TTSBDB01` buffer atomically without modifying any global state.
/// On any format, checksum, duplicate-path, rule, or IP-config violation returns `Err(TTOS_ERR_IO)`.
pub fn validate_db_image(data: &[u8]) -> Result<ValidatedDbHeader, i32> {
    if data.len() < SBDB_MIN_LEN || data.len() > SBDB_MAX_LEN {
        return Err(TTOS_ERR_IO);
    }
    if data[0..8] != SBDB_MAGIC {
        return Err(TTOS_ERR_IO);
    }
    let version = u32::from_le_bytes([data[8], data[9], data[10], data[11]]);
    if version != SBDB_VERSION {
        return Err(TTOS_ERR_IO);
    }
    let total_len = u32::from_le_bytes([data[12], data[13], data[14], data[15]]) as usize;
    if total_len != data.len() {
        return Err(TTOS_ERR_IO);
    }
    let g = u16::from_le_bytes([data[16], data[17]]) as usize;
    let r = u16::from_le_bytes([data[18], data[19]]) as usize;
    let has_netcfg = data[20];
    let ai_route = data[21];
    if g > TTSB_DB_ENTRIES_MAX || r > TTNET_FW_RULES_MAX || has_netcfg > 1 || ai_route > 2 {
        return Err(TTOS_ERR_IO);
    }
    // Check reserved bytes 22..32 are zero (byte 21 = ai_route, spec rev 8 §8.10)
    let mut z = 22usize;
    while z < 32 {
        if data[z] != 0 {
            return Err(TTOS_ERR_IO);
        }
        z += 1;
    }

    let expected_len = SBDB_HEADER_LEN
        + g * SBDB_ENTRY_SIZE
        + r * SBDB_RULE_SIZE
        + (has_netcfg as usize) * SBDB_IPCFG_SIZE
        + SBDB_DIGEST_LEN;
    if expected_len != data.len() {
        return Err(TTOS_ERR_IO);
    }

    // Verify SHA-256 over all preceding bytes
    let body_len = data.len() - SBDB_DIGEST_LEN;
    let calc = sha256(&data[..body_len]);
    if !ct_eq(&calc, &data[body_len..]) {
        return Err(TTOS_ERR_IO);
    }

    let entries_off = SBDB_HEADER_LEN;
    let rules_off = entries_off + g * SBDB_ENTRY_SIZE;
    let netcfg_off = rules_off + r * SBDB_RULE_SIZE;

    // Validate every grant entry and check for duplicate paths
    let mut i = 0usize;
    while i < g {
        let ei = read_entry_at(data, entries_off + i * SBDB_ENTRY_SIZE);
        let Ok((_, pi_len)) = validate_db_entry(&ei) else {
            return Err(TTOS_ERR_IO);
        };
        let mut j = 0usize;
        while j < i {
            let ej = read_entry_at(data, entries_off + j * SBDB_ENTRY_SIZE);
            let pj_len = cstr_len_checked(&ej.path).unwrap_or(0);
            if pi_len == pj_len && ei.path[..pi_len] == ej.path[..pj_len] {
                return Err(TTOS_ERR_IO);
            }
            j += 1;
        }
        i += 1;
    }

    // Validate every firewall rule
    let mut k = 0usize;
    while k < r {
        let rule = read_rule_at(data, rules_off + k * SBDB_RULE_SIZE);
        if !validate_fw_rule(&rule) {
            return Err(TTOS_ERR_IO);
        }
        k += 1;
    }

    // Validate IPv4 config if present
    if has_netcfg == 1 {
        let cfg = read_ipcfg_at(data, netcfg_off);
        if validate_ipcfg(&cfg).is_err() {
            return Err(TTOS_ERR_IO);
        }
    }

    Ok(ValidatedDbHeader {
        grant_count: g,
        rule_count: r,
        has_netcfg: has_netcfg == 1,
        ai_route,
        entries_off,
        rules_off,
        netcfg_off,
    })
}
