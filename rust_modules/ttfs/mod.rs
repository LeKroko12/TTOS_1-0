// TTOS 1.0 - TTFS v2 Encrypted Block File System (spec §5.5, §8.2, abi/kernel_rust.h)
//
// Disk layout (256 blocks x 4 KiB = 1 MiB):
//   Block 0:     Superblock v2 (plaintext, protected by SHA-256 sb_digest)
//   Block 1:     Free-block bitmap (ChaCha20-Poly1305 AEAD encrypted)
//   Blocks 2-5:  Inode table (64 x 256 B, AEAD encrypted)
//   Block 6:     Vault header (TTVAULT1, AEAD encrypted with VMK, spec rev 7 §5.11)
//   Blocks 7-8:  Tag table (plaintext, 256 x 32 B: {tag[16], gen u64 LE, reserved[8]})
//   Blocks 9-255: Data blocks (247 blocks, AEAD encrypted)

pub mod vault;

use core::mem::{offset_of, size_of};
use core::ptr;
use core::slice;

use crate::abi::{
    zero_bytes, SyncCell, TtfsNode, TtfsStats, TTFS_VAULT_LOCKED, TTFS_VAULT_NONE,
    TTFS_VAULT_SEAL_OVERHEAD, TTFS_VAULT_UNLOCKED, TTOS_ERR_EXIST, TTOS_ERR_INVAL, TTOS_ERR_IO,
    TTOS_ERR_ISDIR, TTOS_ERR_LOCKED, TTOS_ERR_NAMETOOLONG, TTOS_ERR_NOENT, TTOS_ERR_NOSPC,
    TTOS_ERR_NOTDIR, TTOS_ERR_NOTEMPTY, TTOS_ERR_PERM, TTOS_ERR_TOOBIG, TTOS_FILE_MAX,
    TTOS_FT_APP, TTOS_FT_DIR, TTOS_FT_FILE, TTOS_FT_NONE, TTOS_NAME_MAX, TTOS_OK,
    TTOS_PERM_SYSTEM_ONLY, TTOS_PERM_USER_READ, TTOS_PERM_USER_WRITE, TTOS_PERM_VAULT_ENC,
};
use crate::crypto::{
    aead_decrypt_inplace, aead_encrypt_inplace, ct_eq, fill_random, mix_entropy,
    pbkdf2_hmac_sha256, sha256,
};
use crate::klog;

pub const BLOCK_SIZE: usize = 4096;
pub const MAX_BLOCKS: usize = 256;
pub const INODE_SIZE: usize = 256;
pub const INODES_PER_BLOCK: usize = BLOCK_SIZE / INODE_SIZE; // 16
pub const INODE_TABLE_BLOCKS: usize = 4; // 64 inodes total
pub const MAX_INODES: usize = INODES_PER_BLOCK * INODE_TABLE_BLOCKS;

pub const BLOCK_SUPERBLOCK: u64 = 0;
pub const BLOCK_BITMAP: u64 = 1;
pub const BLOCK_INODE_START: u64 = 2;
pub const BLOCK_JOURNAL: u64 = 6;
pub const BLOCK_TAG_TABLE_START: u64 = 7;
pub const BLOCK_TAG_TABLE_BLOCKS: u64 = 2;
pub const BLOCK_DATA_START: u64 = 9;

const TAG_ENTRY_SIZE: usize = 32;
const TAGS_PER_BLOCK: usize = BLOCK_SIZE / TAG_ENTRY_SIZE; // 128

const TTFS_MAGIC: [u8; 8] = *b"TTFS_1.0";
const TTFS_VERSION_V2: u32 = 2;
const KDF_ID_PBKDF2_SHA256: u32 = 1;
const DEFAULT_KDF_ITERATIONS: u32 = 20_000;
const MAX_KDF_ITERATIONS: u32 = 1_000_000;
const DEFAULT_PASSPHRASE: &[u8] = b"ttos";
const SB_DIGEST_OFFSET: usize = 0xA8;
const MOUNT_GEN_BUMP: u64 = 1024;

extern "C" {
    fn c_block_read(block_idx: u64, buf_4k: *mut u8) -> bool;
    fn c_block_write(block_idx: u64, buf_4k: *const u8) -> bool;
}

// =========================================================================
// On-Disk Structures (TTFS v2, spec §5.5)
// =========================================================================

#[repr(C)]
#[derive(Clone, Copy)]
pub struct TtfsSuperblock {
    pub magic: [u8; 8],           // 0x00
    pub version: u32,             // 0x08
    pub block_size: u32,          // 0x0C
    pub total_blocks: u64,        // 0x10
    pub inode_count: u64,         // 0x18
    pub kdf_salt: [u8; 32],       // 0x20
    pub master_nonce: [u8; 24],   // 0x40
    pub encrypted_vmk: [u8; 48],  // 0x58 (32 B wrapped VMK + 16 B Poly1305 tag)
    pub kdf_id: u32,              // 0x88 (1 = PBKDF2-HMAC-SHA256)
    pub kdf_iterations: u32,      // 0x8C (default 20_000)
    pub tag_table_start: u64,     // 0x90 (= 7)
    pub tag_table_blocks: u64,    // 0x98 (= 2)
    pub data_start: u64,          // 0xA0 (= 9)
    pub sb_digest: [u8; 32],      // 0xA8 (SHA-256 over 0x00..0xA8)
    pub reserved: [u8; 3896],     // 0xC8..0x1000
}

#[repr(C)]
#[derive(Clone, Copy)]
pub struct TtfsInode {
    pub inode_id: u64,
    pub parent_id: u64,
    pub file_type: u8,
    pub _pad0: [u8; 3],
    pub permissions: u32,
    pub size_bytes: u64,
    pub created_at: u64,
    pub modified_at: u64,
    pub direct_blocks: [u64; 12],
    pub indirect_block: u64,
    pub double_indirect_block: u64,
    pub name_len: u8,
    pub name: [u8; 63],
    pub reserved: [u8; 32],
}

const _: () = {
    assert!(size_of::<TtfsSuperblock>() == BLOCK_SIZE);
    assert!(offset_of!(TtfsSuperblock, magic) == 0x00);
    assert!(offset_of!(TtfsSuperblock, version) == 0x08);
    assert!(offset_of!(TtfsSuperblock, block_size) == 0x0C);
    assert!(offset_of!(TtfsSuperblock, total_blocks) == 0x10);
    assert!(offset_of!(TtfsSuperblock, inode_count) == 0x18);
    assert!(offset_of!(TtfsSuperblock, kdf_salt) == 0x20);
    assert!(offset_of!(TtfsSuperblock, master_nonce) == 0x40);
    assert!(offset_of!(TtfsSuperblock, encrypted_vmk) == 0x58);
    assert!(offset_of!(TtfsSuperblock, kdf_id) == 0x88);
    assert!(offset_of!(TtfsSuperblock, kdf_iterations) == 0x8C);
    assert!(offset_of!(TtfsSuperblock, tag_table_start) == 0x90);
    assert!(offset_of!(TtfsSuperblock, tag_table_blocks) == 0x98);
    assert!(offset_of!(TtfsSuperblock, data_start) == 0xA0);
    assert!(offset_of!(TtfsSuperblock, sb_digest) == 0xA8);
    assert!(offset_of!(TtfsSuperblock, reserved) == 0xC8);
    assert!(size_of::<TtfsInode>() == INODE_SIZE);
};

// =========================================================================
// Runtime State (all 4 KiB scratch buffers in .bss to stay < 2 KiB stack)
// =========================================================================

#[repr(C, align(8))]
struct AlignedBlock([u8; BLOCK_SIZE]);

impl AlignedBlock {
    const fn zeroed() -> Self {
        Self([0u8; BLOCK_SIZE])
    }
}

struct TtfsRuntime {
    initialized: bool,
    corrupt: bool,
    stealth_mode: bool,
    unlocked: bool,
    was_formatted: bool,
    total_blocks: u64,
    gen: u64,
    vmk: [u8; 32],
    verified_reads: u64,
    encrypted_writes: u64,
    vault_state: i32,
    vault_corrupt: bool,
    vault_loaded: bool,
    vault_key: [u8; 32],
    vault_last_access_ms: u64,
    sb_buf: AlignedBlock,
    tag_buf: AlignedBlock,
    bitmap_buf: AlignedBlock,
    inode_buf: AlignedBlock,
    data_buf: AlignedBlock,
    io_tmp: AlignedBlock,
}

static STATE: SyncCell<TtfsRuntime> = SyncCell::new(TtfsRuntime {
    initialized: false,
    corrupt: false,
    stealth_mode: false,
    unlocked: false,
    was_formatted: false,
    total_blocks: MAX_BLOCKS as u64,
    gen: 0,
    vmk: [0u8; 32],
    verified_reads: 0,
    encrypted_writes: 0,
    vault_state: TTFS_VAULT_NONE,
    vault_corrupt: false,
    vault_loaded: false,
    vault_key: [0u8; 32],
    vault_last_access_ms: 0,
    sb_buf: AlignedBlock::zeroed(),
    tag_buf: AlignedBlock::zeroed(),
    bitmap_buf: AlignedBlock::zeroed(),
    inode_buf: AlignedBlock::zeroed(),
    data_buf: AlignedBlock::zeroed(),
    io_tmp: AlignedBlock::zeroed(),
});

// Static 48 KiB work buffer for vault sealing/unsealing (spec rev 7 §8.1 R13)
static VAULT_WORK_BUF: SyncCell<[u8; TTOS_FILE_MAX]> = SyncCell::new([0u8; TTOS_FILE_MAX]);

// =========================================================================
// Helper Conversions & Validation
// =========================================================================

#[inline]
fn block_nonce_v2(block_idx: u64, gen: u64) -> [u8; 12] {
    let mut nonce = [0u8; 12];
    nonce[0..4].copy_from_slice(&(block_idx as u32).to_le_bytes());
    nonce[4..12].copy_from_slice(&gen.to_le_bytes());
    nonce
}

fn is_valid_name(name: &[u8]) -> bool {
    if name.is_empty() || name.len() > TTOS_NAME_MAX {
        return false;
    }
    if name == b"." || name == b".." {
        return false;
    }
    for &b in name {
        if b == b'/' || b == 0 {
            return false;
        }
    }
    true
}

fn inode_to_node(inode: &TtfsInode) -> TtfsNode {
    let mut node = TtfsNode {
        inode_id: inode.inode_id,
        parent_id: inode.parent_id,
        file_type: inode.file_type,
        _pad: [0; 3],
        permissions: inode.permissions,
        size_bytes: inode.size_bytes,
        name: [0u8; 64],
    };
    let nlen = (inode.name_len as usize).min(TTOS_NAME_MAX);
    node.name[..nlen].copy_from_slice(&inode.name[..nlen]);
    node.name[nlen] = 0;
    node
}

