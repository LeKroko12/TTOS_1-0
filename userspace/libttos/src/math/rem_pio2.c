/*
 * TTOS 1.0 - libm exact range reduction modulo pi/2 (spec 10.6)
 *
 * Cody-Waite 3-part reduction for |x| < 2^20 and Payne-Hanek exact
 * multi-precision reduction for large |x| up to DBL_MAX.
 */
#include "libm_internal.h"

static const double INV_PIO2 = 0x1.45f306dc9c883p-1;  /* 2/pi */
static const double PIO2_1   = 0x1.921fb54400000p+0;  /* top 33 bits of pi/2 */
static const double PIO2_2   = 0x1.0b4611a600000p-34; /* next 33 bits */
static const double PIO2_3   = 0x1.3198a2e037073p-69; /* remaining bits */
static const double PIO2_HI  = 0x1.921fb54442d18p+0;
static const double PIO2_LO  = 0x1.1a62633145c07p-54;

/* 2/pi in base 2^32 (44 words = 1408 bits, exact for all IEEE-754 doubles) */
static const uint32_t TWO_OVER_PI[44] = {
    0xa2f9836eU, 0x4e441529U, 0xfc2757d1U, 0xf534ddc0U, 0xdb629599U, 0x3c439041U,
    0xfe5163abU, 0xdebbc561U, 0xb7246e3aU, 0x424dd2e0U, 0x06492eeaU, 0x09d1921cU,
    0xfe1deb1cU, 0xb129a73eU, 0xe88235f5U, 0x2ebb4484U, 0xe99c7026U, 0xb45f7e41U,
    0x3991d639U, 0x835339f4U, 0x9c845f8bU, 0xbdf9283bU, 0x1ff897ffU, 0xde05980fU,
    0xef2f118bU, 0x5a0a6d1fU, 0x6d367ecfU, 0x27cb09b7U, 0x4f463f66U, 0x9e5fea2dU,
    0x7527bac7U, 0xebe5f17bU, 0x3d0739f7U, 0x8a5292eaU, 0x6bfb5fb1U, 0x1f8d5d08U,
    0x56033046U, 0xfc7b6babU, 0xf0cfbc20U, 0x9af4361dU, 0xa9e39161U, 0x5ee61b08U,
    0x6599855fU, 0x14a06840U,
};

/*
 * Payne-Hanek reduction for large finite |x| >= 2^20.
 * Computes n = round(x * 2/pi) mod 4 and y[0] + y[1] = x - n * pi/2 in [-pi/4, pi/4].
 */
