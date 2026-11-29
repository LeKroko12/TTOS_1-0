/* TTOS 1.0 - libttos compiler runtime: 128-bit integer division helpers
 *
 * clang lowers division and remainder on (unsigned) __int128 to calls into
 * compiler-rt. Ring-3 programs are linked with -nostdlib, so libttos provides
 * these builtins itself (needed e.g. by QuickJS BigInt with JS_LIMB_BITS 64).
 *
 * Semantics match compiler-rt: truncating division, remainder takes the sign
 * of the dividend, division by zero traps (#UD via __builtin_trap, which the
 * kernel reports as a process fault).
 *
 * IMPORTANT: this file must never use '/' or '%' on 128-bit operands, or the
 * helpers would call themselves. Shifts, compares, add/sub are inlined by
 * clang on x86-64; 64-bit division uses the native DIV instruction.
 */

#include <stdint.h>

typedef unsigned __int128 tt_u128;
typedef __int128 tt_i128;

tt_u128 __udivmodti4(tt_u128 n, tt_u128 d, tt_u128 *rem);
tt_u128 __udivti3(tt_u128 n, tt_u128 d);
tt_u128 __umodti3(tt_u128 n, tt_u128 d);
tt_i128 __divti3(tt_i128 a, tt_i128 b);
tt_i128 __modti3(tt_i128 a, tt_i128 b);
tt_i128 __divmodti4(tt_i128 a, tt_i128 b, tt_i128 *rem);

/* (hi:lo) / d with hi < d, so the quotient fits in 64 bits. */
static inline uint64_t div128by64(uint64_t hi, uint64_t lo, uint64_t d, uint64_t *r)
{
    uint64_t q, rr;
    __asm__("divq %4" : "=a"(q), "=d"(rr) : "a"(lo), "d"(hi), "rm"(d) : "cc");
    *r = rr;
    return q;
}

tt_u128 __udivmodti4(tt_u128 n, tt_u128 d, tt_u128 *rem)
{
    uint64_t nh = (uint64_t)(n >> 64);
    uint64_t nl = (uint64_t)n;
    uint64_t dh = (uint64_t)(d >> 64);
    uint64_t dl = (uint64_t)d;

    if (d == 0)
        __builtin_trap();

    if (dh == 0) {
        uint64_t r;
        if (nh < dl) {
            uint64_t q = div128by64(nh, nl, dl, &r);
            if (rem)
                *rem = r;
            return q;
        }
        /* Two steps: high word first, then (rh:nl) / dl with rh < dl. */
        uint64_t qh = nh / dl;
        uint64_t rh = nh % dl;
        uint64_t ql = div128by64(rh, nl, dl, &r);
        if (rem)
            *rem = r;
        return ((tt_u128)qh << 64) | ql;
    }

    if (d > n) {
        if (rem)
            *rem = n;
        return 0;
    }

    /* dh != 0 and d <= n, hence nh >= dh > 0 and the quotient fits in 64 bits.
     * Align the divisor's top bit with the dividend's, then shift-subtract. */
    int shift = __builtin_clzll(dh) - __builtin_clzll(nh);
    d <<= shift;
    uint64_t q = 0;
    for (int i = 0; i <= shift; i++) {
        q <<= 1;
        if (n >= d) {
            n -= d;
            q |= 1;
        }
        d >>= 1;
    }
    if (rem)
        *rem = n;
    return q;
}

tt_u128 __udivti3(tt_u128 n, tt_u128 d)
{
    return __udivmodti4(n, d, 0);
}

tt_u128 __umodti3(tt_u128 n, tt_u128 d)
{
    tt_u128 r;
    __udivmodti4(n, d, &r);
    return r;
}

static inline tt_u128 abs_u128(tt_i128 v)
{
    /* Negate in unsigned arithmetic so INT128_MIN is well defined. */
    return v < 0 ? (tt_u128)0 - (tt_u128)v : (tt_u128)v;
}

tt_i128 __divmodti4(tt_i128 a, tt_i128 b, tt_i128 *rem)
{
    tt_u128 ur;
    tt_u128 uq = __udivmodti4(abs_u128(a), abs_u128(b), &ur);
    if ((a < 0) != (b < 0))
        uq = (tt_u128)0 - uq;
    if (a < 0)
        ur = (tt_u128)0 - ur;
    if (rem)
        *rem = (tt_i128)ur;
    return (tt_i128)uq;
}

tt_i128 __divti3(tt_i128 a, tt_i128 b)
{
    return __divmodti4(a, b, 0);
}

tt_i128 __modti3(tt_i128 a, tt_i128 b)
{
    tt_i128 r;
    __divmodti4(a, b, &r);
    return r;
}