#[repr(C)]
#[derive(Clone, Copy)]
struct TtfsSuperblockHead {
    pub magic: [u8; 8],           // 0x00
    pub version: u32,             // 0x08
    pub block_size: u32,          // 0x0C
    pub total_blocks: u64,        // 0x10
    pub inode_count: u64,         // 0x18
    pub kdf_salt: [u8; 32],       // 0x20
    pub master_nonce: [u8; 24],   // 0x40
    pub encrypted_vmk: [u8; 48],  // 0x58
    pub kdf_id: u32,              // 0x88
    pub kdf_iterations: u32,      // 0x8C
    pub tag_table_start: u64,     // 0x90
    pub tag_table_blocks: u64,    // 0x98
    pub data_start: u64,          // 0xA0
    pub sb_digest: [u8; 32],      // 0xA8
}

const _: () = {
    assert!(size_of::<TtfsSuperblockHead>() == 0xC8);
};

fn read_sb_head(buf: &[u8; BLOCK_SIZE]) -> TtfsSuperblockHead {
    unsafe { ptr::read_unaligned(buf.as_ptr() as *const TtfsSuperblockHead) }
}

fn write_sb_head(sb: &TtfsSuperblockHead, buf: &mut [u8; BLOCK_SIZE]) {
    buf[0xC8..BLOCK_SIZE].fill(0);
    unsafe {
        ptr::write_unaligned(buf.as_mut_ptr() as *mut TtfsSuperblockHead, *sb);
    }
}

fn read_inode_slot(buf: &[u8; BLOCK_SIZE], slot: usize) -> TtfsInode {
    unsafe { ptr::read_unaligned(buf.as_ptr().add(slot * INODE_SIZE) as *const TtfsInode) }
}

fn write_inode_slot(buf: &mut [u8; BLOCK_SIZE], slot: usize, inode: &TtfsInode) {
    unsafe {
        ptr::write_unaligned(
            buf.as_mut_ptr().add(slot * INODE_SIZE) as *mut TtfsInode,
            *inode,
        );
    }
}

fn validate_superblock_v2(buf: &[u8; BLOCK_SIZE], max_blocks: u64) -> Option<TtfsSuperblockHead> {
    let sb = read_sb_head(buf);
    if sb.magic != TTFS_MAGIC {
        return None;
    }
    if sb.version != TTFS_VERSION_V2 {
        return None;
    }
    if sb.block_size != BLOCK_SIZE as u32 {
        return None;
    }
    if sb.total_blocks <= BLOCK_DATA_START || sb.total_blocks > max_blocks {
        return None;
    }
    if sb.inode_count != MAX_INODES as u64 {
        return None;
    }
    if sb.kdf_id != KDF_ID_PBKDF2_SHA256 {
        return None;
    }
    if sb.kdf_iterations == 0 || sb.kdf_iterations > MAX_KDF_ITERATIONS {
        return None;
    }
    if sb.tag_table_start != BLOCK_TAG_TABLE_START
        || sb.tag_table_blocks != BLOCK_TAG_TABLE_BLOCKS
        || sb.data_start != BLOCK_DATA_START
    {
        return None;
    }
    let calc_digest = sha256(&buf[..SB_DIGEST_OFFSET]);
    if !ct_eq(&calc_digest, &sb.sb_digest) {
        return None;
    }
    Some(sb)
}

#[derive(Clone, Copy)]
enum BufKind {
    Bitmap,
    Inode,
    Data,
}

impl TtfsRuntime {
    fn check_ready(&self) -> Result<(), i32> {
        if !self.initialized || self.corrupt {
            return Err(TTOS_ERR_IO);
        }
        if !self.unlocked {
            return Err(TTOS_ERR_LOCKED);
        }
        Ok(())
    }

    fn ensure_vault_loaded(&mut self) {
        if !self.unlocked || self.corrupt || self.vault_loaded {
            return;
        }
        if !self.read_encrypted(BLOCK_JOURNAL, BufKind::Data) {
            self.vault_state = TTFS_VAULT_LOCKED;
            self.vault_corrupt = true;
            self.vault_loaded = true;
            return;
        }
        let status = vault::parse_vault_header(&self.data_buf.0);
        zero_bytes(&mut self.data_buf.0);
        match status {
            vault::VaultHeaderStatus::Empty => {
                self.vault_state = TTFS_VAULT_NONE;
                self.vault_corrupt = false;
            }
            vault::VaultHeaderStatus::Valid { .. } => {
                self.vault_state = TTFS_VAULT_LOCKED;
                self.vault_corrupt = false;
            }
            vault::VaultHeaderStatus::Corrupt => {
                self.vault_state = TTFS_VAULT_LOCKED;
                self.vault_corrupt = true;
            }
        }
        self.vault_loaded = true;
    }

    fn check_vault_autolock(&mut self) {
        self.ensure_vault_loaded();
        if self.vault_state == TTFS_VAULT_UNLOCKED {
            let now = klog::uptime_ms();
            if now.saturating_sub(self.vault_last_access_ms) > vault::VAULT_AUTOLOCK_MS {
                zero_bytes(&mut self.vault_key);
                self.vault_state = TTFS_VAULT_LOCKED;
                self.vault_last_access_ms = 0;
                klog::log_str("TTOS_VAULT autolock");
            }
        }
    }

    fn lock_vault_inner(&mut self, log_it: bool) {
        zero_bytes(&mut self.vault_key);
        self.vault_last_access_ms = 0;
        if self.vault_state != TTFS_VAULT_NONE {
            self.vault_state = TTFS_VAULT_LOCKED;
            if log_it {
                klog::log_str("TTOS_VAULT lock");
            }
        }
    }

    fn effective_file_size(&mut self, inode: &TtfsInode) -> u64 {
        if inode.file_type != TTOS_FT_DIR
            && (inode.permissions & TTOS_PERM_VAULT_ENC) != 0
            && self.vault_state == TTFS_VAULT_UNLOCKED
            && inode.size_bytes >= TTFS_VAULT_SEAL_OVERHEAD as u64
        {
            let first_blk = inode.direct_blocks[0];
            if first_blk >= BLOCK_DATA_START && first_blk < self.total_blocks {
                if self.read_encrypted(first_blk, BufKind::Data) {
                    let sealed = vault::is_sealed_header_valid(
                        &self.data_buf.0[..8],
                        inode.size_bytes as usize,
                    );
                    zero_bytes(&mut self.data_buf.0);
                    if sealed {
                        return inode.size_bytes - TTFS_VAULT_SEAL_OVERHEAD as u64;
                    }
                }
            }
        }
        inode.size_bytes
    }

    fn read_raw_blocks(&mut self, inode: &TtfsInode, dst: &mut [u8]) -> Result<usize, i32> {
        let total = (inode.size_bytes as usize).min(dst.len());
        let mut copied = 0usize;
        let mut blk_slot = 0usize;
        while copied < total && blk_slot < 12 {
            let data_blk = inode.direct_blocks[blk_slot];
            if data_blk == 0 {
                break;
            }
            if !self.read_encrypted(data_blk, BufKind::Data) {
                return Err(TTOS_ERR_IO);
            }
            let take = (total - copied).min(BLOCK_SIZE);
            dst[copied..copied + take].copy_from_slice(&self.data_buf.0[..take]);
            zero_bytes(&mut self.data_buf.0);
            copied += take;
            blk_slot += 1;
        }
        Ok(copied)
    }

    fn overwrite_raw_blocks(
        &mut self,
        inode_id: u64,
        inode: &mut TtfsInode,
        data: &[u8],
    ) -> Result<(), i32> {
        let data_len = data.len();
        if data_len > TTOS_FILE_MAX {
            return Err(TTOS_ERR_TOOBIG);
        }

        let mut old_blocks = [0u64; 12];
        let mut old_count = 0usize;
        for &b in &inode.direct_blocks {
            if b >= BLOCK_DATA_START && b < self.total_blocks {
                old_blocks[old_count] = b;
                old_count += 1;
            }
        }

        let needed_blocks = if data_len == 0 {
            0
        } else {
            (data_len + BLOCK_SIZE - 1) / BLOCK_SIZE
        };

        let mut final_blocks = [0u64; 12];
        let mut extra_blocks = [0u64; 12];
        let mut extra_count = 0usize;

        if needed_blocks > old_count {
            extra_count = needed_blocks - old_count;
            self.find_free_blocks(extra_count, &mut extra_blocks)?;
            final_blocks[..old_count].copy_from_slice(&old_blocks[..old_count]);
            final_blocks[old_count..needed_blocks].copy_from_slice(&extra_blocks[..extra_count]);
        } else {
            final_blocks[..needed_blocks].copy_from_slice(&old_blocks[..needed_blocks]);
        }

        let mut offset = 0usize;
        for slot in 0..needed_blocks {
            self.data_buf.0.fill(0);
            let take = (data.len() - offset).min(BLOCK_SIZE);
            self.data_buf.0[..take].copy_from_slice(&data[offset..offset + take]);
            let ok = self.write_encrypted(final_blocks[slot], BufKind::Data);
            zero_bytes(&mut self.data_buf.0);
            if !ok {
                return Err(TTOS_ERR_IO);
            }
            offset += take;
        }

        if old_count > needed_blocks {
            for slot in needed_blocks..old_count {
                self.data_buf.0.fill(0);
                if !self.write_encrypted(old_blocks[slot], BufKind::Data) {
                    return Err(TTOS_ERR_IO);
                }
            }
        }

        if extra_count > 0 || old_count > needed_blocks {
            if !self.read_encrypted(BLOCK_BITMAP, BufKind::Bitmap) {
                return Err(TTOS_ERR_IO);
            }
            for slot in 0..extra_count {
                let blk = extra_blocks[slot];
                let byte_i = (blk / 8) as usize;
                let bit_i = (blk % 8) as u8;
                self.bitmap_buf.0[byte_i] |= 1u8 << bit_i;
            }
            for slot in needed_blocks..old_count {
                let blk = old_blocks[slot];
                let byte_i = (blk / 8) as usize;
                let bit_i = (blk % 8) as u8;
                self.bitmap_buf.0[byte_i] &= !(1u8 << bit_i);
            }
            if !self.write_encrypted(BLOCK_BITMAP, BufKind::Bitmap) {
                return Err(TTOS_ERR_IO);
            }
        }

        inode.direct_blocks = final_blocks;
        inode.size_bytes = data_len as u64;
        inode.modified_at = 0;

        self.put_inode(inode_id, inode)
    }

