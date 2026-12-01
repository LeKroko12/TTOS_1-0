// TTOS 1.0 - Cryptographic Primitives (#![no_std], zero external crates)
//   - RFC 8439 ChaCha20 & Poly1305 AEAD
//   - FIPS 180-4 SHA-256
//   - BLAKE3 (hash mode, 32-byte digest)
//   - RFC 2104 / RFC 4231 HMAC-SHA256
//   - RFC 8018 PBKDF2-HMAC-SHA256
//   - Shared RDRAND + ChaCha20-DRBG
//   - FFI Exports: ttcrypto_sha256, ttcrypto_blake3, ttcrypto_chacha20, ttcrypto_random, ttcrypto_selftest

pub mod blake3;

use core::ptr;
use core::slice;

use crate::abi::{zero_bytes, SyncCell, TTOS_ERR_INVAL, TTOS_OK};
use crate::klog;

pub use blake3::{blake3 as blake3_hash, Blake3};

// =========================================================================
// Constant-Time Utilities
// =========================================================================

#[inline]
pub fn ct_eq(a: &[u8], b: &[u8]) -> bool {
    if a.len() != b.len() {
        return false;
    }
    let mut diff: u8 = 0;
    for i in 0..a.len() {
        diff |= a[i] ^ b[i];
    }
    diff == 0
}

// =========================================================================
// RFC 8439 ChaCha20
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

