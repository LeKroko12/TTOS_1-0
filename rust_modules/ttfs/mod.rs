use core::cell::UnsafeCell;
use core::mem::size_of;
use core::slice;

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
pub const BLOCK_TAG_TABLE: u64 = 7;
pub const BLOCK_DATA_START: u64 = 8;

pub const FILE_TYPE_NONE: u8 = 0;
pub const FILE_TYPE_FILE: u8 = 1;
pub const FILE_TYPE_DIR: u8 = 2;
pub const FILE_TYPE_SYMLINK: u8 = 3;
pub const FILE_TYPE_APP: u8 = 4;

pub const PERM_SYSTEM_ONLY: u32 = 0x0001;
pub const PERM_USER_READ: u32 = 0x0002;
pub const PERM_USER_WRITE: u32 = 0x0004;
pub const PERM_VAULT_ENC: u32 = 0x0008;

const TTFS_MAGIC: [u8; 8] = *b"TTFS_1.0";
const DEFAULT_PASSPHRASE: &[u8] = b"ttos";

extern "C" {
    fn c_block_read(block_idx: u64, buf_4k: *mut u8) -> bool;
    fn c_block_write(block_idx: u64, buf_4k: *const u8) -> bool;
}

#[repr(C)]
#[derive(Clone, Copy)]
pub struct TtfsSuperblock {
    pub magic: [u8; 8],
    pub version: u32,
    pub block_size: u32,
    pub total_blocks: u64,
    pub inode_count: u64,
    pub kdf_salt: [u8; 32],
    pub master_nonce: [u8; 24],
    pub encrypted_vmk: [u8; 48], // 32-byte VMK + 16-byte Poly1305 tag
    pub reserved: [u8; 3960],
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

#[repr(C)]
#[derive(Clone, Copy)]
pub struct TtfsStats {
    pub total_blocks: u64,
    pub used_blocks: u64,
    pub free_blocks: u64,
    pub inode_count: u64,
    pub used_inodes: u64,
    pub verified_reads: u64,
    pub encrypted_writes: u64,
    pub stealth_mode: bool,
    pub unlocked: bool,
}

#[repr(C)]
#[derive(Clone, Copy)]
pub struct VfsDirEntry {
    pub inode_id: u64,
    pub parent_id: u64,
    pub file_type: u8,
    pub _pad: [u8; 3],
    pub permissions: u32,
    pub size_bytes: u64,
    pub name: [u8; 64],
}

const _: () = assert!(size_of::<TtfsSuperblock>() == BLOCK_SIZE);
const _: () = assert!(size_of::<TtfsInode>() == INODE_SIZE);

struct SyncCell<T>(UnsafeCell<T>);
unsafe impl<T> Sync for SyncCell<T> {}

impl<T> SyncCell<T> {
    const fn new(val: T) -> Self {
        Self(UnsafeCell::new(val))
    }
    #[inline]
    unsafe fn get_mut(&self) -> &mut T {
        &mut *self.0.get()
    }
}

struct TtfsRuntime {
    initialized: bool,
    stealth_mode: bool,
    unlocked: bool,
    total_blocks: u64,
    vmk: [u8; 32],
    verified_reads: u64,
    encrypted_writes: u64,
    entropy_counter: u64,
    block_buf: [u8; BLOCK_SIZE],
    tag_buf: [u8; BLOCK_SIZE],
    bitmap_buf: [u8; BLOCK_SIZE],
    inode_buf: [u8; BLOCK_SIZE],
    io_tmp: [u8; BLOCK_SIZE],
}

static STATE: SyncCell<TtfsRuntime> = SyncCell::new(TtfsRuntime {
    initialized: false,
    stealth_mode: false,
    unlocked: false,
    total_blocks: MAX_BLOCKS as u64,
    vmk: [0u8; 32],
    verified_reads: 0,
    encrypted_writes: 0,
    entropy_counter: 1,
    block_buf: [0u8; BLOCK_SIZE],
    tag_buf: [0u8; BLOCK_SIZE],
    bitmap_buf: [0u8; BLOCK_SIZE],
    inode_buf: [0u8; BLOCK_SIZE],
    io_tmp: [0u8; BLOCK_SIZE],
});

// =========================================================================
// RFC 8439 ChaCha20-Poly1305 AEAD & Entropy Helpers
// =========================================================================

#[inline]
fn load_u32_le(b: &[u8]) -> u32 {
    u32::from_le_bytes([b[0], b[1], b[2], b[3]])
}

#[inline]
fn quarter_round(s: &mut [u32; 16], a: usize, b: usize, c: usize, d: usize) {
    s[a] = s[a].wrapping_add(s[b]);
    s[d] ^= s[a];
    s[d] = s[d].rotate_left(16);

    s[c] = s[c].wrapping_add(s[d]);
    s[b] ^= s[c];
    s[b] = s[b].rotate_left(12);

    s[a] = s[a].wrapping_add(s[b]);
    s[d] ^= s[a];
    s[d] = s[d].rotate_left(8);

    s[c] = s[c].wrapping_add(s[d]);
    s[b] ^= s[c];
    s[b] = s[b].rotate_left(7);
}

fn chacha20_block(key: &[u8; 32], counter: u32, nonce: &[u8; 12]) -> [u8; 64] {
    let init: [u32; 16] = [
        0x6170_7865,
        0x3320_646e,
        0x7962_2d32,
        0x6b20_6574,
        load_u32_le(&key[0..4]),
        load_u32_le(&key[4..8]),
        load_u32_le(&key[8..12]),
        load_u32_le(&key[12..16]),
        load_u32_le(&key[16..20]),
        load_u32_le(&key[20..24]),
        load_u32_le(&key[24..28]),
        load_u32_le(&key[28..32]),
        counter,
        load_u32_le(&nonce[0..4]),
        load_u32_le(&nonce[4..8]),
        load_u32_le(&nonce[8..12]),
    ];

    let mut work = init;
    for _ in 0..10 {
        quarter_round(&mut work, 0, 4, 8, 12);
        quarter_round(&mut work, 1, 5, 9, 13);
        quarter_round(&mut work, 2, 6, 10, 14);
        quarter_round(&mut work, 3, 7, 11, 15);
        quarter_round(&mut work, 0, 5, 10, 15);
        quarter_round(&mut work, 1, 6, 11, 12);
        quarter_round(&mut work, 2, 7, 8, 13);
        quarter_round(&mut work, 3, 4, 9, 14);
    }

    let mut out = [0u8; 64];
    for i in 0..16 {
        let w = work[i].wrapping_add(init[i]).to_le_bytes();
        out[i * 4..i * 4 + 4].copy_from_slice(&w);
    }
    out
}

fn chacha20_xor_inplace(key: &[u8; 32], start_counter: u32, nonce: &[u8; 12], data: &mut [u8]) {
    let mut counter = start_counter;
    let mut offset = 0usize;
    while offset < data.len() {
        let ks = chacha20_block(key, counter, nonce);
        let take = (data.len() - offset).min(64);
        for i in 0..take {
            data[offset + i] ^= ks[i];
        }
        offset += take;
        counter = counter.wrapping_add(1);
    }
}

struct Poly1305 {
    r: [u32; 5],
    pad: [u32; 4],
    h: [u32; 5],
}

impl Poly1305 {
    fn new(key: &[u8; 32]) -> Self {
        let mut k = [0u8; 16];
        k.copy_from_slice(&key[0..16]);
        k[3] &= 15;
        k[7] &= 15;
        k[11] &= 15;
        k[15] &= 15;
        k[4] &= 252;
        k[8] &= 252;
        k[12] &= 252;

        let t0 = load_u32_le(&k[0..4]);
        let t1 = load_u32_le(&k[4..8]);
        let t2 = load_u32_le(&k[8..12]);
        let t3 = load_u32_le(&k[12..16]);

        let r0 = t0 & 0x03ff_ffff;
        let r1 = ((t0 >> 26) | (t1 << 6)) & 0x03ff_ffff;
        let r2 = ((t1 >> 20) | (t2 << 12)) & 0x03ff_ffff;
        let r3 = ((t2 >> 14) | (t3 << 18)) & 0x03ff_ffff;
        let r4 = (t3 >> 8) & 0x03ff_ffff;

        Self {
            r: [r0, r1, r2, r3, r4],
            pad: [
                load_u32_le(&key[16..20]),
                load_u32_le(&key[20..24]),
                load_u32_le(&key[24..28]),
                load_u32_le(&key[28..32]),
            ],
            h: [0u32; 5],
        }
    }