    fn scan_max_gen(&mut self) -> Option<u64> {
        let mut max_gen: u64 = 0;
        for tb in 0..BLOCK_TAG_TABLE_BLOCKS {
            let ok = unsafe {
                c_block_read(BLOCK_TAG_TABLE_START + tb, self.tag_buf.0.as_mut_ptr())
            };
            if !ok {
                return None;
            }
            for entry_idx in 0..TAGS_PER_BLOCK {
                let off = entry_idx * TAG_ENTRY_SIZE;
                let gen = u64::from_le_bytes([
                    self.tag_buf.0[off + 16],
                    self.tag_buf.0[off + 17],
                    self.tag_buf.0[off + 18],
                    self.tag_buf.0[off + 19],
                    self.tag_buf.0[off + 20],
                    self.tag_buf.0[off + 21],
                    self.tag_buf.0[off + 22],
                    self.tag_buf.0[off + 23],
                ]);
                if gen > max_gen {
                    max_gen = gen;
                }
            }
        }
        Some(max_gen)
    }

    fn read_encrypted(&mut self, block_idx: u64, dst_kind: BufKind) -> bool {
        if !self.unlocked
            || self.corrupt
            || block_idx == BLOCK_SUPERBLOCK
            || block_idx == BLOCK_TAG_TABLE_START
            || block_idx == BLOCK_TAG_TABLE_START + 1
            || block_idx >= self.total_blocks
        {
            return false;
        }

        let tag_blk = BLOCK_TAG_TABLE_START + (block_idx / TAGS_PER_BLOCK as u64);
        let entry_in_blk = (block_idx as usize) % TAGS_PER_BLOCK;
        let off = entry_in_blk * TAG_ENTRY_SIZE;

        unsafe {
            if !c_block_read(tag_blk, self.tag_buf.0.as_mut_ptr()) {
                return false;
            }
        }

        let mut tag = [0u8; 16];
        tag.copy_from_slice(&self.tag_buf.0[off..off + 16]);
        let gen = u64::from_le_bytes([
            self.tag_buf.0[off + 16],
            self.tag_buf.0[off + 17],
            self.tag_buf.0[off + 18],
            self.tag_buf.0[off + 19],
            self.tag_buf.0[off + 20],
            self.tag_buf.0[off + 21],
            self.tag_buf.0[off + 22],
            self.tag_buf.0[off + 23],
        ]);

        let dst: &mut [u8; BLOCK_SIZE] = match dst_kind {
            BufKind::Bitmap => &mut self.bitmap_buf.0,
            BufKind::Inode => &mut self.inode_buf.0,
            BufKind::Data => &mut self.data_buf.0,
        };

        unsafe {
            if !c_block_read(block_idx, dst.as_mut_ptr()) {
                return false;
            }
        }

        let nonce = block_nonce_v2(block_idx, gen);
        let aad = block_idx.to_le_bytes();
        if !aead_decrypt_inplace(&self.vmk, &nonce, &aad, dst, &tag) {
            zero_bytes(dst);
            return false;
        }

        self.verified_reads = self.verified_reads.wrapping_add(1);
        true
    }

    fn write_encrypted(&mut self, block_idx: u64, src_kind: BufKind) -> bool {
        if !self.unlocked
            || self.corrupt
            || block_idx == BLOCK_SUPERBLOCK
            || block_idx == BLOCK_TAG_TABLE_START
            || block_idx == BLOCK_TAG_TABLE_START + 1
            || block_idx >= self.total_blocks
        {
            return false;
        }

        match src_kind {
            BufKind::Bitmap => self.io_tmp.0.copy_from_slice(&self.bitmap_buf.0),
            BufKind::Inode => self.io_tmp.0.copy_from_slice(&self.inode_buf.0),
            BufKind::Data => self.io_tmp.0.copy_from_slice(&self.data_buf.0),
        }

        self.gen = self.gen.wrapping_add(1);
        let write_gen = self.gen;
        let nonce = block_nonce_v2(block_idx, write_gen);
        let aad = block_idx.to_le_bytes();
        let tag = aead_encrypt_inplace(&self.vmk, &nonce, &aad, &mut self.io_tmp.0);

        let tag_blk = BLOCK_TAG_TABLE_START + (block_idx / TAGS_PER_BLOCK as u64);
        let entry_in_blk = (block_idx as usize) % TAGS_PER_BLOCK;
        let off = entry_in_blk * TAG_ENTRY_SIZE;

        unsafe {
            if !c_block_write(block_idx, self.io_tmp.0.as_ptr()) {
                return false;
            }
            if !c_block_read(tag_blk, self.tag_buf.0.as_mut_ptr()) {
                return false;
            }
        }

        self.tag_buf.0[off..off + 16].copy_from_slice(&tag);
        self.tag_buf.0[off + 16..off + 24].copy_from_slice(&write_gen.to_le_bytes());
        self.tag_buf.0[off + 24..off + 32].fill(0);

        unsafe {
            if !c_block_write(tag_blk, self.tag_buf.0.as_ptr()) {
                return false;
            }
        }

        self.encrypted_writes = self.encrypted_writes.wrapping_add(1);
        true
    }

    fn get_inode(&mut self, inode_id: u64) -> Result<TtfsInode, i32> {
        if inode_id == 0 || inode_id as usize > MAX_INODES {
            return Err(TTOS_ERR_NOENT);
        }
        let idx = (inode_id - 1) as usize;
        let blk_off = (idx / INODES_PER_BLOCK) as u64;
        let slot = idx % INODES_PER_BLOCK;

        if !self.read_encrypted(BLOCK_INODE_START + blk_off, BufKind::Inode) {
            return Err(TTOS_ERR_IO);
        }
        let inode = read_inode_slot(&self.inode_buf.0, slot);
        if inode.file_type == TTOS_FT_NONE {
            return Err(TTOS_ERR_NOENT);
        }
        Ok(inode)
    }

    fn put_inode(&mut self, inode_id: u64, inode: &TtfsInode) -> Result<(), i32> {
        if inode_id == 0 || inode_id as usize > MAX_INODES {
            return Err(TTOS_ERR_INVAL);
        }
        let idx = (inode_id - 1) as usize;
        let blk_off = (idx / INODES_PER_BLOCK) as u64;
        let slot = idx % INODES_PER_BLOCK;

        if !self.read_encrypted(BLOCK_INODE_START + blk_off, BufKind::Inode) {
            return Err(TTOS_ERR_IO);
        }
        write_inode_slot(&mut self.inode_buf.0, slot, inode);
        if !self.write_encrypted(BLOCK_INODE_START + blk_off, BufKind::Inode) {
            return Err(TTOS_ERR_IO);
        }
        Ok(())
    }

    fn lookup_child(&mut self, dir_inode: u64, name: &[u8]) -> Result<Option<u64>, i32> {
        for b in 0..INODE_TABLE_BLOCKS as u64 {
            if !self.read_encrypted(BLOCK_INODE_START + b, BufKind::Inode) {
                return Err(TTOS_ERR_IO);
            }
            for slot in 0..INODES_PER_BLOCK {
                let inode = read_inode_slot(&self.inode_buf.0, slot);
                if inode.file_type != TTOS_FT_NONE
                    && inode.inode_id != 1
                    && inode.parent_id == dir_inode
                {
                    let nlen = (inode.name_len as usize).min(TTOS_NAME_MAX);
                    if &inode.name[..nlen] == name {
                        return Ok(Some(inode.inode_id));
                    }
                }
            }
        }
        Ok(None)
    }

    fn find_free_inode(&mut self) -> Result<u64, i32> {
        for blk_off in 0..INODE_TABLE_BLOCKS as u64 {
            if !self.read_encrypted(BLOCK_INODE_START + blk_off, BufKind::Inode) {
                return Err(TTOS_ERR_IO);
            }
            for slot in 0..INODES_PER_BLOCK {
                let inode = read_inode_slot(&self.inode_buf.0, slot);
                if inode.file_type == TTOS_FT_NONE {
                    return Ok(blk_off * (INODES_PER_BLOCK as u64) + (slot as u64) + 1);
                }
            }
        }
        Err(TTOS_ERR_NOSPC)
    }

    fn find_free_blocks(&mut self, count: usize, out: &mut [u64; 12]) -> Result<usize, i32> {
        if count == 0 {
            return Ok(0);
        }
        if count > 12 {
            return Err(TTOS_ERR_TOOBIG);
        }
        if !self.read_encrypted(BLOCK_BITMAP, BufKind::Bitmap) {
            return Err(TTOS_ERR_IO);
        }
        let mut found = 0usize;
        for idx in BLOCK_DATA_START..self.total_blocks {
            let byte_i = (idx / 8) as usize;
            let bit_i = (idx % 8) as u8;
            if (self.bitmap_buf.0[byte_i] & (1u8 << bit_i)) == 0 {
                out[found] = idx;
                found += 1;
                if found == count {
                    return Ok(found);
                }
            }
        }
        Err(TTOS_ERR_NOSPC)
    }