pub fn chacha20_block(key: &[u8; 32], counter: u32, nonce: &[u8; 12]) -> [u8; 64] {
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

pub fn chacha20_xor_inplace(key: &[u8; 32], start_counter: u32, nonce: &[u8; 12], data: &mut [u8]) {
    let mut counter = start_counter;
    let mut offset = 0usize;
    while offset < data.len() {
        let mut ks = chacha20_block(key, counter, nonce);
        let take = (data.len() - offset).min(64);
        for i in 0..take {
            data[offset + i] ^= ks[i];
        }
        zero_bytes(&mut ks);
        offset += take;
        counter = counter.wrapping_add(1);
    }
}

// =========================================================================
// RFC 8439 Poly1305 & ChaCha20-Poly1305 AEAD
// =========================================================================

pub struct Poly1305 {
    r: [u32; 5],
    pad: [u32; 4],
    h: [u32; 5],
}

impl Poly1305 {
    pub fn new(key: &[u8; 32]) -> Self {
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

        zero_bytes(&mut k);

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

    pub fn update_block(&mut self, block: &[u8]) {
        let mut tmp = [0u8; 16];
        let blen = block.len().min(16);
        tmp[..blen].copy_from_slice(&block[..blen]);
        let hibit: u32 = if blen == 16 {
            1 << 24
        } else {
            tmp[blen] = 1;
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

    pub fn update_aead_segment(&mut self, data: &[u8]) {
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

    pub fn finish(mut self) -> [u8; 16] {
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

pub fn compute_aead_tag(
    key: &[u8; 32],
    nonce: &[u8; 12],
    aad: &[u8],
    ciphertext: &[u8],
) -> [u8; 16] {
    let mut poly_block = chacha20_block(key, 0, nonce);
    let mut poly_key = [0u8; 32];
    poly_key.copy_from_slice(&poly_block[0..32]);
    zero_bytes(&mut poly_block);

    let mut poly = Poly1305::new(&poly_key);
    zero_bytes(&mut poly_key);

    poly.update_aead_segment(aad);
    poly.update_aead_segment(ciphertext);

    let mut lengths = [0u8; 16];
    lengths[0..8].copy_from_slice(&(aad.len() as u64).to_le_bytes());
    lengths[8..16].copy_from_slice(&(ciphertext.len() as u64).to_le_bytes());
    poly.update_block(&lengths);
    poly.finish()
}

pub fn aead_encrypt_inplace(
    key: &[u8; 32],
    nonce: &[u8; 12],
    aad: &[u8],
    buf: &mut [u8],
) -> [u8; 16] {
    chacha20_xor_inplace(key, 1, nonce, buf);
    compute_aead_tag(key, nonce, aad, buf)
}

pub fn aead_decrypt_inplace(
    key: &[u8; 32],
    nonce: &[u8; 12],
    aad: &[u8],
    buf: &mut [u8],
    expected_tag: &[u8; 16],
) -> bool {
    let calc_tag = compute_aead_tag(key, nonce, aad, buf);
    if !ct_eq(&calc_tag, expected_tag) {
        return false;
    }
    chacha20_xor_inplace(key, 1, nonce, buf);
    true
}

// =========================================================================
// FIPS 180-4 SHA-256
// =========================================================================

const SHA256_INIT: [u32; 8] = [
    0x6a09_e667, 0xbb67_ae85, 0x3c6e_f372, 0xa54f_f53a,
    0x510e_527f, 0x9b05_688c, 0x1f83_d9ab, 0x5be0_cd19,
];

const SHA256_K: [u32; 64] = [
    0x428a_2f98, 0x7137_4491, 0xb5c0_fbcf, 0xe9b5_dba5,
    0x3956_c25b, 0x59f1_11f1, 0x923f_82a4, 0xab1c_5ed5,
    0xd807_aa98, 0x1283_5b01, 0x2431_85be, 0x550c_7dc3,
    0x72be_5d74, 0x80de_b1fe, 0x9bdc_06a7, 0xc19b_f174,
    0xe49b_69c1, 0xefbe_4786, 0x0fc1_9dc6, 0x240c_a1cc,
    0x2de9_2c6f, 0x4a74_84aa, 0x5cb0_a9dc, 0x76f9_88da,
    0x983e_5152, 0xa831_c66d, 0xb003_27c8, 0xbf59_7fc7,
    0xc6e0_0bf3, 0xd5a7_9147, 0x06ca_6351, 0x1429_2967,
    0x27b7_0a85, 0x2e1b_2138, 0x4d2c_6dfc, 0x5338_0d13,
    0x650a_7354, 0x766a_0abb, 0x81c2_c92e, 0x9272_2c85,
    0xa2bf_e8a1, 0xa81a_664b, 0xc24b_8b70, 0xc76c_51a3,
    0xd192_e819, 0xd699_0624, 0xf40e_3585, 0x106a_a070,
    0x19a4_c116, 0x1e37_6c08, 0x2748_774c, 0x34b0_bcb5,
    0x391c_0cb3, 0x4ed8_aa4a, 0x5b9c_ca4f, 0x682e_6ff3,
    0x748f_82ee, 0x78a5_636f, 0x84c8_7814, 0x8cc7_0208,
    0x90be_fffa, 0xa450_6ceb, 0xbef9_a3f7, 0xc671_78f2,
];

#[derive(Clone, Copy)]
pub struct Sha256 {
    state: [u32; 8],
    buf: [u8; 64],
    buf_len: usize,
    total_len: u64,
}

impl Sha256 {
    pub const fn new() -> Self {
        Self {
            state: SHA256_INIT,
            buf: [0u8; 64],
            buf_len: 0,
            total_len: 0,
        }
    }

    fn compress(state: &mut [u32; 8], block: &[u8; 64]) {
        let mut w = [0u32; 64];
        for i in 0..16 {
            let off = i * 4;
            w[i] = u32::from_be_bytes([block[off], block[off + 1], block[off + 2], block[off + 3]]);
        }
        for i in 16..64 {
            let s0 = w[i - 15].rotate_right(7) ^ w[i - 15].rotate_right(18) ^ (w[i - 15] >> 3);
            let s1 = w[i - 2].rotate_right(17) ^ w[i - 2].rotate_right(19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16]
                .wrapping_add(s0)
                .wrapping_add(w[i - 7])
                .wrapping_add(s1);
        }

        let mut a = state[0];
        let mut b = state[1];
        let mut c = state[2];
        let mut d = state[3];
        let mut e = state[4];
        let mut f = state[5];
        let mut g = state[6];
        let mut h = state[7];

        for i in 0..64 {
            let s1 = e.rotate_right(6) ^ e.rotate_right(11) ^ e.rotate_right(25);
            let ch = (e & f) ^ ((!e) & g);
            let temp1 = h
                .wrapping_add(s1)
                .wrapping_add(ch)
                .wrapping_add(SHA256_K[i])
                .wrapping_add(w[i]);
            let s0 = a.rotate_right(2) ^ a.rotate_right(13) ^ a.rotate_right(22);
            let maj = (a & b) ^ (a & c) ^ (b & c);
            let temp2 = s0.wrapping_add(maj);

            h = g;
            g = f;
            f = e;
            e = d.wrapping_add(temp1);
            d = c;
            c = b;
            b = a;
            a = temp1.wrapping_add(temp2);
        }

        state[0] = state[0].wrapping_add(a);
        state[1] = state[1].wrapping_add(b);
        state[2] = state[2].wrapping_add(c);
        state[3] = state[3].wrapping_add(d);
        state[4] = state[4].wrapping_add(e);
        state[5] = state[5].wrapping_add(f);
        state[6] = state[6].wrapping_add(g);
        state[7] = state[7].wrapping_add(h);
    }

    pub fn update(&mut self, data: &[u8]) {
        if data.is_empty() {
            return;
        }
        self.total_len = self.total_len.wrapping_add(data.len() as u64);
        let mut offset = 0usize;

        if self.buf_len > 0 {
            let need = 64 - self.buf_len;
            let take = data.len().min(need);
            self.buf[self.buf_len..self.buf_len + take].copy_from_slice(&data[..take]);
            self.buf_len += take;
            offset += take;
            if self.buf_len == 64 {
                let block = self.buf;
                Self::compress(&mut self.state, &block);
                self.buf_len = 0;
            }
        }

        while offset + 64 <= data.len() {
            let mut block = [0u8; 64];
            block.copy_from_slice(&data[offset..offset + 64]);
            Self::compress(&mut self.state, &block);
            offset += 64;
        }

        let rem = data.len() - offset;
        if rem > 0 {
            self.buf[..rem].copy_from_slice(&data[offset..]);
            self.buf_len = rem;
        }
    }

    pub fn finalize(mut self) -> [u8; 32] {
        let bit_len = self.total_len.wrapping_mul(8);

        self.buf[self.buf_len] = 0x80;
        self.buf_len += 1;

        if self.buf_len > 56 {
            for b in self.buf[self.buf_len..64].iter_mut() {
                *b = 0;
            }
            let block = self.buf;
            Self::compress(&mut self.state, &block);
            self.buf = [0u8; 64];
        } else {
            for b in self.buf[self.buf_len..56].iter_mut() {
                *b = 0;
            }
        }

        self.buf[56..64].copy_from_slice(&bit_len.to_be_bytes());
        let block = self.buf;
        Self::compress(&mut self.state, &block);

        let mut out = [0u8; 32];
        for i in 0..8 {
            out[i * 4..i * 4 + 4].copy_from_slice(&self.state[i].to_be_bytes());
        }
        self.zeroize();
        out
    }

    pub fn zeroize(&mut self) {
        zero_bytes(&mut self.buf);
        for word in self.state.iter_mut() {
            unsafe {
                core::ptr::write_volatile(word, 0);
            }
        }
        self.buf_len = 0;
        self.total_len = 0;
    }
}

pub fn sha256(data: &[u8]) -> [u8; 32] {
    let mut ctx = Sha256::new();
    ctx.update(data);
    ctx.finalize()
}

// =========================================================================
// RFC 2104 / RFC 4231 HMAC-SHA256
// =========================================================================

pub struct HmacSha256 {
    ipad_ctx: Sha256,
    opad_ctx: Sha256,
}

impl HmacSha256 {
    pub fn new(key: &[u8]) -> Self {
        let mut key_block = [0u8; 64];
        if key.len() > 64 {
            let mut digest = sha256(key);
            key_block[..32].copy_from_slice(&digest);
            zero_bytes(&mut digest);
        } else {
            key_block[..key.len()].copy_from_slice(key);
        }

        let mut ipad = [0x36u8; 64];
        let mut opad = [0x5cu8; 64];
        for i in 0..64 {
            ipad[i] ^= key_block[i];
            opad[i] ^= key_block[i];
        }
        zero_bytes(&mut key_block);

        let mut ipad_ctx = Sha256::new();
        ipad_ctx.update(&ipad);
        zero_bytes(&mut ipad);

        let mut opad_ctx = Sha256::new();
        opad_ctx.update(&opad);
        zero_bytes(&mut opad);

        Self { ipad_ctx, opad_ctx }
    }

    pub fn mac(&self, data: &[u8]) -> [u8; 32] {
        let mut inner = self.ipad_ctx;
        inner.update(data);
        let mut inner_hash = inner.finalize();

        let mut outer = self.opad_ctx;
        outer.update(&inner_hash);
        zero_bytes(&mut inner_hash);
        outer.finalize()
    }

    pub fn mac_two(&self, part1: &[u8], part2: &[u8]) -> [u8; 32] {
        let mut inner = self.ipad_ctx;
        inner.update(part1);
        inner.update(part2);
        let mut inner_hash = inner.finalize();

        let mut outer = self.opad_ctx;
        outer.update(&inner_hash);
        zero_bytes(&mut inner_hash);
        outer.finalize()
    }

    pub fn zeroize(&mut self) {
        self.ipad_ctx.zeroize();
        self.opad_ctx.zeroize();
    }
}

pub fn hmac_sha256(key: &[u8], data: &[u8]) -> [u8; 32] {
    let mut hmac = HmacSha256::new(key);
    let mac = hmac.mac(data);
    hmac.zeroize();
    mac
}

// =========================================================================
// RFC 8018 PBKDF2-HMAC-SHA256
// =========================================================================

pub fn pbkdf2_hmac_sha256(password: &[u8], salt: &[u8], iterations: u32, out: &mut [u8]) {
    if out.is_empty() {
        return;
    }
    if iterations == 0 {
        for b in out.iter_mut() {
            *b = 0;
        }
        return;
    }

    let mut prf = HmacSha256::new(password);
    let mut offset = 0usize;
    let mut block_idx: u32 = 1;

    while offset < out.len() {
        let idx_be = block_idx.to_be_bytes();
        let mut u = prf.mac_two(salt, &idx_be);
        let mut t = u;

        let mut iter = 1u32;
        while iter < iterations {
            u = prf.mac(&u);
            for i in 0..32 {
                t[i] ^= u[i];
            }
            iter += 1;
        }

        let take = (out.len() - offset).min(32);
        out[offset..offset + take].copy_from_slice(&t[..take]);
        zero_bytes(&mut u);
        zero_bytes(&mut t);

        offset += take;
        block_idx = block_idx.wrapping_add(1);
    }

    prf.zeroize();
}

// =========================================================================
// Shared Entropy & ChaCha20-DRBG (RDRAND with retry, fallback to DRBG)
// =========================================================================

#[cfg(target_arch = "x86_64")]
fn rdtsc() -> u64 {
    let lo: u32;
    let hi: u32;
    unsafe {
        core::arch::asm!("rdtsc", out("eax") lo, out("edx") hi, options(nomem, nostack));
    }
    ((hi as u64) << 32) | (lo as u64)
}

#[cfg(not(target_arch = "x86_64"))]
fn rdtsc() -> u64 {
    klog::uptime_ms().wrapping_mul(1_000_000)
}

#[cfg(target_arch = "x86_64")]
fn cpu_has_rdrand() -> bool {
    let ecx: u32;
    unsafe {
        core::arch::asm!(
            "mov {tmp}, rbx",
            "mov eax, 1",
            "cpuid",
            "mov rbx, {tmp}",
            tmp = out(reg) _,
            out("eax") _,
            out("ecx") ecx,
            out("edx") _,
            options(nomem, nostack),
        );
    }
    (ecx & (1u32 << 30)) != 0
}

#[cfg(not(target_arch = "x86_64"))]
fn cpu_has_rdrand() -> bool {
    false
}

#[cfg(target_arch = "x86_64")]
fn try_rdrand_u64() -> Option<u64> {
    if !cpu_has_rdrand() {
        return None;
    }
    for _ in 0..10 {
        let val: u64;
        let ok: u8;
        unsafe {
            core::arch::asm!(
                "rdrand {v}",
                "setc {ok}",
                v = out(reg) val,
                ok = out(reg_byte) ok,
                options(nomem, nostack),
            );
        }
        if ok != 0 {
            return Some(val);
        }
    }
    None
}

#[cfg(not(target_arch = "x86_64"))]
fn try_rdrand_u64() -> Option<u64> {
    None
}

struct Drbg {
    key: [u8; 32],
    counter: u64,
}

impl Drbg {
    const fn new() -> Self {
        Self {
            key: [0u8; 32],
            counter: 1,
        }
    }

    fn mix_entropy(&mut self, extra_salt: &[u8]) {
        self.counter = self.counter.wrapping_add(1);
        let mut h = Sha256::new();
        h.update(&self.key);
        h.update(&self.counter.to_le_bytes());
        h.update(&klog::uptime_ms().to_le_bytes());
        h.update(extra_salt);

        let mut acc: u64 = 0x9E37_79B9_7F4A_7C15;
        for i in 0..32u64 {
            let t0 = rdtsc();
            acc = acc.wrapping_mul(6364136223846793005).wrapping_add(t0 ^ i);
            let t1 = rdtsc();
            h.update(&t0.to_le_bytes());
            h.update(&(t1.wrapping_sub(t0)).to_le_bytes());
            h.update(&acc.to_le_bytes());
            if let Some(hw) = try_rdrand_u64() {
                h.update(&hw.to_le_bytes());
            }
        }

        self.key = h.finalize();
    }

    fn fill_bytes(&mut self, out: &mut [u8], extra_salt: &[u8]) {
        self.mix_entropy(extra_salt);

        let mut nonce = [0u8; 12];
        nonce[0..8].copy_from_slice(&self.counter.to_le_bytes());
        nonce[8..12].copy_from_slice(&(rdtsc() as u32).to_le_bytes());

        // Block 0 ratchets the DRBG key for forward secrecy
        let mut ratchet = chacha20_block(&self.key, 0, &nonce);
        let mut next_key = [0u8; 32];
        next_key.copy_from_slice(&ratchet[0..32]);
        zero_bytes(&mut ratchet);

        let mut offset = 0usize;
        let mut blk_ctr = 1u32;
        while offset < out.len() {
            let mut ks = chacha20_block(&self.key, blk_ctr, &nonce);
            let take = (out.len() - offset).min(64);
            out[offset..offset + take].copy_from_slice(&ks[..take]);
            zero_bytes(&mut ks);
            offset += take;
            blk_ctr = blk_ctr.wrapping_add(1);
        }

        // Mix hardware RDRAND directly into output if available
        if cpu_has_rdrand() {
            let mut pos = 0usize;
            while pos < out.len() {
                if let Some(hw) = try_rdrand_u64() {
                    let bytes = hw.to_le_bytes();
                    let take = (out.len() - pos).min(8);
                    for i in 0..take {
                        out[pos + i] ^= bytes[i];
                    }
                }
                pos += 8;
            }
        }

        self.key = next_key;
        zero_bytes(&mut next_key);
    }
}

static SHARED_DRBG: SyncCell<Drbg> = SyncCell::new(Drbg::new());

/// Mixes additional entropy into the shared kernel DRBG (used by TTFS).
pub fn mix_entropy(extra_salt: &[u8]) {
    let drbg = unsafe { SHARED_DRBG.get_mut() };
    drbg.mix_entropy(extra_salt);
}

/// Fills `out` using hardware RDRAND if available, falling back to the shared DRBG.
pub fn fill_random(out: &mut [u8], extra_salt: &[u8]) {
    if out.is_empty() {
        return;
    }
    if extra_salt.is_empty() && cpu_has_rdrand() {
        let mut pos = 0usize;
        let mut all_hw = true;
        while pos < out.len() {
            if let Some(hw) = try_rdrand_u64() {
                let bytes = hw.to_le_bytes();
                let take = (out.len() - pos).min(8);
                out[pos..pos + take].copy_from_slice(&bytes[..take]);
                pos += take;
            } else {
                all_hw = false;
                break;
            }
        }
        if all_hw {
            return;
        }
    }
    let drbg = unsafe { SHARED_DRBG.get_mut() };
    drbg.fill_bytes(out, extra_salt);
}

pub fn random_u64() -> u64 {
    let mut b = [0u8; 8];
    fill_random(&mut b, b"");
    u64::from_le_bytes(b)
}

// Static scratch buffer for BLAKE3 4100-byte selftest (spec §8.1 R13)
static SELFTEST_B3_BUF: SyncCell<[u8; 4100]> = SyncCell::new([0u8; 4100]);

// =========================================================================
// C FFI Exports (abi/kernel_rust.h A.4 & A.4b)
// =========================================================================

#[no_mangle]
pub extern "C" fn ttcrypto_sha256(data: *const u8, len: usize, out_digest: *mut u8) {
    if out_digest.is_null() {
        return;
    }
    let out_slice = unsafe { slice::from_raw_parts_mut(out_digest, 32) };
    if data.is_null() && len > 0 {
        out_slice.fill(0);
        return;
    }
    let input = if len == 0 {
        &[][..]
    } else {
        unsafe { slice::from_raw_parts(data, len) }
    };
    let digest = sha256(input);
    out_slice.copy_from_slice(&digest);
}

#[no_mangle]
pub extern "C" fn ttcrypto_blake3(data: *const u8, len: usize, out_digest: *mut u8) {
    if out_digest.is_null() {
        return;
    }
    let out_slice = unsafe { slice::from_raw_parts_mut(out_digest, 32) };
    if data.is_null() && len > 0 {
        out_slice.fill(0);
        return;
    }
    let input = if len == 0 {
        &[][..]
    } else {
        unsafe { slice::from_raw_parts(data, len) }
    };
    let digest = blake3_hash(input);
    out_slice.copy_from_slice(&digest);
}

#[no_mangle]
pub extern "C" fn ttcrypto_chacha20(
    key: *const u8,
    nonce: *const u8,
    counter: u32,
    input: *const u8,
    output: *mut u8,
    len: usize,
) -> i32 {
    if key.is_null() || nonce.is_null() {
        return TTOS_ERR_INVAL;
    }
    if len == 0 {
        return TTOS_OK;
    }
    if input.is_null() || output.is_null() {
        return TTOS_ERR_INVAL;
    }

    // Check 32-bit block counter overflow (spec rev 6 §8.4, §8.7)
    let blocks: u64 = ((len as u64 - 1) / 64) + 1;
    let max_blocks: u64 = (u32::MAX as u64) - (counter as u64) + 1;
    if blocks > max_blocks {
        return TTOS_ERR_INVAL;
    }

    let mut key_arr = [0u8; 32];
    let mut nonce_arr = [0u8; 12];
    unsafe {
        ptr::copy_nonoverlapping(key, key_arr.as_mut_ptr(), 32);
        ptr::copy_nonoverlapping(nonce, nonce_arr.as_mut_ptr(), 12);
    }

    let mut ctr = counter;
    let mut offset = 0usize;
    let mut tmp = [0u8; 64];
    while offset < len {
        let mut ks = chacha20_block(&key_arr, ctr, &nonce_arr);
        let take = (len - offset).min(64);
        unsafe {
            ptr::copy_nonoverlapping(input.add(offset), tmp.as_mut_ptr(), take);
        }
        let mut i = 0;
        while i < take {
            tmp[i] ^= ks[i];
            i += 1;
        }
        unsafe {
            ptr::copy_nonoverlapping(tmp.as_ptr(), output.add(offset), take);
        }
        zero_bytes(&mut ks);
        offset += take;
        if offset < len {
            ctr += 1;
        }
    }

    zero_bytes(&mut tmp);
    zero_bytes(&mut key_arr);
    zero_bytes(&mut nonce_arr);
    TTOS_OK
}

#[no_mangle]
pub extern "C" fn ttcrypto_random(out: *mut u8, len: usize) {
    if out.is_null() || len == 0 {
        return;
    }
    let slice_out = unsafe { slice::from_raw_parts_mut(out, len) };
    fill_random(slice_out, b"");
}

#[no_mangle]
pub extern "C" fn ttcrypto_selftest() -> bool {
    // 1. SHA-256("abc")
    const SHA256_ABC: [u8; 32] = [
        0xba, 0x78, 0x16, 0xbf, 0x8f, 0x01, 0xcf, 0xea,
        0x41, 0x41, 0x40, 0xde, 0x5d, 0xae, 0x22, 0x23,
        0xb0, 0x03, 0x61, 0xa3, 0x96, 0x17, 0x7a, 0x9c,
        0xb4, 0x10, 0xff, 0x61, 0xf2, 0x00, 0x15, 0xad,
    ];
    if !ct_eq(&sha256(b"abc"), &SHA256_ABC) {
        klog::log_str("TTOS_CRYPTO_FAIL alg=sha256");
        return false;
    }

    // 2. BLAKE3("") and BLAKE3("abc")
    const BLAKE3_EMPTY: [u8; 32] = [
        0xaf, 0x13, 0x49, 0xb9, 0xf5, 0xf9, 0xa1, 0xa6,
        0xa0, 0x40, 0x4d, 0xea, 0x36, 0xdc, 0xc9, 0x49,
        0x9b, 0xcb, 0x25, 0xc9, 0xad, 0xc1, 0x12, 0xb7,
        0xcc, 0x9a, 0x93, 0xca, 0xe4, 0x1f, 0x32, 0x62,
    ];
    const BLAKE3_ABC: [u8; 32] = [
        0x64, 0x37, 0xb3, 0xac, 0x38, 0x46, 0x51, 0x33,
        0xff, 0xb6, 0x3b, 0x75, 0x27, 0x3a, 0x8d, 0xb5,
        0x48, 0xc5, 0x58, 0x46, 0x5d, 0x79, 0xdb, 0x03,
        0xfd, 0x35, 0x9c, 0x6c, 0xd5, 0xbd, 0x9d, 0x85,
    ];
    if !ct_eq(&blake3_hash(b""), &BLAKE3_EMPTY) || !ct_eq(&blake3_hash(b"abc"), &BLAKE3_ABC) {
        klog::log_str("TTOS_CRYPTO_FAIL alg=blake3");
        return false;
    }

    // 3. BLAKE3 4100-byte incremental consistency (i mod 251, chunks 1,63,64,1023,1024,1925)
    let buf = unsafe { SELFTEST_B3_BUF.get_mut() };
    let mut i = 0usize;
    while i < 4100 {
        buf[i] = (i % 251) as u8;
        i += 1;
    }
    let oneshot = blake3_hash(buf);
    let mut inc = Blake3::new();
    let chunks: [usize; 6] = [1, 63, 64, 1023, 1024, 1925];
    let mut off = 0usize;
    for &sz in chunks.iter() {
        inc.update(&buf[off..off + sz]);
        off += sz;
    }
    let streamed = inc.finalize();
    if !ct_eq(&oneshot, &streamed) {
        klog::log_str("TTOS_CRYPTO_FAIL alg=blake3");
        return false;
    }

    // 4. ChaCha20 RFC 8439 §2.4.2 vector + counter overflow check
    let mut key = [0u8; 32];
    let mut k = 0usize;
    while k < 32 {
        key[k] = k as u8;
        k += 1;
    }
    let nonce: [u8; 12] = [0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x4a, 0x00, 0x00, 0x00, 0x00];
    let pt = b"Ladies and Gentlemen of the class of '99: If I could offer you only one tip for the future, sunscreen would be it.";
    let mut ct = [0u8; 114];
    let rc = ttcrypto_chacha20(
        key.as_ptr(),
        nonce.as_ptr(),
        1,
        pt.as_ptr(),
        ct.as_mut_ptr(),
        pt.len(),
    );
    const CHACHA_EXP_16: [u8; 16] = [
        0x6e, 0x2e, 0x35, 0x9a, 0x25, 0x68, 0xf9, 0x80,
        0x41, 0xba, 0x07, 0x28, 0xdd, 0x0d, 0x69, 0x81,
    ];
    let ovf_rc = ttcrypto_chacha20(
        key.as_ptr(),
        nonce.as_ptr(),
        u32::MAX,
        pt.as_ptr(),
        ct.as_mut_ptr(),
        65,
    );
    if rc != TTOS_OK || !ct_eq(&ct[..16], &CHACHA_EXP_16) || ovf_rc != TTOS_ERR_INVAL {
        klog::log_str("TTOS_CRYPTO_FAIL alg=chacha20");
        return false;
    }

    klog::log_str("TTOS_CRYPTO_OK sha256=ok blake3=ok chacha20=ok");
    true
}

/// Zero-trace wipe of the shared DRBG state and selftest scratch buffer (spec rev 7 §8.11).
pub fn wipe() {
    let drbg = unsafe { SHARED_DRBG.get_mut() };
    zero_bytes(&mut drbg.key);
    unsafe {
        core::ptr::write_volatile(&mut drbg.counter, 0);
    }
    let buf = unsafe { SELFTEST_B3_BUF.get_mut() };
    zero_bytes(buf);
}