    fn update_block(&mut self, block: &[u8]) {
        let mut tmp = [0u8; 16];
        tmp[..block.len()].copy_from_slice(block);
        let hibit: u32 = if block.len() == 16 {
            1 << 24
        } else {
            tmp[block.len()] = 1;
            0
        };

        let u0 = load_u32_le(&tmp[0..4]);
        let u1 = load_u32_le(&tmp[4..8]);
        let u2 = load_u32_le(&tmp[8..12]);
        let u3 = load_u32_le(&tmp[12..16]);

        let h0 = self.h[0] + (u0 & 0x03ff_ffff);
        let h1 = self.h[1] + (((u0 >> 26) | (u1 << 6)) & 0x03ff_ffff);
        let h2 = self.h[2] + (((u1 >> 20) | (u2 << 12)) & 0x03ff_ffff);
        let h3 = self.h[3] + (((u2 >> 14) | (u3 << 18)) & 0x03ff_ffff);
        let h4 = self.h[4] + ((u3 >> 8) | hibit);

        let r0 = self.r[0] as u64;
        let r1 = self.r[1] as u64;
        let r2 = self.r[2] as u64;
        let r3 = self.r[3] as u64;
        let r4 = self.r[4] as u64;

        let s1 = r1 * 5;
        let s2 = r2 * 5;
        let s3 = r3 * 5;
        let s4 = r4 * 5;

        let h0_64 = h0 as u64;
        let h1_64 = h1 as u64;
        let h2_64 = h2 as u64;
        let h3_64 = h3 as u64;
        let h4_64 = h4 as u64;

        let d0 = h0_64 * r0 + h1_64 * s4 + h2_64 * s3 + h3_64 * s2 + h4_64 * s1;
        let mut d1 = h0_64 * r1 + h1_64 * r0 + h2_64 * s4 + h3_64 * s3 + h4_64 * s2;
        let mut d2 = h0_64 * r2 + h1_64 * r1 + h2_64 * r0 + h3_64 * s4 + h4_64 * s3;
        let mut d3 = h0_64 * r3 + h1_64 * r2 + h2_64 * r1 + h3_64 * r0 + h4_64 * s4;
        let mut d4 = h0_64 * r4 + h1_64 * r3 + h2_64 * r2 + h3_64 * r1 + h4_64 * r0;

        let mut c = (d0 >> 26) as u32;
        let mut nh0 = (d0 as u32) & 0x03ff_ffff;
        d1 += c as u64;

        c = (d1 >> 26) as u32;
        let mut nh1 = (d1 as u32) & 0x03ff_ffff;
        d2 += c as u64;

        c = (d2 >> 26) as u32;
        let nh2 = (d2 as u32) & 0x03ff_ffff;
        d3 += c as u64;

        c = (d3 >> 26) as u32;
        let nh3 = (d3 as u32) & 0x03ff_ffff;
        d4 += c as u64;

        c = (d4 >> 26) as u32;
        let nh4 = (d4 as u32) & 0x03ff_ffff;
        nh0 += c * 5;

        c = nh0 >> 26;
        nh0 &= 0x03ff_ffff;
        nh1 += c;

        self.h = [nh0, nh1, nh2, nh3, nh4];
    }