    fn create_node(
        &mut self,
        parent_id: u64,
        name: &[u8],
        file_type: u8,
        permissions: u32,
        data: &[u8],
    ) -> u64 {
        if file_type == TTOS_FT_NONE || !is_valid_name(name) {
            return 0;
        }
        if file_type != TTOS_FT_DIR && data.len() > TTOS_FILE_MAX {
            return 0;
        }

        let is_vault_file = file_type != TTOS_FT_DIR && (permissions & TTOS_PERM_VAULT_ENC) != 0;
        if is_vault_file {
            self.check_vault_autolock();
            if self.vault_state == TTFS_VAULT_LOCKED {
                return 0;
            }
            if self.vault_state == TTFS_VAULT_UNLOCKED && data.len() > vault::VAULT_PLAIN_MAX {
                return 0;
            }
        }

        // Verify parent exists and is a directory
        let parent = match self.get_inode(parent_id) {
            Ok(p) => p,
            Err(_) => return 0,
        };
        if parent.file_type != TTOS_FT_DIR {
            return 0;
        }

        // Spec §8.2: fail if name already exists in dir_inode
        match self.lookup_child(parent_id, name) {
            Ok(Some(_)) | Err(_) => return 0,
            Ok(None) => {}
        }

        let free_id = match self.find_free_inode() {
            Ok(id) => id,
            Err(_) => return 0,
        };

        let seal_now = is_vault_file && self.vault_state == TTFS_VAULT_UNLOCKED;
        let payload_len: usize;
        if seal_now {
            let work = unsafe { VAULT_WORK_BUF.get_mut() };
            if !data.is_empty() {
                work[..data.len()].copy_from_slice(data);
            }
            let mut nonce = [0u8; 12];
            fill_random(&mut nonce, &free_id.to_le_bytes());
            match vault::seal_inplace(work, data.len(), &self.vault_key, &nonce, free_id) {
                Ok(sl) => payload_len = sl,
                Err(_) => {
                    zero_bytes(&mut nonce);
                    zero_bytes(&mut work[..data.len()]);
                    return 0;
                }
            }
            zero_bytes(&mut nonce);
        } else {
            payload_len = if file_type == TTOS_FT_DIR { 0 } else { data.len() };
        }

        let needed_blocks = if file_type != TTOS_FT_DIR && payload_len > 0 {
            (payload_len + BLOCK_SIZE - 1) / BLOCK_SIZE
        } else {
            0
        };

        let mut alloc_blocks = [0u64; 12];
        if needed_blocks > 0 {
            if self.find_free_blocks(needed_blocks, &mut alloc_blocks).is_err() {
                if seal_now {
                    let work = unsafe { VAULT_WORK_BUF.get_mut() };
                    zero_bytes(&mut work[..payload_len]);
                }
                return 0;
            }
            let src_slice: &[u8] = if seal_now {
                let work = unsafe { VAULT_WORK_BUF.get_mut() };
                &work[..payload_len]
            } else {
                data
            };
            // Write encrypted data blocks first; bitmap is still clean if a write fails
            let mut offset = 0usize;
            for blk_slot in 0..needed_blocks {
                self.data_buf.0.fill(0);
                let take = (payload_len - offset).min(BLOCK_SIZE);
                self.data_buf.0[..take].copy_from_slice(&src_slice[offset..offset + take]);
                let ok = self.write_encrypted(alloc_blocks[blk_slot], BufKind::Data);
                zero_bytes(&mut self.data_buf.0);
                if !ok {
                    if seal_now {
                        let work = unsafe { VAULT_WORK_BUF.get_mut() };
                        zero_bytes(&mut work[..payload_len]);
                    }
                    return 0;
                }
                offset += take;
            }
            if seal_now {
                let work = unsafe { VAULT_WORK_BUF.get_mut() };
                zero_bytes(&mut work[..payload_len]);
            }

            // Mark allocated blocks in bitmap
            if !self.read_encrypted(BLOCK_BITMAP, BufKind::Bitmap) {
                return 0;
            }
            for blk_slot in 0..needed_blocks {
                let blk = alloc_blocks[blk_slot];
                let byte_i = (blk / 8) as usize;
                let bit_i = (blk % 8) as u8;
                self.bitmap_buf.0[byte_i] |= 1u8 << bit_i;
            }
            if !self.write_encrypted(BLOCK_BITMAP, BufKind::Bitmap) {
                return 0;
            }
        } else if seal_now {
            let work = unsafe { VAULT_WORK_BUF.get_mut() };
            zero_bytes(&mut work[..payload_len]);
        }

        let mut new_inode = TtfsInode {
            inode_id: free_id,
            parent_id,
            file_type,
            _pad0: [0; 3],
            permissions,
            size_bytes: if file_type == TTOS_FT_DIR {
                0
            } else {
                payload_len as u64
            },
            created_at: 0,
            modified_at: 0,
            direct_blocks: alloc_blocks,
            indirect_block: 0,
            double_indirect_block: 0,
            name_len: name.len() as u8,
            name: [0u8; 63],
            reserved: [0u8; 32],
        };
        new_inode.name[..name.len()].copy_from_slice(name);

        if self.put_inode(free_id, &new_inode).is_err() {
            return 0;
        }
        if seal_now {
            self.vault_last_access_ms = klog::uptime_ms();
        }
        free_id
    }

    fn populate_initial_vfs(&mut self) {
        // Inode 1 is always Root "/"
        let mut root_name = [0u8; 63];
        root_name[0] = b'/';
        let root = TtfsInode {
            inode_id: 1,
            parent_id: 1,
            file_type: TTOS_FT_DIR,
            _pad0: [0; 3],
            permissions: TTOS_PERM_USER_READ,
            size_bytes: 0,
            created_at: 0,
            modified_at: 0,
            direct_blocks: [0u64; 12],
            indirect_block: 0,
            double_indirect_block: 0,
            name_len: 1,
            name: root_name,
            reserved: [0u8; 32],
        };
        let _ = self.put_inode(1, &root);

        let sys_id = self.create_node(1, b"system", TTOS_FT_DIR, TTOS_PERM_SYSTEM_ONLY, b"");
        let apps_id = self.create_node(1, b"apps", TTOS_FT_DIR, TTOS_PERM_USER_READ, b"");
        let home_id = self.create_node(
            1,
            b"home",
            TTOS_FT_DIR,
            TTOS_PERM_USER_READ | TTOS_PERM_USER_WRITE,
            b"",
        );
        let models_id = self.create_node(1, b"models", TTOS_FT_DIR, TTOS_PERM_USER_READ, b"");
        let tmp_id = self.create_node(
            1,
            b"tmp",
            TTOS_FT_DIR,
            TTOS_PERM_USER_READ | TTOS_PERM_USER_WRITE,
            b"",
        );

        let proj_id = self.create_node(
            home_id,
            b"projects",
            TTOS_FT_DIR,
            TTOS_PERM_USER_READ | TTOS_PERM_USER_WRITE,
            b"",
        );
        let docs_id = self.create_node(
            home_id,
            b"documents",
            TTOS_FT_DIR,
            TTOS_PERM_USER_READ | TTOS_PERM_USER_WRITE,
            b"",
        );
        let sec_id = self.create_node(
            home_id,
            b"security_reports",
            TTOS_FT_DIR,
            TTOS_PERM_USER_READ | TTOS_PERM_USER_WRITE,
            b"",
        );
        let vault_id = self.create_node(home_id, b"vault", TTOS_FT_DIR, TTOS_PERM_VAULT_ENC, b"");

        // Populate /system
        self.create_node(
            sys_id,
            b"ttos.conf",
            TTOS_FT_FILE,
            TTOS_PERM_SYSTEM_ONLY,
            b"kernel=ttos-1.0\nfs=TTFS_v2\ncipher=ChaCha20-Poly1305\nblock_size=4096\n",
        );
        self.create_node(
            sys_id,
            b"theme.cfg",
            TTOS_FT_FILE,
            TTOS_PERM_USER_READ,
            b"default_theme=clean_light\naccent=#007AFF\ndark_accent=#0A84FF\n",
        );

        // Populate /apps
        let app_names: [&[u8]; 7] = [
            b"TT-Term.ttapp",
            b"TT-Code.ttapp",
            b"TT-Files.ttapp",
            b"TT-Sec.ttapp",
            b"TT-AI.ttapp",
            b"TT-Monitor.ttapp",
            b"TT-Settings.ttapp",
        ];
        for &app in &app_names {
            self.create_node(
                apps_id,
                app,
                TTOS_FT_APP,
                TTOS_PERM_USER_READ,
                b"TTOS_SANDBOXED_BUNDLE_1.0",
            );
        }

        // Populate /home/projects
        self.create_node(
            proj_id,
            b"scanner.py",
            TTOS_FT_FILE,
            TTOS_PERM_USER_READ | TTOS_PERM_USER_WRITE,
            b"import tt_ui, tt_net\n\nwin = tt_ui.Window(\"Port Check\", 400, 280)\nfor port in [22, 80, 443]:\n    tt_net.probe(\"10.0.2.2\", port)\nwin.run()\n",
        );
        self.create_node(
            proj_id,
            b"hello_ui.js",
            TTOS_FT_FILE,
            TTOS_PERM_USER_READ | TTOS_PERM_USER_WRITE,
            b"const win = new tt_ui.Window(\"TT-UI Demo\", 360, 220);\nwin.addLabel(\"Hello from QuickJS on TTFS!\");\nwin.run();\n",
        );

        // Populate /home/documents
        self.create_node(
            docs_id,
            b"welcome.txt",
            TTOS_FT_FILE,
            TTOS_PERM_USER_READ | TTOS_PERM_USER_WRITE,
            b"Welcome to TTOS 1.0!\nAll blocks in /home are encrypted with ChaCha20-Poly1305.\n",
        );

        // Populate /home/security_reports
        self.create_node(
            sec_id,
            b"audit_boot.log",
            TTOS_FT_FILE,
            TTOS_PERM_USER_READ,
            b"[TT-Sec] NX-Bit: ENABLED\n[TT-Sec] Heap Zeroing: ENABLED\n[TT-Sec] TTFS v2 Poly1305: OK\n",
        );

        // Populate /home/vault
        self.create_node(
            vault_id,
            b"keys.vault",
            TTOS_FT_FILE,
            TTOS_PERM_VAULT_ENC,
            b"VAULT_ENTRY: ChaCha20-Poly1305 hardware-isolated vault block.\n",
        );

        // Populate /models & /tmp
        self.create_node(
            models_id,
            b"tinyllama.meta",
            TTOS_FT_FILE,
            TTOS_PERM_USER_READ,
            b"model=TinyLlama-1.1B-Q4\nmode=RAM_OFFLINE_STEALTH_COMPATIBLE\n",
        );
        self.create_node(
            tmp_id,
            b"session.tmp",
            TTOS_FT_FILE,
            TTOS_PERM_USER_READ | TTOS_PERM_USER_WRITE,
            b"Ephemeral session scratchpad (wiped on power-off).\n",
        );
    }

