/*
 * TTOS 1.0 - libm exact single-rounded fused multiply-add (spec rev 5 section 10.6)
 *
 * Implements: fma(double x, double y, double z)
 * Pure C11 + SSE2 baseline, no long double, no hardware FMA/AVX, no libgcc helpers.
 * Uses exact 128-bit integer significand arithmetic + sticky bit and honors the
 * active MXCSR rounding mode.
 */
#include "libm_internal.h"

/* Exact 64x64 -> 128-bit unsigned multiplication using 32-bit limbs */
static void mul64x64(uint64_t a, uint64_t b, uint64_t *hi, uint64_t *lo) {
    uint64_t a0 = a & UINT64_C(0xffffffff);
    uint64_t a1 = a >> 32;
    uint64_t b0 = b & UINT64_C(0xffffffff);
    uint64_t b1 = b >> 32;

    uint64_t p00 = a0 * b0;
    uint64_t p01 = a0 * b1;
    uint64_t p10 = a1 * b0;
    uint64_t p11 = a1 * b1;

    uint64_t mid = (p00 >> 32) + (p01 & UINT64_C(0xffffffff)) + (p10 & UINT64_C(0xffffffff));
    *lo = (p00 & UINT64_C(0xffffffff)) | (mid << 32);
    *hi = p11 + (p01 >> 32) + (p10 >> 32) + (mid >> 32);
}

/* Unpack finite non-zero double into (sign, unbiased_exp, 53-bit significand with bit 52 set) */
static void unpack_nonzero(uint64_t u, int *sign, int *exp, uint64_t *sig) {
    *sign = (int)(u >> 63);
    int e = (int)((u >> 52) & 0x7ffU);
    uint64_t m = u & UINT64_C(0x000fffffffffffff);
    if (e == 0) {
        int ex = -1022;
        while ((m & UINT64_C(0x0010000000000000)) == 0) {
            m <<= 1;
            ex--;
        }
        *exp = ex;
        *sig = m;
    } else {
        *exp = e - 1023;
        *sig = m | UINT64_C(0x0010000000000000);
    }
}

/* Right-shift 128-bit (hi, lo) by d bits, returning 1 if any 1-bit was shifted out */
static int shr128_sticky(uint64_t *hi, uint64_t *lo, int d) {
    if (d <= 0) {
        return 0;
    }
    if (d < 64) {
        uint64_t mask = (UINT64_C(1) << d) - 1U;
        int stk = ((*lo & mask) != 0) ? 1 : 0;
        *lo = (*lo >> d) | (*hi << (64 - d));
        *hi >>= d;
        return stk;
    }
    if (d < 128) {
        int s = d - 64;
        uint64_t mask = (s > 0) ? ((UINT64_C(1) << s) - 1U) : UINT64_C(0);
        int stk = (*lo != 0 || (*hi & mask) != 0) ? 1 : 0;
        *lo = *hi >> s;
        *hi = 0;
        return stk;
    }
    int stk = (*hi != 0 || *lo != 0) ? 1 : 0;
    *hi = 0;
    *lo = 0;
    return stk;
}

static uint32_t get_mxcsr_rc(void) {
    uint32_t mxcsr = 0;
    __asm__ volatile ("stmxcsr %0" : "=m"(mxcsr));
    return (mxcsr >> 13) & 3U; /* 0=RN, 1=RD, 2=RU, 3=RZ */
}