    fn update_aead_segment(&mut self, data: &[u8]) {
        let mut offset = 0usize;
        while offset + 16 <= data.len() {
            self.update_block(&data[offset..offset + 16]);
            offset += 16;
        }
        let rem = data.len() - offset;
        if rem > 0 {
            let mut padded = [0u8; 16];
            padded[..rem].copy_from_slice(&data[offset..]);
            self.update_block(&padded);
        }
    }

    fn finish(mut self) -> [u8; 16] {
        let mut c = self.h[1] >> 26;
        self.h[1] &= 0x03ff_ffff;
        self.h[2] += c;
        c = self.h[2] >> 26;
        self.h[2] &= 0x03ff_ffff;
        self.h[3] += c;
        c = self.h[3] >> 26;
        self.h[3] &= 0x03ff_ffff;
        self.h[4] += c;
        c = self.h[4] >> 26;
        self.h[4] &= 0x03ff_ffff;
        self.h[0] += c * 5;
        c = self.h[0] >> 26;
        self.h[0] &= 0x03ff_ffff;
        self.h[1] += c;

        let mut g0 = self.h[0].wrapping_add(5);
        c = g0 >> 26;
        g0 &= 0x03ff_ffff;
        let mut g1 = self.h[1].wrapping_add(c);
        c = g1 >> 26;
        g1 &= 0x03ff_ffff;
        let mut g2 = self.h[2].wrapping_add(c);
        c = g2 >> 26;
        g2 &= 0x03ff_ffff;
        let mut g3 = self.h[3].wrapping_add(c);
        c = g3 >> 26;
        g3 &= 0x03ff_ffff;
        let g4 = self.h[4].wrapping_add(c).wrapping_sub(1 << 26);

        let mask = (g4 >> 31).wrapping_sub(1);
        let nmask = !mask;
        let h0 = (self.h[0] & nmask) | (g0 & mask);
        let h1 = (self.h[1] & nmask) | (g1 & mask);
        let h2 = (self.h[2] & nmask) | (g2 & mask);
        let h3 = (self.h[3] & nmask) | (g3 & mask);
        let h4 = (self.h[4] & nmask) | (g4 & mask);

        let mut f0 = (h0 | (h1 << 26)) as u64 + self.pad[0] as u64;
        let mut f1 = ((h1 >> 6) | (h2 << 20)) as u64 + (f0 >> 32) + self.pad[1] as u64;
        let mut f2 = ((h2 >> 12) | (h3 << 14)) as u64 + (f1 >> 32) + self.pad[2] as u64;
        let f3 = ((h3 >> 18) | (h4 << 8)) as u64 + (f2 >> 32) + self.pad[3] as u64;

        f0 &= 0xffff_ffff;
        f1 &= 0xffff_ffff;
        f2 &= 0xffff_ffff;

        let mut tag = [0u8; 16];
        tag[0..4].copy_from_slice(&(f0 as u32).to_le_bytes());
        tag[4..8].copy_from_slice(&(f1 as u32).to_le_bytes());
        tag[8..12].copy_from_slice(&(f2 as u32).to_le_bytes());
        tag[12..16].copy_from_slice(&(f3 as u32).to_le_bytes());
        tag
    }
}

fn compute_aead_tag(key: &[u8; 32], nonce: &[u8; 12], aad: &[u8], ciphertext: &[u8]) -> [u8; 16] {
    let poly_block = chacha20_block(key, 0, nonce);
    let mut poly_key = [0u8; 32];
    poly_key.copy_from_slice(&poly_block[0..32]);

    let mut poly = Poly1305::new(&poly_key);
    poly.update_aead_segment(aad);
    poly.update_aead_segment(ciphertext);

    let mut lengths = [0u8; 16];
    lengths[0..8].copy_from_slice(&(aad.len() as u64).to_le_bytes());
    lengths[8..16].copy_from_slice(&(ciphertext.len() as u64).to_le_bytes());
    poly.update_block(&lengths);
    poly.finish()
}

fn aead_encrypt_inplace(key: &[u8; 32], nonce: &[u8; 12], aad: &[u8], buf: &mut [u8]) -> [u8; 16] {
    chacha20_xor_inplace(key, 1, nonce, buf);
    compute_aead_tag(key, nonce, aad, buf)
}

fn aead_decrypt_inplace(
    key: &[u8; 32],
    nonce: &[u8; 12],
    aad: &[u8],
    buf: &mut [u8],
    expected_tag: &[u8; 16],
) -> bool {
    let calc_tag = compute_aead_tag(key, nonce, aad, buf);
    let mut diff: u8 = 0;
    for i in 0..16 {
        diff |= calc_tag[i] ^ expected_tag[i];
    }
    if diff != 0 {
        return false;
    }
    chacha20_xor_inplace(key, 1, nonce, buf);
    true
}

fn derive_key(password: &[u8], salt: &[u8; 32]) -> [u8; 32] {
    let mut key = *salt;
    for (i, &b) in password.iter().enumerate() {
        key[i % 32] ^= b.wrapping_add((i as u8).wrapping_mul(17));
    }
    let nonce: [u8; 12] = [
        salt[0], salt[3], salt[7], salt[11], salt[15], salt[19],
        salt[23], salt[27], salt[31], 0x54, 0x54, 0x46,
    ];
    for round in 0..256u32 {
        let block = chacha20_block(&key, round + 1, &nonce);
        for j in 0..32 {
            key[j] ^= block[j] ^ block[j + 32];
        }
        if !password.is_empty() {
            key[(round as usize) % 32] ^= password[(round as usize) % password.len()];
        }
    }
    key
}

fn rdtsc() -> u64 {
    let lo: u32;
    let hi: u32;
    unsafe {
        core::arch::asm!("rdtsc", out("eax") lo, out("edx") hi, options(nomem, nostack));
    }
    ((hi as u64) << 32) | (lo as u64)
}

fn cpu_has_rdrand() -> bool {
    let ecx: u32;
    unsafe {
        core::arch::asm!(
            "push rbx",
            "mov eax, 1",
            "cpuid",
            "pop rbx",
            out("ecx") ecx,
            out("eax") _,
            out("edx") _,
            options(nomem, nostack)
        );
    }
    (ecx & (1 << 30)) != 0
}

fn hardware_entropy_u64(counter: &mut u64) -> u64 {
    *counter = counter.wrapping_add(1);
    if cpu_has_rdrand() {
        for _ in 0..10 {
            let val: u64;
            let ok: u8;
            unsafe {
                core::arch::asm!(
                    "rdrand {v}",
                    "setc {ok}",
                    v = out(reg) val,
                    ok = out(reg_byte) ok,
                    options(nomem, nostack)
                );
            }
            if ok != 0 {
                return val ^ rdtsc() ^ *counter;
            }
        }
    }
    rdtsc() ^ counter.wrapping_mul(0x9E37_79B9_7F4A_7C15)
}

fn entropy_key_256(counter: &mut u64) -> [u8; 32] {
    let mut raw = [0u8; 32];
    for chunk in raw.chunks_exact_mut(8) {
        chunk.copy_from_slice(&hardware_entropy_u64(counter).to_le_bytes());
    }
    let nonce = [0x11u8; 12];
    let mixed = chacha20_block(&raw, 1, &nonce);
    let mut out = [0u8; 32];
    out.copy_from_slice(&mixed[0..32]);
    out
}

fn block_nonce(block_idx: u64) -> [u8; 12] {
    let mut nonce = [0u8; 12];
    nonce[0..8].copy_from_slice(&block_idx.to_le_bytes());
    nonce[8..12].copy_from_slice(b"TTFS");
    nonce
}

// =========================================================================
// Low-Level Block Encryption & Superblock / Bitmap / Inode Access
// =========================================================================

fn read_encrypted_block(st: &mut TtfsRuntime, block_idx: u64, dst: &mut [u8; BLOCK_SIZE]) -> bool {
    if !st.unlocked || block_idx == 0 || block_idx >= st.total_blocks {
        return false;
    }

    unsafe {
        if !c_block_read(BLOCK_TAG_TABLE, st.tag_buf.as_mut_ptr()) {
            return false;
        }
        if !c_block_read(block_idx, dst.as_mut_ptr()) {
            return false;
        }
    }

    let tag_off = (block_idx as usize) * 16;
    let mut tag = [0u8; 16];
    tag.copy_from_slice(&st.tag_buf[tag_off..tag_off + 16]);

    let nonce = block_nonce(block_idx);
    let aad = block_idx.to_le_bytes();
    if !aead_decrypt_inplace(&st.vmk, &nonce, &aad, dst, &tag) {
        return false;
    }

    st.verified_reads = st.verified_reads.wrapping_add(1);
    true
}

fn write_encrypted_block(st: &mut TtfsRuntime, block_idx: u64, src: &[u8; BLOCK_SIZE]) -> bool {
    if !st.unlocked || block_idx == 0 || block_idx >= st.total_blocks || block_idx == BLOCK_TAG_TABLE {
        return false;
    }

    st.io_tmp.copy_from_slice(src);
    let nonce = block_nonce(block_idx);
    let aad = block_idx.to_le_bytes();
    let tag = aead_encrypt_inplace(&st.vmk, &nonce, &aad, &mut st.io_tmp);

    unsafe {
        if !c_block_write(block_idx, st.io_tmp.as_ptr()) {
            return false;
        }
        if !c_block_read(BLOCK_TAG_TABLE, st.tag_buf.as_mut_ptr()) {
            return false;
        }
    }

    let tag_off = (block_idx as usize) * 16;
    st.tag_buf[tag_off..tag_off + 16].copy_from_slice(&tag);

    unsafe {
        if !c_block_write(BLOCK_TAG_TABLE, st.tag_buf.as_ptr()) {
            return false;
        }
    }

    st.encrypted_writes = st.encrypted_writes.wrapping_add(1);
    true
}

fn alloc_data_block(st: &mut TtfsRuntime) -> Option<u64> {
    let mut bmap = [0u8; BLOCK_SIZE];
    if !read_encrypted_block(st, BLOCK_BITMAP, &mut bmap) {
        return None;
    }

    for idx in BLOCK_DATA_START..st.total_blocks {
        let byte_i = (idx / 8) as usize;
        let bit_i = (idx % 8) as u8;
        if (bmap[byte_i] & (1 << bit_i)) == 0 {
            bmap[byte_i] |= 1 << bit_i;
            if write_encrypted_block(st, BLOCK_BITMAP, &bmap) {
                return Some(idx);
            }
            return None;
        }
    }
    None
}

fn get_inode(st: &mut TtfsRuntime, inode_id: u64) -> Option<TtfsInode> {
    if inode_id == 0 || inode_id as usize > MAX_INODES {
        return None;
    }
    let idx = (inode_id - 1) as usize;
    let blk_off = (idx / INODES_PER_BLOCK) as u64;
    let slot = idx % INODES_PER_BLOCK;

    let mut blk = [0u8; BLOCK_SIZE];
    if !read_encrypted_block(st, BLOCK_INODE_START + blk_off, &mut blk) {
        return None;
    }

    let ptr = unsafe { blk.as_ptr().add(slot * INODE_SIZE) as *const TtfsInode };
    let inode = unsafe { *ptr };
    if inode.file_type == FILE_TYPE_NONE {
        return None;
    }
    Some(inode)
}

fn put_inode(st: &mut TtfsRuntime, inode: &TtfsInode) -> bool {
    if inode.inode_id == 0 || inode.inode_id as usize > MAX_INODES {
        return false;
    }
    let idx = (inode.inode_id - 1) as usize;
    let blk_off = (idx / INODES_PER_BLOCK) as u64;
    let slot = idx % INODES_PER_BLOCK;

    let mut blk = [0u8; BLOCK_SIZE];
    if !read_encrypted_block(st, BLOCK_INODE_START + blk_off, &mut blk) {
        return false;
    }

    let ptr = unsafe { blk.as_mut_ptr().add(slot * INODE_SIZE) as *mut TtfsInode };
    unsafe {
        *ptr = *inode;
    }
    write_encrypted_block(st, BLOCK_INODE_START + blk_off, &blk)
}

fn create_node(
    st: &mut TtfsRuntime,
    parent_id: u64,
    name: &[u8],
    file_type: u8,
    permissions: u32,
    data: &[u8],
) -> u64 {
    let mut free_id = 0u64;
    for blk_off in 0..INODE_TABLE_BLOCKS as u64 {
        let mut blk = [0u8; BLOCK_SIZE];
        if !read_encrypted_block(st, BLOCK_INODE_START + blk_off, &mut blk) {
            return 0;
        }
        for slot in 0..INODES_PER_BLOCK {
            let ptr = unsafe { blk.as_ptr().add(slot * INODE_SIZE) as *const TtfsInode };
            let inode = unsafe { *ptr };
            if inode.file_type == FILE_TYPE_NONE {
                free_id = blk_off * (INODES_PER_BLOCK as u64) + (slot as u64) + 1;
                break;
            }
        }
        if free_id != 0 {
            break;
        }
    }
    if free_id == 0 {
        return 0;
    }

    let mut new_inode = TtfsInode {
        inode_id: free_id,
        parent_id,
        file_type,
        _pad0: [0; 3],
        permissions,
        size_bytes: data.len() as u64,
        created_at: 1795017600,
        modified_at: 1795017600,
        direct_blocks: [0u64; 12],
        indirect_block: 0,
        double_indirect_block: 0,
        name_len: name.len().min(63) as u8,
        name: [0u8; 63],
        reserved: [0u8; 32],
    };
    let nlen = name.len().min(63);
    new_inode.name[..nlen].copy_from_slice(&name[..nlen]);

    if file_type != FILE_TYPE_DIR && !data.is_empty() {
        let mut offset = 0usize;
        let mut blk_slot = 0usize;
        while offset < data.len() && blk_slot < 12 {
            let Some(data_blk) = alloc_data_block(st) else {
                return 0;
            };
            let mut chunk = [0u8; BLOCK_SIZE];
            let take = (data.len() - offset).min(BLOCK_SIZE);
            chunk[..take].copy_from_slice(&data[offset..offset + take]);
            if !write_encrypted_block(st, data_blk, &chunk) {
                return 0;
            }
            new_inode.direct_blocks[blk_slot] = data_blk;
            offset += take;
            blk_slot += 1;
        }
        new_inode.size_bytes = offset as u64;
    }

    if !put_inode(st, &new_inode) {
        return 0;
    }
    free_id
}

fn populate_initial_vfs(st: &mut TtfsRuntime) {
    // Inode 1 is always Root "/"
    let root = TtfsInode {
        inode_id: 1,
        parent_id: 1,
        file_type: FILE_TYPE_DIR,
        _pad0: [0; 3],
        permissions: PERM_USER_READ,
        size_bytes: 0,
        created_at: 1795017600,
        modified_at: 1795017600,
        direct_blocks: [0u64; 12],
        indirect_block: 0,
        double_indirect_block: 0,
        name_len: 1,
        name: {
            let mut n = [0u8; 63];
            n[0] = b'/';
            n
        },
        reserved: [0u8; 32],
    };
    let _ = put_inode(st, &root);

    let sys_id = create_node(st, 1, b"system", FILE_TYPE_DIR, PERM_SYSTEM_ONLY, b"");
    let apps_id = create_node(st, 1, b"apps", FILE_TYPE_DIR, PERM_USER_READ, b"");
    let home_id = create_node(st, 1, b"home", FILE_TYPE_DIR, PERM_USER_READ | PERM_USER_WRITE, b"");
    let models_id = create_node(st, 1, b"models", FILE_TYPE_DIR, PERM_USER_READ, b"");
    let tmp_id = create_node(st, 1, b"tmp", FILE_TYPE_DIR, PERM_USER_READ | PERM_USER_WRITE, b"");

    let proj_id = create_node(st, home_id, b"projects", FILE_TYPE_DIR, PERM_USER_READ | PERM_USER_WRITE, b"");
    let docs_id = create_node(st, home_id, b"documents", FILE_TYPE_DIR, PERM_USER_READ | PERM_USER_WRITE, b"");
    let sec_id = create_node(st, home_id, b"security_reports", FILE_TYPE_DIR, PERM_USER_READ | PERM_USER_WRITE, b"");
    let vault_id = create_node(st, home_id, b"vault", FILE_TYPE_DIR, PERM_VAULT_ENC, b"");

    // Populate /system
    create_node(
        st,
        sys_id,
        b"ttos.conf",
        FILE_TYPE_FILE,
        PERM_SYSTEM_ONLY,
        b"kernel=ttos-1.0\nfs=TTFS_1.0\ncipher=ChaCha20-Poly1305\nblock_size=4096\n",
    );
    create_node(
        st,
        sys_id,
        b"theme.cfg",
        FILE_TYPE_FILE,
        PERM_USER_READ,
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
        create_node(st, apps_id, app, FILE_TYPE_APP, PERM_USER_READ, b"TTOS_SANDBOXED_BUNDLE_1.0");
    }

    // Populate /home/projects
    create_node(
        st,
        proj_id,
        b"scanner.py",
        FILE_TYPE_FILE,
        PERM_USER_READ | PERM_USER_WRITE,
        b"import tt_ui, tt_net\n\nwin = tt_ui.Window(\"Port Check\", 400, 280)\nfor port in [22, 80, 443]:\n    tt_net.probe(\"10.0.2.2\", port)\nwin.run()\n",
    );
    create_node(
        st,
        proj_id,
        b"hello_ui.js",
        FILE_TYPE_FILE,
        PERM_USER_READ | PERM_USER_WRITE,
        b"const win = new tt_ui.Window(\"TT-UI Demo\", 360, 220);\nwin.addLabel(\"Hello from QuickJS on TTFS!\");\nwin.run();\n",
    );

    // Populate /home/documents
    create_node(
        st,
        docs_id,
        b"welcome.txt",
        FILE_TYPE_FILE,
        PERM_USER_READ | PERM_USER_WRITE,
        b"Welcome to TTOS 1.0!\nAll blocks in /home are encrypted with ChaCha20-Poly1305.\n",
    );

    // Populate /home/security_reports
    create_node(
        st,
        sec_id,
        b"audit_boot.log",
        FILE_TYPE_FILE,
        PERM_USER_READ,
        b"[TT-Sec] NX-Bit: ENABLED\n[TT-Sec] Heap Zeroing: ENABLED\n[TT-Sec] TTFS Poly1305: OK\n",
    );

    // Populate /home/vault
    create_node(
        st,
        vault_id,
        b"keys.vault",
        FILE_TYPE_FILE,
        PERM_VAULT_ENC,
        b"VAULT_ENTRY: ChaCha20-Poly1305 hardware-isolated vault block.\n",
    );

    // Populate /models & /tmp
    create_node(
        st,
        models_id,
        b"tinyllama.meta",
        FILE_TYPE_FILE,
        PERM_USER_READ,
        b"model=TinyLlama-1.1B-Q4\nmode=RAM_OFFLINE_STEALTH_COMPATIBLE\n",
    );
    create_node(
        st,
        tmp_id,
        b"session.tmp",
        FILE_TYPE_FILE,
        PERM_USER_READ | PERM_USER_WRITE,
        b"Ephemeral session scratchpad (wiped on power-off).\n",
    );
}

fn format_volume(st: &mut TtfsRuntime, stealth_mode: bool) -> bool {
    st.vmk = entropy_key_256(&mut st.entropy_counter);
    st.unlocked = true;

    // Zero tag table first
    st.tag_buf = [0u8; BLOCK_SIZE];
    unsafe {
        if !c_block_write(BLOCK_TAG_TABLE, st.tag_buf.as_ptr()) {
            return false;
        }
    }

    // Write encrypted free-block bitmap (blocks 0..7 reserved)
    let mut init_bmap = [0u8; BLOCK_SIZE];
    init_bmap[0] = 0xFF; // Blocks 0..7 used
    if !write_encrypted_block(st, BLOCK_BITMAP, &init_bmap) {
        return false;
    }

    // Write empty encrypted inode table & journal
    let zero_blk = [0u8; BLOCK_SIZE];
    for b in 0..INODE_TABLE_BLOCKS as u64 {
        if !write_encrypted_block(st, BLOCK_INODE_START + b, &zero_blk) {
            return false;
        }
    }
    if !write_encrypted_block(st, BLOCK_JOURNAL, &zero_blk) {
        return false;
    }

    // Build Superblock (Block 0)
    let mut sb = TtfsSuperblock {
        magic: TTFS_MAGIC,
        version: 1,
        block_size: BLOCK_SIZE as u32,
        total_blocks: st.total_blocks,
        inode_count: MAX_INODES as u64,
        kdf_salt: entropy_key_256(&mut st.entropy_counter),
        master_nonce: [0u8; 24],
        encrypted_vmk: [0u8; 48],
        reserved: [0u8; 3960],
    };
    let nonce_entropy = entropy_key_256(&mut st.entropy_counter);
    sb.master_nonce.copy_from_slice(&nonce_entropy[0..24]);

    if !stealth_mode {
        let kek = derive_key(DEFAULT_PASSPHRASE, &sb.kdf_salt);
        let mut nonce12 = [0u8; 12];
        nonce12.copy_from_slice(&sb.master_nonce[0..12]);
        let mut vmk_ct = st.vmk;
        let tag = aead_encrypt_inplace(&kek, &nonce12, &TTFS_MAGIC, &mut vmk_ct);
        sb.encrypted_vmk[0..32].copy_from_slice(&vmk_ct);
        sb.encrypted_vmk[32..48].copy_from_slice(&tag);
    }

    let sb_bytes = unsafe {
        slice::from_raw_parts((&sb as *const TtfsSuperblock) as *const u8, BLOCK_SIZE)
    };
    unsafe {
        if !c_block_write(BLOCK_SUPERBLOCK, sb_bytes.as_ptr()) {
            return false;
        }
    }

    populate_initial_vfs(st);

    // In Normal Mode, wipe plaintext VMK from RAM until user enters boot passphrase
    if !stealth_mode {
        for byte in st.vmk.iter_mut() {
            unsafe { core::ptr::write_volatile(byte, 0) };
        }
        st.unlocked = false;
    }

    true
}

// =========================================================================
// C FFI Exports for TTOS C++ Kernel
// =========================================================================

#[no_mangle]
pub extern "C" fn ttfs_rust_init(stealth_mode: bool, total_blocks: u64) -> bool {
    let st = unsafe { STATE.get_mut() };
    st.stealth_mode = stealth_mode;
    st.total_blocks = if total_blocks > BLOCK_DATA_START && total_blocks <= MAX_BLOCKS as u64 {
        total_blocks
    } else {
        MAX_BLOCKS as u64
    };
    st.verified_reads = 0;
    st.encrypted_writes = 0;
    st.unlocked = false;

    let ok = format_volume(st, stealth_mode);
    st.initialized = ok;
    ok
}

#[no_mangle]
pub extern "C" fn ttfs_rust_is_unlocked() -> bool {
    let st = unsafe { STATE.get_mut() };
    st.initialized && st.unlocked
}

#[no_mangle]
pub extern "C" fn ttfs_rust_unlock(pw_ptr: *const u8, pw_len: usize) -> bool {
    let st = unsafe { STATE.get_mut() };
    if !st.initialized {
        return false;
    }
    if st.unlocked {
        return true;
    }
    if pw_ptr.is_null() {
        return false;
    }

    let password = unsafe { slice::from_raw_parts(pw_ptr, pw_len) };
    unsafe {
        if !c_block_read(BLOCK_SUPERBLOCK, st.block_buf.as_mut_ptr()) {
            return false;
        }
    }
    let sb = unsafe { *(st.block_buf.as_ptr() as *const TtfsSuperblock) };
    if sb.magic != TTFS_MAGIC {
        return false;
    }

    let kek = derive_key(password, &sb.kdf_salt);
    let mut nonce12 = [0u8; 12];
    nonce12.copy_from_slice(&sb.master_nonce[0..12]);

    let mut candidate_vmk = [0u8; 32];
    candidate_vmk.copy_from_slice(&sb.encrypted_vmk[0..32]);
    let mut tag = [0u8; 16];
    tag.copy_from_slice(&sb.encrypted_vmk[32..48]);

    if !aead_decrypt_inplace(&kek, &nonce12, &TTFS_MAGIC, &mut candidate_vmk, &tag) {
        return false;
    }

    st.vmk = candidate_vmk;
    st.unlocked = true;
    st.verified_reads = st.verified_reads.wrapping_add(1);
    true
}

#[no_mangle]
pub extern "C" fn ttfs_rust_lock() {
    let st = unsafe { STATE.get_mut() };
    if st.stealth_mode {
        return;
    }
    for byte in st.vmk.iter_mut() {
        unsafe { core::ptr::write_volatile(byte, 0) };
    }
    st.unlocked = false;
}

#[no_mangle]
pub extern "C" fn ttfs_rust_get_stats(out: *mut TtfsStats) {
    if out.is_null() {
        return;
    }
    let st = unsafe { STATE.get_mut() };
    let mut used_blocks = BLOCK_DATA_START;
    let mut used_inodes = 0u64;

    if st.unlocked {
        let mut bmap = [0u8; BLOCK_SIZE];
        if read_encrypted_block(st, BLOCK_BITMAP, &mut bmap) {
            used_blocks = 0;
            for idx in 0..st.total_blocks {
                let byte_i = (idx / 8) as usize;
                let bit_i = (idx % 8) as u8;
                if (bmap[byte_i] & (1 << bit_i)) != 0 {
                    used_blocks += 1;
                }
            }
        }
        for b in 0..INODE_TABLE_BLOCKS as u64 {
            let mut blk = [0u8; BLOCK_SIZE];
            if read_encrypted_block(st, BLOCK_INODE_START + b, &mut blk) {
                for slot in 0..INODES_PER_BLOCK {
                    let ptr = unsafe { blk.as_ptr().add(slot * INODE_SIZE) as *const TtfsInode };
                    if unsafe { (*ptr).file_type } != FILE_TYPE_NONE {
                        used_inodes += 1;
                    }
                }
            }
        }
    }

    unsafe {
        *out = TtfsStats {
            total_blocks: st.total_blocks,
            used_blocks,
            free_blocks: st.total_blocks.saturating_sub(used_blocks),
            inode_count: MAX_INODES as u64,
            used_inodes,
            verified_reads: st.verified_reads,
            encrypted_writes: st.encrypted_writes,
            stealth_mode: st.stealth_mode,
            unlocked: st.unlocked,
        };
    }
}

#[no_mangle]
pub extern "C" fn ttfs_rust_lookup_path(path_ptr: *const u8, path_len: usize) -> u64 {
    let st = unsafe { STATE.get_mut() };
    if !st.unlocked || path_ptr.is_null() || path_len == 0 {
        return 0;
    }
    let path = unsafe { slice::from_raw_parts(path_ptr, path_len) };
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

        let mut found = 0u64;
        for b in 0..INODE_TABLE_BLOCKS as u64 {
            let mut blk = [0u8; BLOCK_SIZE];
            if !read_encrypted_block(st, BLOCK_INODE_START + b, &mut blk) {
                return 0;
            }
            for slot in 0..INODES_PER_BLOCK {
                let ptr = unsafe { blk.as_ptr().add(slot * INODE_SIZE) as *const TtfsInode };
                let inode = unsafe { *ptr };
                if inode.file_type != FILE_TYPE_NONE && inode.parent_id == cur_dir && inode.inode_id != 1 {
                    let nlen = (inode.name_len as usize).min(63);
                    if &inode.name[..nlen] == seg {
                        found = inode.inode_id;
                        break;
                    }
                }
            }
            if found != 0 {
                break;
            }
        }
        if found == 0 {
            return 0;
        }
        cur_dir = found;
    }
    cur_dir
}