    fn format_volume(&mut self, stealth_mode: bool) -> bool {
        let salt_tag = self.total_blocks.to_le_bytes();
        fill_random(&mut self.vmk, &salt_tag);
        self.gen = 0;
        self.corrupt = false;
        self.unlocked = true;

        // Zero tag table (blocks 7 and 8)
        self.tag_buf.0.fill(0);
        for tb in 0..BLOCK_TAG_TABLE_BLOCKS {
            let ok = unsafe { c_block_write(BLOCK_TAG_TABLE_START + tb, self.tag_buf.0.as_ptr()) };
            if !ok {
                zero_bytes(&mut self.vmk);
                self.unlocked = false;
                return false;
            }
        }

        // Write encrypted free-block bitmap: blocks 0..=8 reserved (9 blocks)
        self.bitmap_buf.0.fill(0);
        self.bitmap_buf.0[0] = 0xFF; // Blocks 0..7
        self.bitmap_buf.0[1] = 0x01; // Block 8
        if !self.write_encrypted(BLOCK_BITMAP, BufKind::Bitmap) {
            zero_bytes(&mut self.vmk);
            self.unlocked = false;
            return false;
        }

        // Write empty encrypted inode table (blocks 2..=5) and journal (block 6)
        self.data_buf.0.fill(0);
        for b in 0..INODE_TABLE_BLOCKS as u64 {
            if !self.write_encrypted(BLOCK_INODE_START + b, BufKind::Data) {
                zero_bytes(&mut self.vmk);
                self.unlocked = false;
                return false;
            }
        }
        if !self.write_encrypted(BLOCK_JOURNAL, BufKind::Data) {
            zero_bytes(&mut self.vmk);
            self.unlocked = false;
            return false;
        }
        zero_bytes(&mut self.vault_key);
        self.vault_state = TTFS_VAULT_NONE;
        self.vault_corrupt = false;
        self.vault_loaded = true;
        self.vault_last_access_ms = 0;

        // Build Superblock v2 in self.sb_buf
        let mut kdf_salt = [0u8; 32];
        let mut master_nonce = [0u8; 24];
        fill_random(&mut kdf_salt, b"ttfs_salt");
        fill_random(&mut master_nonce, &kdf_salt);

        let mut encrypted_vmk = [0u8; 48];
        if !stealth_mode {
            let mut kek = [0u8; 32];
            pbkdf2_hmac_sha256(DEFAULT_PASSPHRASE, &kdf_salt, DEFAULT_KDF_ITERATIONS, &mut kek);
            let mut nonce12 = [0u8; 12];
            nonce12.copy_from_slice(&master_nonce[0..12]);
            let mut vmk_ct = self.vmk;
            let tag = aead_encrypt_inplace(&kek, &nonce12, &TTFS_MAGIC, &mut vmk_ct);
            encrypted_vmk[0..32].copy_from_slice(&vmk_ct);
            encrypted_vmk[32..48].copy_from_slice(&tag);
            zero_bytes(&mut kek);
            zero_bytes(&mut vmk_ct);
            zero_bytes(&mut nonce12);
        }

        let sb = TtfsSuperblockHead {
            magic: TTFS_MAGIC,
            version: TTFS_VERSION_V2,
            block_size: BLOCK_SIZE as u32,
            total_blocks: self.total_blocks,
            inode_count: MAX_INODES as u64,
            kdf_salt,
            master_nonce,
            encrypted_vmk,
            kdf_id: KDF_ID_PBKDF2_SHA256,
            kdf_iterations: DEFAULT_KDF_ITERATIONS,
            tag_table_start: BLOCK_TAG_TABLE_START,
            tag_table_blocks: BLOCK_TAG_TABLE_BLOCKS,
            data_start: BLOCK_DATA_START,
            sb_digest: [0u8; 32],
        };

        write_sb_head(&sb, &mut self.sb_buf.0);
        let digest = sha256(&self.sb_buf.0[..SB_DIGEST_OFFSET]);
        self.sb_buf.0[SB_DIGEST_OFFSET..SB_DIGEST_OFFSET + 32].copy_from_slice(&digest);

        let sb_ok = unsafe { c_block_write(BLOCK_SUPERBLOCK, self.sb_buf.0.as_ptr()) };
        if !sb_ok {
            zero_bytes(&mut self.vmk);
            self.unlocked = false;
            return false;
        }

        self.populate_initial_vfs();

        // In Normal Mode, wipe plaintext VMK from RAM until passphrase unlock
        if !stealth_mode {
            zero_bytes(&mut self.vmk);
            self.unlocked = false;
        }

        true
    }
}

// =========================================================================
// C FFI Exports - Section A.1 (9 existing exports, TTFS v2 semantics)
// =========================================================================

#[no_mangle]
pub extern "C" fn ttfs_rust_init(stealth_mode: bool, total_blocks: u64) -> bool {
    let st = unsafe { STATE.get_mut() };

    zero_bytes(&mut st.vmk);
    zero_bytes(&mut st.vault_key);
    st.initialized = false;
    st.corrupt = false;
    st.stealth_mode = stealth_mode;
    st.unlocked = false;
    st.was_formatted = false;
    st.verified_reads = 0;
    st.encrypted_writes = 0;
    st.gen = 0;
    st.vault_state = TTFS_VAULT_NONE;
    st.vault_corrupt = false;
    st.vault_loaded = false;
    st.vault_last_access_ms = 0;

    if total_blocks <= BLOCK_DATA_START {
        return false;
    }
    st.total_blocks = total_blocks.min(MAX_BLOCKS as u64);

    // Stealth mode: always format a fresh RAM volume, immediately unlocked
    if stealth_mode {
        let ok = st.format_volume(true);
        st.initialized = ok;
        st.was_formatted = ok;
        return ok;
    }

    // Normal mode: read Block 0 to inspect existing volume
    let read_ok = unsafe { c_block_read(BLOCK_SUPERBLOCK, st.sb_buf.0.as_mut_ptr()) };
    if !read_ok {
        return false;
    }

    let all_zero = st.sb_buf.0.iter().all(|&b| b == 0);
    let has_magic = st.sb_buf.0[0..8] == TTFS_MAGIC;

    if all_zero || !has_magic {
        // Empty or unformatted block device -> format with default password "ttos", locked
        let ok = st.format_volume(false);
        if !ok {
            return false;
        }
        st.initialized = true;
        st.corrupt = false;
        st.unlocked = false;
        st.was_formatted = true;
        klog::log_str("TTOS_TTFS_FORMAT reason=empty");
        return true;
    }

    // Magic matches: validate TTFS v2 header and SHA-256 digest
    if let Some(sb) = validate_superblock_v2(&st.sb_buf.0, st.total_blocks) {
        if let Some(max_gen) = st.scan_max_gen() {
            st.total_blocks = sb.total_blocks;
            st.gen = max_gen.saturating_add(MOUNT_GEN_BUMP);
            mix_entropy(&sb.kdf_salt);
            st.initialized = true;
            st.corrupt = false;
            st.unlocked = false;
            st.was_formatted = false;
            return true;
        }
    }

    // Corrupt or legacy v1 superblock: do NOT format, mark unavailable (-> IO), return true
    zero_bytes(&mut st.vmk);
    st.initialized = true;
    st.corrupt = true;
    st.unlocked = false;
    st.was_formatted = false;
    klog::log_str("TTOS_TTFS_CORRUPT");
    true
}

#[no_mangle]
pub extern "C" fn ttfs_rust_is_unlocked() -> bool {
    let st = unsafe { STATE.get_mut() };
    st.initialized && !st.corrupt && st.unlocked
}

#[no_mangle]
pub extern "C" fn ttfs_rust_unlock(pw_ptr: *const u8, pw_len: usize) -> bool {
    let st = unsafe { STATE.get_mut() };
    if !st.initialized || st.corrupt {
        return false;
    }
    if st.unlocked {
        return true;
    }
    if pw_ptr.is_null() && pw_len > 0 {
        return false;
    }

    let password = if pw_len == 0 {
        &[][..]
    } else {
        unsafe { slice::from_raw_parts(pw_ptr, pw_len) }
    };

    let read_ok = unsafe { c_block_read(BLOCK_SUPERBLOCK, st.sb_buf.0.as_mut_ptr()) };
    if !read_ok {
        return false;
    }

    let Some(sb) = validate_superblock_v2(&st.sb_buf.0, st.total_blocks) else {
        st.corrupt = true;
        klog::log_str("TTOS_TTFS_CORRUPT");
        return false;
    };

    let mut kek = [0u8; 32];
    pbkdf2_hmac_sha256(password, &sb.kdf_salt, sb.kdf_iterations, &mut kek);

    let mut nonce12 = [0u8; 12];
    nonce12.copy_from_slice(&sb.master_nonce[0..12]);

    let mut candidate_vmk = [0u8; 32];
    candidate_vmk.copy_from_slice(&sb.encrypted_vmk[0..32]);
    let mut tag = [0u8; 16];
    tag.copy_from_slice(&sb.encrypted_vmk[32..48]);

    let unwrapped = aead_decrypt_inplace(&kek, &nonce12, &TTFS_MAGIC, &mut candidate_vmk, &tag);
    zero_bytes(&mut kek);
    zero_bytes(&mut nonce12);

    if !unwrapped {
        zero_bytes(&mut candidate_vmk);
        return false;
    }

    let Some(max_gen) = st.scan_max_gen() else {
        zero_bytes(&mut candidate_vmk);
        return false;
    };
    st.gen = st.gen.max(max_gen.saturating_add(MOUNT_GEN_BUMP));

    st.vmk = candidate_vmk;
    zero_bytes(&mut candidate_vmk);
    st.unlocked = true;
    st.verified_reads = st.verified_reads.wrapping_add(1);
    st.vault_loaded = false;
    zero_bytes(&mut st.vault_key);
    st.vault_last_access_ms = 0;
    st.ensure_vault_loaded();
    true
}

#[no_mangle]
pub extern "C" fn ttfs_rust_lock() {
    let st = unsafe { STATE.get_mut() };
    // Always lock the vault and wipe its key (spec rev 7 §5.11)
    if st.vault_state == TTFS_VAULT_UNLOCKED {
        st.lock_vault_inner(true);
    } else {
        zero_bytes(&mut st.vault_key);
        st.vault_last_access_ms = 0;
    }
    if st.stealth_mode {
        return;
    }
    zero_bytes(&mut st.vmk);
    st.unlocked = false;
    st.vault_loaded = false;
}

#[no_mangle]
pub extern "C" fn ttfs_rust_get_stats(out: *mut TtfsStats) {
    if out.is_null() {
        return;
    }
    let st = unsafe { STATE.get_mut() };
    let mut used_blocks = if st.initialized && !st.corrupt {
        BLOCK_DATA_START
    } else {
        0
    };
    let mut used_inodes = 0u64;

    if st.initialized && !st.corrupt && st.unlocked {
        if st.read_encrypted(BLOCK_BITMAP, BufKind::Bitmap) {
            used_blocks = 0;
            for idx in 0..st.total_blocks {
                let byte_i = (idx / 8) as usize;
                let bit_i = (idx % 8) as u8;
                if (st.bitmap_buf.0[byte_i] & (1u8 << bit_i)) != 0 {
                    used_blocks += 1;
                }
            }
        }
        for b in 0..INODE_TABLE_BLOCKS as u64 {
            if st.read_encrypted(BLOCK_INODE_START + b, BufKind::Inode) {
                for slot in 0..INODES_PER_BLOCK {
                    let inode = read_inode_slot(&st.inode_buf.0, slot);
                    if inode.file_type != TTOS_FT_NONE {
                        used_inodes += 1;
                    }
                }
            }
        }
    }

    let free_blocks = if st.initialized && !st.corrupt {
        st.total_blocks.saturating_sub(used_blocks)
    } else {
        0
    };

    unsafe {
        *out = TtfsStats {
            total_blocks: st.total_blocks,
            used_blocks,
            free_blocks,
            inode_count: MAX_INODES as u64,
            used_inodes,
            verified_reads: st.verified_reads,
            encrypted_writes: st.encrypted_writes,
            stealth_mode: st.stealth_mode,
            unlocked: st.unlocked,
            _pad: [0u8; 6],
        };
    }
}

