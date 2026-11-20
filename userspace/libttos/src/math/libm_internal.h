/*
 * TTOS 1.0 - libm internal helpers (IEEE-754 double/float & double-double)
 *
 * Freestanding C11, SSE2 baseline, no long double, no ttos.h dependency.
 */
#ifndef _TTOS_LIBM_INTERNAL_H
#define _TTOS_LIBM_INTERNAL_H

#include <stdint.h>
#include <stddef.h>
#include <limits.h>
#include "math.h"

/* IEEE-754 bit-level reinterpretation via union (C11 compliant) */
static inline uint64_t ttos_d2u(double x) {
    union { double d; uint64_t u; } v;
    v.d = x;
    return v.u;
}

static inline double ttos_u2d(uint64_t u) {
    union { double d; uint64_t u; } v;
    v.u = u;
    return v.d;
}

static inline uint32_t ttos_f2u(float x) {
    union { float f; uint32_t u; } v;
    v.f = x;
    return v.u;
}

static inline float ttos_u2f(uint32_t u) {
    union { float f; uint32_t u; } v;
    v.u = u;
    return v.f;
}

/* Double-double representation: exact value = hi + lo with |lo| <= 0.5*ulp(hi) */
typedef struct {
    double hi;
    double lo;
} ttos_dd_t;

/* Knuth TwoSum: exact a + b = s + e (no magnitude requirement) */
static inline ttos_dd_t dd_two_sum(double a, double b) {
    double s = a + b;
    double bb = s - a;
    double e = (a - (s - bb)) + (b - bb);
    ttos_dd_t r = { s, e };
    return r;
}

/* Dekker QuickTwoSum: exact a + b = s + e assuming |a| >= |b| */
static inline ttos_dd_t dd_quick_two_sum(double a, double b) {
    double s = a + b;
    double e = b - (s - a);
    ttos_dd_t r = { s, e };
    return r;
}

/* Veltkamp split (2^27 + 1) and Dekker TwoProd: exact a * b = p + e for |a|,|b| < 2^995 */
static inline ttos_dd_t dd_two_prod(double a, double b) {
    double p = a * b;
    double ca = 134217729.0 * a;
    double ahi = ca - (ca - a);
    double alo = a - ahi;
    double cb = 134217729.0 * b;
    double bhi = cb - (cb - b);
    double blo = b - bhi;
    double e = ((ahi * bhi - p) + ahi * blo + alo * bhi) + alo * blo;
    ttos_dd_t r = { p, e };
    return r;
}

static inline ttos_dd_t dd_add(ttos_dd_t a, ttos_dd_t b) {
    ttos_dd_t s = dd_two_sum(a.hi, b.hi);
    ttos_dd_t t = dd_two_sum(a.lo, b.lo);
    s.lo += t.hi;
    s = dd_quick_two_sum(s.hi, s.lo);
    s.lo += t.lo;
    return dd_quick_two_sum(s.hi, s.lo);
}

static inline ttos_dd_t dd_sub(ttos_dd_t a, ttos_dd_t b) {
    ttos_dd_t nb = { -b.hi, -b.lo };
    return dd_add(a, nb);
}

static inline ttos_dd_t dd_add_d(ttos_dd_t a, double b) {
    ttos_dd_t s = dd_two_sum(a.hi, b);
    s.lo += a.lo;
    return dd_quick_two_sum(s.hi, s.lo);
}

static inline ttos_dd_t dd_mul(ttos_dd_t a, ttos_dd_t b) {
    ttos_dd_t p = dd_two_prod(a.hi, b.hi);
    p.lo += a.hi * b.lo + a.lo * b.hi;
    return dd_quick_two_sum(p.hi, p.lo);
}

static inline ttos_dd_t dd_mul_d(ttos_dd_t a, double b) {
    ttos_dd_t p = dd_two_prod(a.hi, b);
    p.lo += a.lo * b;
    return dd_quick_two_sum(p.hi, p.lo);
}

static inline ttos_dd_t dd_div(ttos_dd_t a, ttos_dd_t b) {
    double q1 = a.hi / b.hi;
    ttos_dd_t r = dd_sub(a, dd_mul_d(b, q1));
    double q2 = r.hi / b.hi;
    r = dd_sub(r, dd_mul_d(b, q2));
    double q3 = r.hi / b.hi;
    ttos_dd_t q = dd_quick_two_sum(q1, q2);
    return dd_add_d(q, q3);
}

static inline ttos_dd_t dd_make(double hi, double lo) {
    ttos_dd_t r = { hi, lo };
    return r;
}

/* Internal libm cross-file functions */
int       __ttos_rem_pio2(double x, double y[2]);
double    __ttos_sin_kernel(double x, double y);
double    __ttos_cos_kernel(double x, double y);
ttos_dd_t __ttos_sin_dd(double x, double y);
ttos_dd_t __ttos_cos_dd(double x, double y);
ttos_dd_t __ttos_log_dd(double x);
double    __ttos_exp_dd(ttos_dd_t x);
ttos_dd_t __ttos_lgamma_dd(double x, int *signgamp);

#endif /* _TTOS_LIBM_INTERNAL_H */