double fma(double x, double y, double z) {
    uint64_t ux = ttos_d2u(x);
    uint64_t uy = ttos_d2u(y);
    uint64_t uz = ttos_d2u(z);

    int ex_raw = (int)((ux >> 52) & 0x7ffU);
    int ey_raw = (int)((uy >> 52) & 0x7ffU);
    int ez_raw = (int)((uz >> 52) & 0x7ffU);

    /* Special values: NaN and Inf */
    if (ex_raw == 0x7ff || ey_raw == 0x7ff || ez_raw == 0x7ff) {
        if (isnan(x) || isnan(y) || isnan(z)) {
            return (x * y) + z;
        }
        if (ex_raw == 0x7ff || ey_raw == 0x7ff) {
            if ((ux << 1) == 0 || (uy << 1) == 0) {
                return (x * y) + z; /* 0 * inf -> NaN */
            }
            uint64_t psign = (ux ^ uy) & UINT64_C(0x8000000000000000);
            if (ez_raw == 0x7ff && ((uz & UINT64_C(0x8000000000000000)) != psign)) {
                return (x * y) + z; /* inf - inf -> NaN */
            }
            return ttos_u2d(psign | UINT64_C(0x7ff0000000000000));
        }
        /* x and y finite, z is Inf */
        return z;
    }

    /* Zero cases */
    if ((ux << 1) == 0 || (uy << 1) == 0) {
        if ((uz << 1) == 0) {
            uint64_t psign = (ux ^ uy) & UINT64_C(0x8000000000000000);
            return ttos_u2d(psign) + z;
        }
        return z;
    }
    if ((uz << 1) == 0) {
        return x * y;
    }

    /* Unpack all three finite non-zero inputs */
    int sx = 0, sy = 0, sz = 0;
    int ex = 0, ey = 0, ez = 0;
    uint64_t mx = 0, my = 0, mz = 0;
    unpack_nonzero(ux, &sx, &ex, &mx);
    unpack_nonzero(uy, &sy, &ey, &my);
    unpack_nonzero(uz, &sz, &ez, &mz);

    int sp = sx ^ sy;
    int ep = ex + ey;

    /* Exact 106-bit product normalized to bit 127 (bit 63 of p_hi) */
    uint64_t p_hi = 0, p_lo = 0;
    mul64x64(mx, my, &p_hi, &p_lo);
    if (p_hi & (UINT64_C(1) << 41)) {
        ep += 1;
        p_hi = (p_hi << 22) | (p_lo >> 42);
        p_lo <<= 22;
    } else {
        p_hi = (p_hi << 23) | (p_lo >> 41);
        p_lo <<= 23;
    }

    /* Z normalized to bit 127 (bit 63 of z_hi) */
    uint64_t z_hi = mz << 11;
    uint64_t z_lo = 0;

    /* Order operands so A >= B in magnitude */
    int sa, er;
    uint64_t a_hi, a_lo, b_hi, b_lo;
    int d;
    if (ep > ez || (ep == ez && (p_hi > z_hi || (p_hi == z_hi && p_lo >= z_lo)))) {
        sa = sp;
        er = ep;
        a_hi = p_hi; a_lo = p_lo;
        b_hi = z_hi; b_lo = z_lo;
        d = ep - ez;
    } else {
        sa = sz;
        er = ez;
        a_hi = z_hi; a_lo = z_lo;
        b_hi = p_hi; b_lo = p_lo;
        d = ez - ep;
    }

    int sticky = shr128_sticky(&b_hi, &b_lo, d);
    uint32_t rc = get_mxcsr_rc();

    uint64_t r_hi = 0, r_lo = 0;
    if (sp == sz) {
        /* Same sign: exact addition */
        r_lo = a_lo + b_lo;
        uint64_t c1 = (r_lo < a_lo) ? 1U : 0U;
        uint64_t t_hi = a_hi + b_hi;
        uint64_t c2 = (t_hi < a_hi) ? 1U : 0U;
        r_hi = t_hi + c1;
        uint64_t c3 = (r_hi < t_hi) ? 1U : 0U;
        if (c2 | c3) {
            sticky |= (int)(r_lo & 1U);
            r_lo = (r_lo >> 1) | (r_hi << 63);
            r_hi = (r_hi >> 1) | UINT64_C(0x8000000000000000);
            er++;
        }
    } else {
        /* Opposite sign: exact subtraction A - (B + sticky*eps) */
        if (a_hi == b_hi && a_lo == b_lo && sticky == 0) {
            /* Exact cancellation to zero: -0.0 only in FE_DOWNWARD (rc == 1) */
            return (rc == 1U) ? -0.0 : 0.0;
        }
        uint64_t borrow = (uint64_t)(sticky != 0 ? 1U : 0U);
        uint64_t t_lo = a_lo - b_lo;
        uint64_t b1 = (a_lo < b_lo) ? 1U : 0U;
        r_lo = t_lo - borrow;
        uint64_t b2 = (t_lo < borrow) ? 1U : 0U;
        r_hi = a_hi - b_hi - (b1 + b2);

        /* Re-normalize so bit 63 of r_hi is set */
        if (r_hi == 0) {
            r_hi = r_lo;
            r_lo = 0;
            er -= 64;
        }
        while ((r_hi & UINT64_C(0x8000000000000000)) == 0) {
            r_hi = (r_hi << 1) | (r_lo >> 63);
            r_lo <<= 1;
            er--;
        }
    }

    /* Extract 53-bit significand, round bit, and sticky bit (handling subnormals) */
    uint64_t sig = 0;
    int round_bit = 0;
    int stk = 0;
    int is_subnormal = 0;

    if (er >= -1022) {
        sig = r_hi >> 11;
        round_bit = (int)((r_hi >> 10) & 1U);
        stk = ((r_hi & UINT64_C(0x3ff)) != 0 || r_lo != 0 || sticky != 0) ? 1 : 0;
    } else {
        is_subnormal = 1;
        int shift = -1022 - er; /* >= 1 */
        if (shift <= 52) {
            int s = 11 + shift; /* 12..63 */
            sig = r_hi >> s;
            round_bit = (int)((r_hi >> (s - 1)) & 1U);
            uint64_t mask = (UINT64_C(1) << (s - 1)) - 1U;
            stk = ((r_hi & mask) != 0 || r_lo != 0 || sticky != 0) ? 1 : 0;
        } else if (shift == 53) {
            sig = 0;
            round_bit = (int)((r_hi >> 63) & 1U);
            stk = ((r_hi & UINT64_C(0x7fffffffffffffff)) != 0 || r_lo != 0 || sticky != 0) ? 1 : 0;
        } else {
            sig = 0;
            round_bit = 0;
            stk = 1;
        }
    }

    /* Single IEEE-754 rounding step according to MXCSR RC */
    int inc = 0;
    if (rc == 0U) {
        /* FE_TONEAREST (ties to even) */
        inc = (round_bit && (stk || (sig & 1U))) ? 1 : 0;
    } else if (rc == 1U) {
        /* FE_DOWNWARD */
        inc = (sa && (round_bit || stk)) ? 1 : 0;
    } else if (rc == 2U) {
        /* FE_UPWARD */
        inc = (!sa && (round_bit || stk)) ? 1 : 0;
    } else {
        /* FE_TOWARDZERO */
        inc = 0;
    }

    sig += (uint64_t)inc;
    uint64_t sign_bit = (uint64_t)sa << 63;

    if (is_subnormal) {
        /* Note: if sig == 2^52, bit 52 cleanly becomes biased exponent 1 (2^-1022) */
        return ttos_u2d(sign_bit | sig);
    }

    if (sig == (UINT64_C(1) << 53)) {
        sig >>= 1;
        er++;
    }
    if (er > 1023) {
        if (rc == 0U || (rc == 1U && sa) || (rc == 2U && !sa)) {
            return ttos_u2d(sign_bit | UINT64_C(0x7ff0000000000000));
        }
        return ttos_u2d(sign_bit | UINT64_C(0x7fefffffffffffff));
    }

    return ttos_u2d(sign_bit | ((uint64_t)(er + 1023) << 52) | (sig & UINT64_C(0x000fffffffffffff)));
}