#[no_mangle]
pub extern "C" fn ttfs_rust_lookup_path(path_ptr: *const u8, path_len: usize) -> u64 {
    let st = unsafe { STATE.get_mut() };
    if st.check_ready().is_err() || path_ptr.is_null() || path_len == 0 {
        return 0;
    }
    let path = unsafe { slice::from_raw_parts(path_ptr, path_len) };
    if path[0] != b'/' {
        return 0;
    }
    if path == b"/" {
        return 1;
    }

    let mut cur_dir = 1u64;
    let mut pos = 0usize;
    while pos < path.len() {
        while pos < path.len() && path[pos] == b'/' {
            pos += 1;
        }
        if pos >= path.len() {
            break;
        }
        let start = pos;
        while pos < path.len() && path[pos] != b'/' {
            pos += 1;
        }
        let seg = &path[start..pos];

        // Verify current node is a directory before descending
        if cur_dir != 1 {
            match st.get_inode(cur_dir) {
                Ok(n) if n.file_type == TTOS_FT_DIR => {}
                _ => return 0,
            }
        }

        match st.lookup_child(cur_dir, seg) {
            Ok(Some(child_id)) => cur_dir = child_id,
            _ => return 0,
        }
    }
    cur_dir
}

#[no_mangle]
pub extern "C" fn ttfs_rust_list_dir(
    dir_inode: u64,
    out_entries: *mut TtfsNode,
    max_entries: usize,
) -> usize {
    let st = unsafe { STATE.get_mut() };
    if st.check_ready().is_err() || out_entries.is_null() || max_entries == 0 {
        return 0;
    }

    match st.get_inode(dir_inode) {
        Ok(dir) if dir.file_type == TTOS_FT_DIR => {}
        _ => return 0,
    }
    st.check_vault_autolock();

    let mut count = 0usize;
    for b in 0..INODE_TABLE_BLOCKS as u64 {
        if !st.read_encrypted(BLOCK_INODE_START + b, BufKind::Inode) {
            break;
        }
        for slot in 0..INODES_PER_BLOCK {
            let inode = read_inode_slot(&st.inode_buf.0, slot);
            if inode.file_type != TTOS_FT_NONE
                && inode.inode_id != 1
                && inode.parent_id == dir_inode
            {
                let mut entry = inode_to_node(&inode);
                entry.size_bytes = st.effective_file_size(&inode);
                unsafe {
                    *out_entries.add(count) = entry;
                }
                count += 1;
                if count >= max_entries {
                    return count;
                }
            }
        }
    }
    count
}

#[no_mangle]
pub extern "C" fn ttfs_rust_read_file(inode_id: u64, out_buf: *mut u8, max_len: usize) -> i64 {
    let st = unsafe { STATE.get_mut() };
    if let Err(e) = st.check_ready() {
        return e as i64;
    }
    if out_buf.is_null() && max_len > 0 {
        return TTOS_ERR_INVAL as i64;
    }

    let inode = match st.get_inode(inode_id) {
        Ok(i) => i,
        Err(e) => return e as i64,
    };
    if inode.file_type == TTOS_FT_DIR {
        return TTOS_ERR_ISDIR as i64;
    }

    if (inode.permissions & TTOS_PERM_VAULT_ENC) != 0 {
        st.check_vault_autolock();
        if st.vault_state == TTFS_VAULT_LOCKED {
            return TTOS_ERR_LOCKED as i64;
        }
        if st.vault_state == TTFS_VAULT_UNLOCKED {
            st.vault_last_access_ms = klog::uptime_ms();
            let raw_len = inode.size_bytes as usize;
            if raw_len > TTOS_FILE_MAX {
                return TTOS_ERR_IO as i64;
            }
            if raw_len == 0 {
                return 0;
            }
            let work = unsafe { VAULT_WORK_BUF.get_mut() };
            let read_n = match st.read_raw_blocks(&inode, &mut work[..raw_len]) {
                Ok(n) => n,
                Err(e) => {
                    zero_bytes(&mut work[..raw_len]);
                    return e as i64;
                }
            };
            let plain_len = match vault::unseal_inplace(work, read_n, &st.vault_key, inode_id) {
                Ok(n) => n,
                Err(e) => {
                    zero_bytes(&mut work[..read_n]);
                    return e as i64;
                }
            };
            let take = plain_len.min(max_len);
            if take > 0 {
                let out_slice = unsafe { slice::from_raw_parts_mut(out_buf, take) };
                out_slice.copy_from_slice(&work[..take]);
            }
            zero_bytes(&mut work[..plain_len]);
            return take as i64;
        }
    }

    let total = (inode.size_bytes as usize).min(max_len);
    if total == 0 {
        return 0;
    }

    let out_slice = unsafe { slice::from_raw_parts_mut(out_buf, total) };
    match st.read_raw_blocks(&inode, out_slice) {
        Ok(n) => n as i64,
        Err(e) => e as i64,
    }
}

#[no_mangle]
pub extern "C" fn ttfs_rust_write_file(
    dir_inode: u64,
    name_ptr: *const u8,
    name_len: usize,
    file_type: u8,
    permissions: u32,
    data_ptr: *const u8,
    data_len: usize,
) -> u64 {
    let st = unsafe { STATE.get_mut() };
    if st.check_ready().is_err() {
        return 0;
    }
    if name_ptr.is_null() || name_len == 0 || name_len > TTOS_NAME_MAX {
        return 0;
    }
    if data_ptr.is_null() && data_len > 0 {
        return 0;
    }

    let name = unsafe { slice::from_raw_parts(name_ptr, name_len) };
    let data = if data_len == 0 {
        &[][..]
    } else {
        unsafe { slice::from_raw_parts(data_ptr, data_len) }
    };

    st.create_node(dir_inode, name, file_type, permissions, data)
}

// =========================================================================
// C FFI Exports - Section A.2 (7 new TTFS v2 exports)
// =========================================================================

#[no_mangle]
pub extern "C" fn ttfs_rust_stat(inode_id: u64, out: *mut TtfsNode) -> i32 {
    let st = unsafe { STATE.get_mut() };
    if let Err(e) = st.check_ready() {
        return e;
    }
    if out.is_null() {
        return TTOS_ERR_INVAL;
    }

    let inode = match st.get_inode(inode_id) {
        Ok(i) => i,
        Err(e) => return e,
    };
    st.check_vault_autolock();
    let mut node = inode_to_node(&inode);
    node.size_bytes = st.effective_file_size(&inode);

    unsafe {
        *out = node;
    }
    TTOS_OK
}

#[no_mangle]
pub extern "C" fn ttfs_rust_lookup_child(
    dir_inode: u64,
    name_ptr: *const u8,
    name_len: usize,
) -> u64 {
    let st = unsafe { STATE.get_mut() };
    if st.check_ready().is_err() {
        return 0;
    }
    if name_ptr.is_null() || name_len == 0 || name_len > TTOS_NAME_MAX {
        return 0;
    }

    match st.get_inode(dir_inode) {
        Ok(dir) if dir.file_type == TTOS_FT_DIR => {}
        _ => return 0,
    }

    let name = unsafe { slice::from_raw_parts(name_ptr, name_len) };
    match st.lookup_child(dir_inode, name) {
        Ok(Some(id)) => id,
        _ => 0,
    }
}

#[no_mangle]
pub extern "C" fn ttfs_rust_overwrite(
    inode_id: u64,
    data_ptr: *const u8,
    data_len: usize,
) -> i32 {
    let st = unsafe { STATE.get_mut() };
    if let Err(e) = st.check_ready() {
        return e;
    }
    if data_ptr.is_null() && data_len > 0 {
        return TTOS_ERR_INVAL;
    }
    if data_len > TTOS_FILE_MAX {
        return TTOS_ERR_TOOBIG;
    }

    let mut inode = match st.get_inode(inode_id) {
        Ok(i) => i,
        Err(e) => return e,
    };
    if inode.file_type == TTOS_FT_DIR {
        return TTOS_ERR_ISDIR;
    }

    let data = if data_len == 0 {
        &[][..]
    } else {
        unsafe { slice::from_raw_parts(data_ptr, data_len) }
    };

    if (inode.permissions & TTOS_PERM_VAULT_ENC) != 0 {
        st.check_vault_autolock();
        if st.vault_state == TTFS_VAULT_LOCKED {
            return TTOS_ERR_LOCKED;
        }
        if st.vault_state == TTFS_VAULT_UNLOCKED {
            if data_len > vault::VAULT_PLAIN_MAX {
                return TTOS_ERR_TOOBIG;
            }
            let work = unsafe { VAULT_WORK_BUF.get_mut() };
            if data_len > 0 {
                work[..data_len].copy_from_slice(data);
            }
            let mut nonce = [0u8; 12];
            fill_random(&mut nonce, &inode_id.to_le_bytes());
            let sealed_len = match vault::seal_inplace(work, data_len, &st.vault_key, &nonce, inode_id) {
                Ok(sl) => sl,
                Err(e) => {
                    zero_bytes(&mut nonce);
                    zero_bytes(&mut work[..data_len]);
                    return e;
                }
            };
            zero_bytes(&mut nonce);
            let res = st.overwrite_raw_blocks(inode_id, &mut inode, &work[..sealed_len]);
            zero_bytes(&mut work[..sealed_len]);
            return match res {
                Ok(()) => {
                    st.vault_last_access_ms = klog::uptime_ms();
                    TTOS_OK
                }
                Err(e) => e,
            };
        }
    }

    match st.overwrite_raw_blocks(inode_id, &mut inode, data) {
        Ok(()) => TTOS_OK,
        Err(e) => e,
    }
}