#[no_mangle]
pub extern "C" fn ttfs_rust_list_dir(
    dir_inode: u64,
    out_entries: *mut VfsDirEntry,
    max_entries: usize,
) -> usize {
    let st = unsafe { STATE.get_mut() };
    if !st.unlocked || out_entries.is_null() || max_entries == 0 {
        return 0;
    }

    let mut count = 0usize;
    for b in 0..INODE_TABLE_BLOCKS as u64 {
        let mut blk = [0u8; BLOCK_SIZE];
        if !read_encrypted_block(st, BLOCK_INODE_START + b, &mut blk) {
            break;
        }
        for slot in 0..INODES_PER_BLOCK {
            let ptr = unsafe { blk.as_ptr().add(slot * INODE_SIZE) as *const TtfsInode };
            let inode = unsafe { *ptr };
            if inode.file_type != FILE_TYPE_NONE && inode.inode_id != 1 && inode.parent_id == dir_inode {
                let mut entry = VfsDirEntry {
                    inode_id: inode.inode_id,
                    parent_id: inode.parent_id,
                    file_type: inode.file_type,
                    _pad: [0; 3],
                    permissions: inode.permissions,
                    size_bytes: inode.size_bytes,
                    name: [0u8; 64],
                };
                let nlen = (inode.name_len as usize).min(63);
                entry.name[..nlen].copy_from_slice(&inode.name[..nlen]);
                entry.name[nlen] = 0;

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
    if !st.unlocked || out_buf.is_null() {
        return -1;
    }

    let Some(inode) = get_inode(st, inode_id) else {
        return -1;
    };
    if inode.file_type == FILE_TYPE_DIR {
        return -1;
    }

    let total = (inode.size_bytes as usize).min(max_len);
    let out_slice = unsafe { slice::from_raw_parts_mut(out_buf, total) };
    let mut copied = 0usize;
    let mut blk_slot = 0usize;

    while copied < total && blk_slot < 12 {
        let data_blk = inode.direct_blocks[blk_slot];
        if data_blk == 0 {
            break;
        }
        let mut blk = [0u8; BLOCK_SIZE];
        if !read_encrypted_block(st, data_blk, &mut blk) {
            return -2; // Poly1305 authentication failed
        }
        let take = (total - copied).min(BLOCK_SIZE);
        out_slice[copied..copied + take].copy_from_slice(&blk[..take]);
        copied += take;
        blk_slot += 1;
    }

    copied as i64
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
    if !st.unlocked || name_ptr.is_null() || name_len == 0 {
        return 0;
    }

    let name = unsafe { slice::from_raw_parts(name_ptr, name_len) };
    let data = if data_ptr.is_null() || data_len == 0 {
        &[][..]
    } else {
        unsafe { slice::from_raw_parts(data_ptr, data_len) }
    };

    create_node(st, dir_inode, name, file_type, permissions, data)
}