static int rem_pio2_large(double x, double y[2]) {
    uint64_t ux = ttos_d2u(x);
    int neg = (int)(ux >> 63);
    int e = (int)((ux >> 52) & 0x7ffU) - 1023 - 52; /* |x| = m * 2^e, m in [2^52, 2^53) */
    uint64_t m = (ux & UINT64_C(0x000fffffffffffff)) | UINT64_C(0x0010000000000000);

    /*
     * We want the fractional part and bottom 2 integer bits of m * 2^e * (2/pi).
     * Bit j (0-indexed from binary point) of 2/pi has weight 2^(-(j+1)).
     * Multiplying by 2^e shifts bit j to weight 2^(e - j - 1).
     * Since m < 2^53, words with index w whose top bit 32*w satisfies
     * e - 32*w - 1 >= 2 (i.e., 32*(w+1) <= e - 2) only contribute multiples of 4.
     * Start at word idx0 = (e > 2) ? (e - 2) / 32 : 0.
     * We accumulate 7 words of 2/pi (224 bits), plenty for 53-bit m + 110-bit result + cancellation.
     */
    int idx0 = (e > 2) ? (e - 2) / 32 : 0;
    uint32_t m_lo = (uint32_t)(m & 0xffffffffU);
    uint32_t m_hi = (uint32_t)(m >> 32); /* 21 bits (< 2^21) */

    /* Accumulate product in 8 base-2^32 limbs (acc[0] is most significant) */
    uint32_t acc[9];
    for (int i = 0; i < 9; ++i) {
        acc[i] = 0;
    }

    /*
     * Word TWO_OVER_PI[idx0 + k] has value w_k * 2^(-32*(idx0 + k + 1)).
     * Product m * w_k = (m_hi * 2^32 + m_lo) * w_k.
     * Place contribution of w_k into limbs acc[k..k+2] (with acc[0] having weight
     * 2^(e + 32 - 32*(idx0 + 1)) = 2^(e - 32*idx0), and acc[k] having weight 2^(e - 32*(idx0 + k))).
     */
    for (int k = 6; k >= 0; --k) {
        int wi = idx0 + k;
        uint32_t w = (wi >= 0 && wi < 44) ? TWO_OVER_PI[wi] : 0U;
        uint64_t p_lo = (uint64_t)m_lo * (uint64_t)w;
        uint64_t p_hi = (uint64_t)m_hi * (uint64_t)w;

        /* p_lo contributes to acc[k+2] (low 32) and acc[k+1] (high 32) */
        /* p_hi contributes to acc[k+1] (low 32) and acc[k]   (high 32) */
        uint64_t sum = (uint64_t)acc[k + 2] + (p_lo & 0xffffffffU);
        acc[k + 2] = (uint32_t)sum;
        uint64_t carry = sum >> 32;

        sum = (uint64_t)acc[k + 1] + (p_lo >> 32) + (p_hi & 0xffffffffU) + carry;
        acc[k + 1] = (uint32_t)sum;
        carry = sum >> 32;

        sum = (uint64_t)acc[k] + (p_hi >> 32) + carry;
        acc[k] = (uint32_t)sum;
        carry = sum >> 32;

        int j = k - 1;
        while (carry != 0 && j >= 0) {
            uint64_t s2 = (uint64_t)acc[j] + carry;
            acc[j] = (uint32_t)s2;
            carry = s2 >> 32;
            --j;
        }
    }

    /*
     * Bit position of the binary point (weight 2^0):
     * acc[0] bit 0 has weight 2^(e - 32*idx0).
     * More generally, bit b of acc[w] (b=31 MSB, b=0 LSB) has weight
     * 2^(e - 32*idx0 - 32*w + b).
     * Wait: let's check weight of p_lo LSB (bit 0 of acc[k+2]):
     * w_k has weight 2^(-32*(idx0 + k + 1)), multiplied by 2^e gives 2^(e - 32*idx0 - 32*k - 32).
     * So bit 0 of acc[k+2] has weight 2^(e - 32*idx0 - 32*(k+1)).
     * Hence bit 0 of acc[w] has weight 2^(e - 32*idx0 - 32*(w-1)) = 2^(e - 32*idx0 + 32 - 32*w).
     * Let shift = e - 32*idx0 (note: shift >= 0 for e >= 0; if e < 0, idx0 = 0, shift = e).
     * Actually |x| >= 2^20 => e = exp - 52 >= 20 - 52 = -32.
     * Let top_bit_weight = shift + 63 (bit 31 of acc[0] has weight 2^(shift + 63)).
     * We want the 2 integer bits at weights 2^1, 2^0, and 128 fractional bits starting at 2^-1.
     */
    int shift = e - 32 * idx0;
    /* Bit index from MSB of acc[0] (bit 0 = MSB of acc[0], weight 2^(shift + 63)) */
    int bp = shift + 64; /* First fractional bit (weight 2^-1) is at bit offset bp */

    /* Helper lambda via inline extraction: extract 32 bits starting at bit offset off */
    uint32_t q_bits = 0;
    {
        /* Extract 2 integer bits at offsets bp-2 and bp-1 */
        for (int b = 0; b < 2; ++b) {
            int pos = bp - 2 + b;
            uint32_t bit = 0;
            if (pos >= 0 && pos < 9 * 32) {
                bit = (acc[pos / 32] >> (31 - (pos % 32))) & 1U;
            }
            q_bits = (q_bits << 1) | bit;
        }
    }

    /* Extract 128 fractional bits starting at offset bp into f0, f1, f2, f3 (MSB first) */
    uint32_t f[4];
    for (int i = 0; i < 4; ++i) {
        int pos = bp + i * 32;
        int widx = pos / 32;
        int boff = pos % 32;
        uint32_t hi = (widx >= 0 && widx < 9) ? acc[widx] : 0U;
        uint32_t lo = (widx + 1 >= 0 && widx + 1 < 9) ? acc[widx + 1] : 0U;
        if (boff == 0) {
            f[i] = hi;
        } else {
            f[i] = (hi << boff) | (lo >> (32 - boff));
        }
    }

    /* Round to nearest integer: if frac >= 0.5 (MSB of f[0] is 1), increment q and take frac - 1 */
    int q = (int)q_bits;
    int frac_neg = 0;
    if (f[0] & 0x80000000U) {
        q = (q + 1) & 3;
        frac_neg = 1;
        /* Two's complement negate 128-bit fraction: 1.0 - frac = ~f + 1 */
        uint64_t carry = 1;
        for (int i = 3; i >= 0; --i) {
            uint64_t v = (uint64_t)(~f[i]) + carry;
            f[i] = (uint32_t)v;
            carry = v >> 32;
        }
    }

    /* Convert 128-bit positive fraction f[0..3] (weight 2^-32, 2^-64, 2^-96, 2^-128) to double-double */
    ttos_dd_t fd = dd_make(0.0, 0.0);
    fd = dd_add_d(fd, (double)f[0] * 0x1p-32);
    fd = dd_add_d(fd, (double)f[1] * 0x1p-64);
    fd = dd_add_d(fd, (double)f[2] * 0x1p-96);
    fd = dd_add_d(fd, (double)f[3] * 0x1p-128);

    if (frac_neg) {
        fd.hi = -fd.hi;
        fd.lo = -fd.lo;
    }

    /* Multiply by pi/2 in double-double */
    ttos_dd_t r = dd_mul(fd, dd_make(PIO2_HI, PIO2_LO));

    if (neg) {
        r.hi = -r.hi;
        r.lo = -r.lo;
        q = (-q) & 3;
    }
    y[0] = r.hi;
    y[1] = r.lo;
    return q;
}

int __ttos_rem_pio2(double x, double y[2]) {
    double ax = fabs(x);
    if (ax <= 0x1.921fb54442d18p-1) {
        /* |x| <= pi/4: no reduction needed */
        y[0] = x;
        y[1] = 0.0;
        return 0;
    }

    if (ax < 0x1p20) {
        /* 3-part Cody-Waite reduction */
        double fn = round(x * INV_PIO2);
        int64_t n = (int64_t)fn;
        /* Exact because fn has <= 20 bits and PIO2_1/PIO2_2 have <= 33 bits */
        double r1 = x - fn * PIO2_1;
        double w2 = fn * PIO2_2;
        ttos_dd_t r = dd_two_sum(r1, -w2);
        double w3 = fn * PIO2_3;
        r = dd_add_d(r, -w3);
        y[0] = r.hi;
        y[1] = r.lo;
        return (int)(n & 3);
    }

    return rem_pio2_large(x, y);
}