#[no_mangle]
pub extern "C" fn ttfs_rust_unlink(inode_id: u64) -> i32 {
    let st = unsafe { STATE.get_mut() };
    if let Err(e) = st.check_ready() {
        return e;
    }
    if inode_id == 1 {
        return TTOS_ERR_PERM;
    }

    let inode = match st.get_inode(inode_id) {
        Ok(i) => i,
        Err(e) => return e,
    };

    // Directories must be empty before removal
    if inode.file_type == TTOS_FT_DIR {
        for b in 0..INODE_TABLE_BLOCKS as u64 {
            if !st.read_encrypted(BLOCK_INODE_START + b, BufKind::Inode) {
                return TTOS_ERR_IO;
            }
            for slot in 0..INODES_PER_BLOCK {
                let child = read_inode_slot(&st.inode_buf.0, slot);
                if child.file_type != TTOS_FT_NONE
                    && child.inode_id != 1
                    && child.parent_id == inode_id
                {
                    return TTOS_ERR_NOTEMPTY;
                }
            }
        }
    }

    // Secure delete: overwrite all data blocks with encrypted zeros BEFORE freeing bitmap
    let mut had_blocks = false;
    for &blk in &inode.direct_blocks {
        if blk >= BLOCK_DATA_START && blk < st.total_blocks {
            had_blocks = true;
            st.data_buf.0.fill(0);
            if !st.write_encrypted(blk, BufKind::Data) {
                return TTOS_ERR_IO;
            }
        }
    }

    if had_blocks {
        if !st.read_encrypted(BLOCK_BITMAP, BufKind::Bitmap) {
            return TTOS_ERR_IO;
        }
        for &blk in &inode.direct_blocks {
            if blk >= BLOCK_DATA_START && blk < st.total_blocks {
                let byte_i = (blk / 8) as usize;
                let bit_i = (blk % 8) as u8;
                st.bitmap_buf.0[byte_i] &= !(1u8 << bit_i);
            }
        }
        if !st.write_encrypted(BLOCK_BITMAP, BufKind::Bitmap) {
            return TTOS_ERR_IO;
        }
    }

    // Zero the inode slot completely
    let empty_inode = TtfsInode {
        inode_id: 0,
        parent_id: 0,
        file_type: TTOS_FT_NONE,
        _pad0: [0; 3],
        permissions: 0,
        size_bytes: 0,
        created_at: 0,
        modified_at: 0,
        direct_blocks: [0u64; 12],
        indirect_block: 0,
        double_indirect_block: 0,
        name_len: 0,
        name: [0u8; 63],
        reserved: [0u8; 32],
    };

    if let Err(e) = st.put_inode(inode_id, &empty_inode) {
        return e;
    }
    TTOS_OK
}

#[no_mangle]
pub extern "C" fn ttfs_rust_rename(
    inode_id: u64,
    new_parent_dir: u64,
    new_name_ptr: *const u8,
    new_name_len: usize,
) -> i32 {
    let st = unsafe { STATE.get_mut() };
    if let Err(e) = st.check_ready() {
        return e;
    }
    if inode_id == 1 {
        return TTOS_ERR_PERM;
    }
    if new_name_ptr.is_null() || new_name_len == 0 {
        return TTOS_ERR_INVAL;
    }
    if new_name_len > TTOS_NAME_MAX {
        return TTOS_ERR_NAMETOOLONG;
    }

    let new_name = unsafe { slice::from_raw_parts(new_name_ptr, new_name_len) };
    if !is_valid_name(new_name) {
        return TTOS_ERR_INVAL;
    }

    let mut inode = match st.get_inode(inode_id) {
        Ok(i) => i,
        Err(e) => return e,
    };

    let target_parent = match st.get_inode(new_parent_dir) {
        Ok(p) => p,
        Err(e) => return e,
    };
    if target_parent.file_type != TTOS_FT_DIR {
        return TTOS_ERR_NOTDIR;
    }

    // Subtree cycle check when moving a directory
    if inode.file_type == TTOS_FT_DIR {
        let mut cur = new_parent_dir;
        let mut steps = 0usize;
        while steps < MAX_INODES {
            if cur == inode_id {
                return TTOS_ERR_INVAL;
            }
            if cur == 1 {
                break;
            }
            match st.get_inode(cur) {
                Ok(anc) => cur = anc.parent_id,
                Err(e) => return e,
            }
            steps += 1;
        }
    }

    // Reject if destination name already exists
    match st.lookup_child(new_parent_dir, new_name) {
        Ok(Some(_)) => return TTOS_ERR_EXIST,
        Ok(None) => {}
        Err(e) => return e,
    }

    inode.parent_id = new_parent_dir;
    inode.name_len = new_name.len() as u8;
    inode.name = [0u8; 63];
    inode.name[..new_name.len()].copy_from_slice(new_name);
    inode.modified_at = 0;

    if let Err(e) = st.put_inode(inode_id, &inode) {
        return e;
    }
    TTOS_OK
}

#[no_mangle]
pub extern "C" fn ttfs_rust_change_password(
    old_ptr: *const u8,
    old_len: usize,
    new_ptr: *const u8,
    new_len: usize,
) -> i32 {
    let st = unsafe { STATE.get_mut() };
    if !st.initialized || st.corrupt {
        return TTOS_ERR_IO;
    }
    if st.stealth_mode {
        return TTOS_ERR_PERM;
    }
    if !st.unlocked {
        return TTOS_ERR_LOCKED;
    }
    if (old_ptr.is_null() && old_len > 0) || (new_ptr.is_null() && new_len > 0) || new_len == 0 {
        return TTOS_ERR_INVAL;
    }

    let old_pw = if old_len == 0 {
        &[][..]
    } else {
        unsafe { slice::from_raw_parts(old_ptr, old_len) }
    };
    let new_pw = unsafe { slice::from_raw_parts(new_ptr, new_len) };

    let read_ok = unsafe { c_block_read(BLOCK_SUPERBLOCK, st.sb_buf.0.as_mut_ptr()) };
    if !read_ok {
        return TTOS_ERR_IO;
    }
    let Some(mut sb) = validate_superblock_v2(&st.sb_buf.0, st.total_blocks) else {
        return TTOS_ERR_IO;
    };

    // Verify old password by unwrapping stored VMK
    let mut old_kek = [0u8; 32];
    pbkdf2_hmac_sha256(old_pw, &sb.kdf_salt, sb.kdf_iterations, &mut old_kek);

    let mut old_nonce12 = [0u8; 12];
    old_nonce12.copy_from_slice(&sb.master_nonce[0..12]);

    let mut unwrapped_vmk = [0u8; 32];
    unwrapped_vmk.copy_from_slice(&sb.encrypted_vmk[0..32]);
    let mut old_tag = [0u8; 16];
    old_tag.copy_from_slice(&sb.encrypted_vmk[32..48]);

    let verified =
        aead_decrypt_inplace(&old_kek, &old_nonce12, &TTFS_MAGIC, &mut unwrapped_vmk, &old_tag)
            && ct_eq(&unwrapped_vmk, &st.vmk);

    zero_bytes(&mut old_kek);
    zero_bytes(&mut unwrapped_vmk);

    if !verified {
        zero_bytes(&mut old_nonce12);
        return TTOS_ERR_PERM;
    }

    // Generate fresh random salt and fresh random master_nonce for re-wrapping
    let mut new_salt = [0u8; 32];
    let mut new_master_nonce = [0u8; 24];
    fill_random(&mut new_salt, &sb.kdf_salt);
    fill_random(&mut new_master_nonce, &new_salt);
    if ct_eq(&new_master_nonce[0..12], &old_nonce12) {
        fill_random(&mut new_master_nonce, b"reseed_nonce");
    }
    zero_bytes(&mut old_nonce12);

    let mut new_kek = [0u8; 32];
    pbkdf2_hmac_sha256(new_pw, &new_salt, sb.kdf_iterations, &mut new_kek);

    let mut new_nonce12 = [0u8; 12];
    new_nonce12.copy_from_slice(&new_master_nonce[0..12]);

    let mut vmk_ct = st.vmk;
    let new_tag = aead_encrypt_inplace(&new_kek, &new_nonce12, &TTFS_MAGIC, &mut vmk_ct);
    zero_bytes(&mut new_kek);
    zero_bytes(&mut new_nonce12);

    sb.kdf_salt = new_salt;
    sb.master_nonce = new_master_nonce;
    sb.encrypted_vmk[0..32].copy_from_slice(&vmk_ct);
    sb.encrypted_vmk[32..48].copy_from_slice(&new_tag);
    zero_bytes(&mut vmk_ct);

    write_sb_head(&sb, &mut st.sb_buf.0);
    let digest = sha256(&st.sb_buf.0[..SB_DIGEST_OFFSET]);
    st.sb_buf.0[SB_DIGEST_OFFSET..SB_DIGEST_OFFSET + 32].copy_from_slice(&digest);

    let write_ok = unsafe { c_block_write(BLOCK_SUPERBLOCK, st.sb_buf.0.as_ptr()) };
    if !write_ok {
        return TTOS_ERR_IO;
    }

    TTOS_OK
}

#[no_mangle]
pub extern "C" fn ttfs_rust_was_formatted() -> bool {
    let st = unsafe { STATE.get_mut() };
    st.initialized && st.was_formatted
}

// =========================================================================
// C FFI Exports - Section A.1b (TTFS Vault /home/vault, spec rev 7 §5.11)
// =========================================================================

#[no_mangle]
pub extern "C" fn ttfs_rust_vault_state() -> i32 {
    let st = unsafe { STATE.get_mut() };
    if let Err(e) = st.check_ready() {
        return e;
    }
    st.check_vault_autolock();
    st.vault_state
}

