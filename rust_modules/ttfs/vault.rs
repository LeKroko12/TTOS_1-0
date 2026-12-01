// TTOS 1.0 - TTFS Vault Header & File Sealing (spec rev 7 §5.11)
// Pure cryptographic logic for Block 6 (TTVAULT1) and sealed files (TTVS).
// Zero allocations, small stack frames (R13), suitable for host unit tests.

use crate::abi::{
    zero_bytes, TTFS_VAULT_PW_MAX, TTFS_VAULT_PW_MIN, TTFS_VAULT_SEAL_OVERHEAD, TTOS_ERR_INVAL,
    TTOS_ERR_IO, TTOS_ERR_PERM, TTOS_ERR_TOOBIG, TTOS_FILE_MAX,
};
use crate::crypto::{aead_decrypt_inplace, aead_encrypt_inplace, pbkdf2_hmac_sha256};

pub const VAULT_HDR_MAGIC: [u8; 8] = *b"TTVAULT1";
pub const VAULT_HDR_VERSION: u32 = 1;
pub const VAULT_KDF_ITERATIONS: u32 = 20_000;
pub const VAULT_KDF_MIN: u32 = 1_000;
pub const VAULT_KDF_MAX: u32 = 1_000_000;
pub const VAULT_AUTOLOCK_MS: u64 = 600_000;

pub const SEAL_MAGIC: [u8; 4] = *b"TTVS";
pub const SEAL_VERSION: u8 = 1;
pub const SEAL_HDR_LEN: usize = 20;
pub const SEAL_TAG_LEN: usize = 16;
pub const VAULT_PLAIN_MAX: usize = TTOS_FILE_MAX - TTFS_VAULT_SEAL_OVERHEAD; // 49116

pub enum VaultHeaderStatus {
    Empty,
    Valid {
        kdf_iterations: u32,
        salt: [u8; 16],
        wrap_nonce: [u8; 12],
        wrapped_key: [u8; 32],
        wrap_tag: [u8; 16],
    },
    Corrupt,
}

/// Inspects a decrypted Block 6 buffer (4096 bytes) according to §5.11.
pub fn parse_vault_header(block: &[u8]) -> VaultHeaderStatus {
    if block.len() < 92 {
        return VaultHeaderStatus::Corrupt;
    }
    let mut all_zero = true;
    let mut i = 0usize;
    while i < block.len() {
        if block[i] != 0 {
            all_zero = false;
            break;
        }
        i += 1;
    }
    if all_zero {
        return VaultHeaderStatus::Empty;
    }

    if block[0..8] != VAULT_HDR_MAGIC {
        return VaultHeaderStatus::Corrupt;
    }
    let version = u32::from_le_bytes([block[8], block[9], block[10], block[11]]);
    if version != VAULT_HDR_VERSION {
        return VaultHeaderStatus::Corrupt;
    }
    let kdf_iterations = u32::from_le_bytes([block[12], block[13], block[14], block[15]]);
    if kdf_iterations < VAULT_KDF_MIN || kdf_iterations > VAULT_KDF_MAX {
        return VaultHeaderStatus::Corrupt;
    }

    let mut salt = [0u8; 16];
    let mut wrap_nonce = [0u8; 12];
    let mut wrapped_key = [0u8; 32];
    let mut wrap_tag = [0u8; 16];
    salt.copy_from_slice(&block[16..32]);
    wrap_nonce.copy_from_slice(&block[32..44]);
    wrapped_key.copy_from_slice(&block[44..76]);
    wrap_tag.copy_from_slice(&block[76..92]);

    VaultHeaderStatus::Valid {
        kdf_iterations,
        salt,
        wrap_nonce,
        wrapped_key,
        wrap_tag,
    }
}

/// Validates password length for setup / password change (4..=128 bytes).
pub fn is_valid_password_len(len: usize) -> bool {
    len >= TTFS_VAULT_PW_MIN && len <= TTFS_VAULT_PW_MAX
}

/// Wraps `vault_key` with `password`, `salt`, `wrap_nonce`, and writes the 4096-byte
/// Block 6 plaintext into `block_out` (zero-filled beyond offset 92).
pub fn encode_vault_header(
    password: &[u8],
    salt: &[u8; 16],
    wrap_nonce: &[u8; 12],
    vault_key: &[u8; 32],
    kdf_iterations: u32,
    block_out: &mut [u8],
) -> Result<(), i32> {
    if block_out.len() < 92 || !is_valid_password_len(password.len()) {
        return Err(TTOS_ERR_INVAL);
    }

    let mut kek = [0u8; 32];
    pbkdf2_hmac_sha256(password, salt, kdf_iterations, &mut kek);

    let mut wrapped = *vault_key;
    let tag = aead_encrypt_inplace(&kek, wrap_nonce, &VAULT_HDR_MAGIC, &mut wrapped);
    zero_bytes(&mut kek);

    block_out.fill(0);
    block_out[0..8].copy_from_slice(&VAULT_HDR_MAGIC);
    block_out[8..12].copy_from_slice(&VAULT_HDR_VERSION.to_le_bytes());
    block_out[12..16].copy_from_slice(&kdf_iterations.to_le_bytes());
    block_out[16..32].copy_from_slice(salt);
    block_out[32..44].copy_from_slice(wrap_nonce);
    block_out[44..76].copy_from_slice(&wrapped);
    block_out[76..92].copy_from_slice(&tag);
    zero_bytes(&mut wrapped);

    Ok(())
}