#[no_mangle]
pub extern "C" fn ttfs_rust_vault_setup(pw_ptr: *const u8, pw_len: usize) -> i32 {
    let st = unsafe { STATE.get_mut() };
    if let Err(e) = st.check_ready() {
        return e;
    }
    st.check_vault_autolock();
    if st.vault_state != TTFS_VAULT_NONE {
        return TTOS_ERR_EXIST;
    }
    if pw_ptr.is_null() || !vault::is_valid_password_len(pw_len) {
        return TTOS_ERR_INVAL;
    }
    let pw = unsafe { slice::from_raw_parts(pw_ptr, pw_len) };

    // Pre-check that all existing VAULT_ENC files fit sealing overhead
    let mut ino_id: u64 = 1;
    while ino_id <= MAX_INODES as u64 {
        if let Ok(inode) = st.get_inode(ino_id) {
            if inode.file_type != TTOS_FT_DIR && (inode.permissions & TTOS_PERM_VAULT_ENC) != 0 {
                if inode.size_bytes as usize > vault::VAULT_PLAIN_MAX {
                    return TTOS_ERR_TOOBIG;
                }
            }
        }
        ino_id += 1;
    }

    let mut new_key = [0u8; 32];
    let mut salt = [0u8; 16];
    let mut wrap_nonce = [0u8; 12];
    fill_random(&mut new_key, b"vault_key");
    fill_random(&mut salt, b"vault_salt");
    fill_random(&mut wrap_nonce, &salt);

    if let Err(e) = vault::encode_vault_header(
        pw,
        &salt,
        &wrap_nonce,
        &new_key,
        vault::VAULT_KDF_ITERATIONS,
        &mut st.data_buf.0,
    ) {
        zero_bytes(&mut new_key);
        zero_bytes(&mut salt);
        zero_bytes(&mut wrap_nonce);
        zero_bytes(&mut st.data_buf.0);
        return e;
    }
    zero_bytes(&mut salt);
    zero_bytes(&mut wrap_nonce);

    let ok = st.write_encrypted(BLOCK_JOURNAL, BufKind::Data);
    zero_bytes(&mut st.data_buf.0);
    if !ok {
        zero_bytes(&mut new_key);
        return TTOS_ERR_IO;
    }

    st.vault_key = new_key;
    zero_bytes(&mut new_key);
    st.vault_state = TTFS_VAULT_UNLOCKED;
    st.vault_corrupt = false;
    st.vault_loaded = true;
    st.vault_last_access_ms = klog::uptime_ms();

    // Seal all existing VAULT_ENC files (spec rev 7 §5.11)
    let work = unsafe { VAULT_WORK_BUF.get_mut() };
    let mut id: u64 = 1;
    while id <= MAX_INODES as u64 {
        if let Ok(mut inode) = st.get_inode(id) {
            if inode.file_type != TTOS_FT_DIR && (inode.permissions & TTOS_PERM_VAULT_ENC) != 0 {
                let raw_len = (inode.size_bytes as usize).min(TTOS_FILE_MAX);
                let read_ok = if raw_len == 0 {
                    Ok(0)
                } else {
                    st.read_raw_blocks(&inode, &mut work[..raw_len])
                };
                if let Ok(n) = read_ok {
                    if !vault::has_seal_magic(&work[..n]) && n <= vault::VAULT_PLAIN_MAX {
                        let mut fnonce = [0u8; 12];
                        fill_random(&mut fnonce, &id.to_le_bytes());
                        if let Ok(sealed_len) =
                            vault::seal_inplace(work, n, &st.vault_key, &fnonce, id)
                        {
                            let _ = st.overwrite_raw_blocks(id, &mut inode, &work[..sealed_len]);
                            zero_bytes(&mut work[..sealed_len]);
                        } else {
                            zero_bytes(&mut work[..n]);
                        }
                        zero_bytes(&mut fnonce);
                    } else {
                        zero_bytes(&mut work[..n]);
                    }
                }
            }
        }
        id += 1;
    }

    klog::log_str("TTOS_VAULT setup");
    TTOS_OK
}

#[no_mangle]
pub extern "C" fn ttfs_rust_vault_unlock(pw_ptr: *const u8, pw_len: usize) -> i32 {
    let st = unsafe { STATE.get_mut() };
    if let Err(e) = st.check_ready() {
        return e;
    }
    st.check_vault_autolock();
    if st.vault_state == TTFS_VAULT_NONE {
        return TTOS_ERR_NOENT;
    }
    let was_unlocked = st.vault_state == TTFS_VAULT_UNLOCKED;
    if st.vault_corrupt {
        return TTOS_ERR_IO;
    }
    if pw_ptr.is_null() && pw_len > 0 {
        return TTOS_ERR_INVAL;
    }
    let pw = if pw_len == 0 {
        &[][..]
    } else {
        unsafe { slice::from_raw_parts(pw_ptr, pw_len) }
    };

    if !st.read_encrypted(BLOCK_JOURNAL, BufKind::Data) {
        return TTOS_ERR_IO;
    }
    let parsed = vault::parse_vault_header(&st.data_buf.0);
    zero_bytes(&mut st.data_buf.0);

    let (kdf_iterations, mut salt, mut wrap_nonce, mut wrapped_key, mut wrap_tag) = match parsed {
        vault::VaultHeaderStatus::Valid {
            kdf_iterations,
            salt,
            wrap_nonce,
            wrapped_key,
            wrap_tag,
        } => (kdf_iterations, salt, wrap_nonce, wrapped_key, wrap_tag),
        vault::VaultHeaderStatus::Empty => {
            if !was_unlocked {
                st.vault_state = TTFS_VAULT_NONE;
            }
            return TTOS_ERR_NOENT;
        }
        vault::VaultHeaderStatus::Corrupt => {
            if !was_unlocked {
                st.vault_corrupt = true;
            }
            return TTOS_ERR_IO;
        }
    };

    let res = vault::unwrap_vault_key(
        pw,
        kdf_iterations,
        &salt,
        &wrap_nonce,
        &wrapped_key,
        &wrap_tag,
    );
    zero_bytes(&mut salt);
    zero_bytes(&mut wrap_nonce);
    zero_bytes(&mut wrapped_key);
    zero_bytes(&mut wrap_tag);

    match res {
        Ok(mut key) => {
            if was_unlocked {
                // Spec rev 9 §5.11: verify password using the same KDF without changing state.
                let ok = ct_eq(&key, &st.vault_key);
                zero_bytes(&mut key);
                if ok {
                    TTOS_OK
                } else {
                    TTOS_ERR_IO
                }
            } else {
                st.vault_key = key;
                zero_bytes(&mut key);
                st.vault_state = TTFS_VAULT_UNLOCKED;
                st.vault_last_access_ms = klog::uptime_ms();
                klog::log_str("TTOS_VAULT unlock=ok");
                TTOS_OK
            }
        }
        Err(_) => {
            if !was_unlocked {
                klog::log_str("TTOS_VAULT unlock=fail");
            }
            TTOS_ERR_PERM
        }
    }
}

#[no_mangle]
pub extern "C" fn ttfs_rust_vault_lock() {
    let st = unsafe { STATE.get_mut() };
    if st.initialized && !st.corrupt && st.unlocked {
        st.ensure_vault_loaded();
    }
    st.lock_vault_inner(true);
}

#[no_mangle]
pub extern "C" fn ttfs_rust_vault_change_password(
    old_ptr: *const u8,
    old_len: usize,
    new_ptr: *const u8,
    new_len: usize,
) -> i32 {
    let st = unsafe { STATE.get_mut() };
    if let Err(e) = st.check_ready() {
        return e;
    }
    st.check_vault_autolock();
    if st.vault_state == TTFS_VAULT_NONE {
        return TTOS_ERR_NOENT;
    }
    if st.vault_corrupt {
        return TTOS_ERR_IO;
    }
    if (old_ptr.is_null() && old_len > 0) || new_ptr.is_null() || !vault::is_valid_password_len(new_len) {
        return TTOS_ERR_INVAL;
    }

    let old_pw = if old_len == 0 {
        &[][..]
    } else {
        unsafe { slice::from_raw_parts(old_ptr, old_len) }
    };
    let new_pw = unsafe { slice::from_raw_parts(new_ptr, new_len) };

    if !st.read_encrypted(BLOCK_JOURNAL, BufKind::Data) {
        return TTOS_ERR_IO;
    }
    let parsed = vault::parse_vault_header(&st.data_buf.0);
    zero_bytes(&mut st.data_buf.0);

    let (kdf_iterations, old_salt, old_nonce, wrapped_key, wrap_tag) = match parsed {
        vault::VaultHeaderStatus::Valid {
            kdf_iterations,
            salt,
            wrap_nonce,
            wrapped_key,
            wrap_tag,
        } => (kdf_iterations, salt, wrap_nonce, wrapped_key, wrap_tag),
        vault::VaultHeaderStatus::Empty => {
            st.vault_state = TTFS_VAULT_NONE;
            return TTOS_ERR_NOENT;
        }
        vault::VaultHeaderStatus::Corrupt => {
            st.vault_corrupt = true;
            return TTOS_ERR_IO;
        }
    };

    let mut key = match vault::unwrap_vault_key(
        old_pw,
        kdf_iterations,
        &old_salt,
        &old_nonce,
        &wrapped_key,
        &wrap_tag,
    ) {
        Ok(k) => k,
        Err(_) => return TTOS_ERR_PERM,
    };

    if st.vault_state == TTFS_VAULT_UNLOCKED && !ct_eq(&key, &st.vault_key) {
        zero_bytes(&mut key);
        return TTOS_ERR_IO;
    }

    let mut new_salt = [0u8; 16];
    let mut new_nonce = [0u8; 12];
    fill_random(&mut new_salt, &old_salt);
    fill_random(&mut new_nonce, &new_salt);
    if ct_eq(&new_nonce, &old_nonce) {
        fill_random(&mut new_nonce, b"vault_reseed");
    }

    if let Err(e) = vault::encode_vault_header(
        new_pw,
        &new_salt,
        &new_nonce,
        &key,
        vault::VAULT_KDF_ITERATIONS,
        &mut st.data_buf.0,
    ) {
        zero_bytes(&mut key);
        zero_bytes(&mut new_salt);
        zero_bytes(&mut new_nonce);
        zero_bytes(&mut st.data_buf.0);
        return e;
    }
    zero_bytes(&mut key);
    zero_bytes(&mut new_salt);
    zero_bytes(&mut new_nonce);

    let ok = st.write_encrypted(BLOCK_JOURNAL, BufKind::Data);
    zero_bytes(&mut st.data_buf.0);
    if !ok {
        return TTOS_ERR_IO;
    }

    TTOS_OK
}

/// Zero-trace wipe of all TTFS keys and static block buffers (spec rev 7 §8.11).
pub fn wipe() {
    let st = unsafe { STATE.get_mut() };
    zero_bytes(&mut st.vmk);
    zero_bytes(&mut st.vault_key);
    zero_bytes(&mut st.sb_buf.0);
    zero_bytes(&mut st.tag_buf.0);
    zero_bytes(&mut st.bitmap_buf.0);
    zero_bytes(&mut st.inode_buf.0);
    zero_bytes(&mut st.data_buf.0);
    zero_bytes(&mut st.io_tmp.0);
    st.initialized = false;
    st.corrupt = false;
    st.unlocked = false;
    st.vault_state = TTFS_VAULT_LOCKED;
    st.vault_loaded = false;
    st.vault_last_access_ms = 0;

    let work = unsafe { VAULT_WORK_BUF.get_mut() };
    zero_bytes(work);
}