/// Unwraps the 32-byte vault key from a parsed Block 6 header using `password`.
/// Returns `Ok(vault_key)` or `Err(TTOS_ERR_PERM)` on AEAD verification failure.
pub fn unwrap_vault_key(
    password: &[u8],
    kdf_iterations: u32,
    salt: &[u8; 16],
    wrap_nonce: &[u8; 12],
    wrapped_key: &[u8; 32],
    wrap_tag: &[u8; 16],
) -> Result<[u8; 32], i32> {
    let mut kek = [0u8; 32];
    pbkdf2_hmac_sha256(password, salt, kdf_iterations, &mut kek);

    let mut key_out = *wrapped_key;
    let ok = aead_decrypt_inplace(&kek, wrap_nonce, &VAULT_HDR_MAGIC, &mut key_out, wrap_tag);
    zero_bytes(&mut kek);

    if !ok {
        zero_bytes(&mut key_out);
        return Err(TTOS_ERR_PERM);
    }
    Ok(key_out)
}

/// Returns true if `head` starts with a valid `TTVS` v1 header prefix.
pub fn has_seal_magic(head: &[u8]) -> bool {
    head.len() >= 4 && head[0..4] == SEAL_MAGIC
}

/// Returns true if `head` (at least 8 bytes) has a valid TTVS v1 header and `raw_len >= 36`.
pub fn is_sealed_header_valid(head: &[u8], raw_len: usize) -> bool {
    raw_len >= TTFS_VAULT_SEAL_OVERHEAD
        && head.len() >= 8
        && head[0..4] == SEAL_MAGIC
        && head[4] == SEAL_VERSION
        && head[5] == 0
        && head[6] == 0
        && head[7] == 0
}

/// Seals plaintext currently sitting in `buf[0..plain_len]` IN PLACE into
/// `buf[0..plain_len + 36]`. Returns `Ok(plain_len + 36)`.
pub fn seal_inplace(
    buf: &mut [u8],
    plain_len: usize,
    vault_key: &[u8; 32],
    nonce: &[u8; 12],
    inode_id: u64,
) -> Result<usize, i32> {
    if plain_len > VAULT_PLAIN_MAX {
        return Err(TTOS_ERR_TOOBIG);
    }
    let sealed_len = plain_len + TTFS_VAULT_SEAL_OVERHEAD;
    if buf.len() < sealed_len {
        return Err(TTOS_ERR_TOOBIG);
    }

    // Shift plaintext right by SEAL_HDR_LEN (20 bytes) to make room for header.
    if plain_len > 0 {
        buf.copy_within(0..plain_len, SEAL_HDR_LEN);
    }
    buf[0..4].copy_from_slice(&SEAL_MAGIC);
    buf[4] = SEAL_VERSION;
    buf[5] = 0;
    buf[6] = 0;
    buf[7] = 0;
    buf[8..20].copy_from_slice(nonce);

    let aad = inode_id.to_le_bytes();
    let tag = aead_encrypt_inplace(
        vault_key,
        nonce,
        &aad,
        &mut buf[SEAL_HDR_LEN..SEAL_HDR_LEN + plain_len],
    );
    buf[SEAL_HDR_LEN + plain_len..sealed_len].copy_from_slice(&tag);
    Ok(sealed_len)
}

/// Unseals a file currently in `buf[0..raw_len]` IN PLACE into `buf[0..plain_len]`.
/// Legacy files without the `TTVS` magic are returned unchanged (`Ok(raw_len)`).
/// Corrupt headers or AEAD tag mismatches return `Err(TTOS_ERR_IO)`.
pub fn unseal_inplace(
    buf: &mut [u8],
    raw_len: usize,
    vault_key: &[u8; 32],
    inode_id: u64,
) -> Result<usize, i32> {
    if buf.len() < raw_len {
        return Err(TTOS_ERR_IO);
    }
    if !has_seal_magic(&buf[..raw_len]) {
        // Legacy unsealed file: return unchanged
        return Ok(raw_len);
    }
    if !is_sealed_header_valid(&buf[..raw_len], raw_len) {
        return Err(TTOS_ERR_IO);
    }

    let mut nonce = [0u8; 12];
    nonce.copy_from_slice(&buf[8..20]);
    let plain_len = raw_len - TTFS_VAULT_SEAL_OVERHEAD;
    let mut tag = [0u8; 16];
    tag.copy_from_slice(&buf[SEAL_HDR_LEN + plain_len..raw_len]);

    let aad = inode_id.to_le_bytes();
    let ok = aead_decrypt_inplace(
        vault_key,
        &nonce,
        &aad,
        &mut buf[SEAL_HDR_LEN..SEAL_HDR_LEN + plain_len],
        &tag,
    );
    zero_bytes(&mut nonce);

    if !ok {
        return Err(TTOS_ERR_IO);
    }

    if plain_len > 0 {
        buf.copy_within(SEAL_HDR_LEN..SEAL_HDR_LEN + plain_len, 0);
    }
    zero_bytes(&mut buf[plain_len..raw_len]);
    Ok(plain_len)
}
