/*
 * TTOS 1.0 - libm logarithmic functions (spec 10.6)
 *
 * Implements: log, log2, log10, log1p, and internal __ttos_log_dd.
 */
#include "libm_internal.h"

static const double LN2_HI      =  0x1.62e42fefa39efp-1;
static const double LN2_LO      =  0x1.abc9e3b39803fp-56;
static const double INV_LN2_HI  =  0x1.71547652b82fep+0;
static const double INV_LN2_LO  =  0x1.777d0ffda0d24p-56;
static const double INV_LN10_HI =  0x1.bcb7b1526e50ep-2;
static const double INV_LN10_LO =  0x1.95355baaafad3p-57;
static const double LOG10_2_HI  =  0x1.34413509f79ffp-2;
static const double LOG10_2_LO  = -0x1.9dc1da994fd21p-59;

/*
 * Series coefficients for log((1+s)/(1-s)) = 2*s * (1 + s^2/3 + s^4/5 + ...)
 * For |s| <= (sqrt(2)-1)/(sqrt(2)+1) (~0.171573), s^2 <= 0.029437,
 * so 11 odd terms reach < 2^-110 (full double-double precision!).
 */
static const double L1  = 2.0 / 3.0;
static const double L2  = 2.0 / 5.0;
static const double L3  = 2.0 / 7.0;
static const double L4  = 2.0 / 9.0;
static const double L5  = 2.0 / 11.0;
static const double L6  = 2.0 / 13.0;
static const double L7  = 2.0 / 15.0;
static const double L8  = 2.0 / 17.0;
static const double L9  = 2.0 / 19.0;
static const double L10 = 2.0 / 21.0;

/* Decompose positive finite x into x = 2^k * f with sqrt(2)/2 <= f < sqrt(2) */
static double log_reduce(double x, int *k_out) {
    int k = 0;
    double f = frexp(x, &k); /* f in [0.5, 1.0) */
    if (f < 0.70710678118654752440) {
        f *= 2.0;
        --k;
    }
    *k_out = k;
    return f;
}

/* Compute log(f) to ~100 bits for f in [sqrt(2)/2, sqrt(2)] */
static ttos_dd_t log_reduced_dd(double f) {
    double u = f - 1.0; /* Exact by Sterbenz */
    if (u == 0.0) {
        return dd_make(0.0, 0.0);
    }
    /* s = u / (f + 1.0) in double-double */
    ttos_dd_t num = dd_make(u, 0.0);
    ttos_dd_t den = dd_two_sum(2.0, u);
    ttos_dd_t s = dd_div(num, den);
    ttos_dd_t z = dd_mul(s, s);

    /* Evaluate 2*s + (2/3)*s*z + (2/5)*s*z^2 + (2/7)*s*z^3 + ... in dd for leading terms */
    double zd = z.hi;
    double tail = L4 + zd * (L5 + zd * (L6 + zd * (L7 + zd * (L8 + zd * (L9 + zd * L10)))));

    /* L3 = 2/7 in double-double */
    ttos_dd_t poly = dd_add(dd_div(dd_make(2.0, 0.0), dd_make(7.0, 0.0)), dd_mul_d(z, tail));
    poly = dd_add(dd_div(dd_make(2.0, 0.0), dd_make(5.0, 0.0)), dd_mul(z, poly));
    poly = dd_add(dd_div(dd_make(2.0, 0.0), dd_make(3.0, 0.0)), dd_mul(z, poly));
    poly = dd_add_d(dd_mul(z, poly), 2.0);
    return dd_mul(s, poly);
}

/* Internal: compute log(x) to ~100 bits for positive finite x */
ttos_dd_t __ttos_log_dd(double x) {
    int k = 0;
    double f = log_reduce(x, &k);
    ttos_dd_t lf = log_reduced_dd(f);
    if (k == 0) {
        return lf;
    }
    ttos_dd_t kln2 = dd_mul_d(dd_make(LN2_HI, LN2_LO), (double)k);
    return dd_add(kln2, lf);
}

double log(double x) {
    if (isnan(x)) {
        return x;
    }
    if (x == 0.0) {
        return -INFINITY;
    }
    if (x < 0.0) {
        return NAN;
    }
    if (isinf(x)) {
        return INFINITY;
    }
    if (x == 1.0) {
        return 0.0;
    }

    int k = 0;
    double f = log_reduce(x, &k);
    double u = f - 1.0;
    double s = u / (2.0 + u);
    double z = s * s;
    double R = z * (L1 + z * (L2 + z * (L3 + z * (L4 + z * (L5 + z * (L6 + z * (L7 + z * (L8 + z * (L9 + z * L10)))))))));
    double hfsq = 0.5 * u * u;
    /* log(f) = u - hfsq + s * (hfsq + R) */
    double lo_part = s * (hfsq + R);
    if (k == 0) {
        return u - (hfsq - lo_part);
    }
    ttos_dd_t lf = dd_add_d(dd_two_sum(u, -hfsq), lo_part);
    ttos_dd_t kln2 = dd_mul_d(dd_make(LN2_HI, LN2_LO), (double)k);
    ttos_dd_t res = dd_add(kln2, lf);
    return res.hi + res.lo;
}

double log2(double x) {
    if (isnan(x)) {
        return x;
    }
    if (x == 0.0) {
        return -INFINITY;
    }
    if (x < 0.0) {
        return NAN;
    }
    if (isinf(x)) {
        return INFINITY;
    }
    if (x == 1.0) {
        return 0.0;
    }

    int k = 0;
    double f = log_reduce(x, &k);
    if (f == 1.0) {
        return (double)k;
    }
    ttos_dd_t lf = log_reduced_dd(f);
    ttos_dd_t l2f = dd_mul(lf, dd_make(INV_LN2_HI, INV_LN2_LO));
    ttos_dd_t res = dd_add_d(l2f, (double)k);
    return res.hi + res.lo;
}

double log10(double x) {
    if (isnan(x)) {
        return x;
    }
    if (x == 0.0) {
        return -INFINITY;
    }
    if (x < 0.0) {
        return NAN;
    }
    if (isinf(x)) {
        return INFINITY;
    }
    if (x == 1.0) {
        return 0.0;
    }

    int k = 0;
    double f = log_reduce(x, &k);
    ttos_dd_t lf = log_reduced_dd(f);
    ttos_dd_t l10f = dd_mul(lf, dd_make(INV_LN10_HI, INV_LN10_LO));
    if (k == 0) {
        return l10f.hi + l10f.lo;
    }
    ttos_dd_t k10 = dd_mul_d(dd_make(LOG10_2_HI, LOG10_2_LO), (double)k);
    ttos_dd_t res = dd_add(k10, l10f);
    return res.hi + res.lo;
}

double log1p(double x) {
    if (isnan(x)) {
        return x;
    }
    if (x == 0.0) {
        return x; /* Preserve +-0.0 */
    }
    if (x == -1.0) {
        return -INFINITY;
    }
    if (x < -1.0) {
        return NAN;
    }
    if (isinf(x)) {
        return INFINITY;
    }
    if (fabs(x) < 0x1p-54) {
        return x;
    }

    /* Direct cancellation-free path on [sqrt(2)/2 - 1, sqrt(2) - 1] */
    if (x >= -0.2928932188134525 && x <= 0.4142135623730950) {
        double s = x / (2.0 + x);
        double z = s * s;
        double R = z * (L1 + z * (L2 + z * (L3 + z * (L4 + z * (L5 + z * (L6 + z * (L7 + z * (L8 + z * (L9 + z * L10)))))))));
        double hfsq = 0.5 * x * x;
        return x - (hfsq - s * (hfsq + R));
    }

    if (x >= 0x1p53) {
        return log(x);
    }

    /* u + c = 1 + x exactly via TwoSum, then log(u + c) = log(u) + c/u - (c/u)^2/2 */
    ttos_dd_t uc = dd_two_sum(1.0, x);
    ttos_dd_t lu = __ttos_log_dd(uc.hi);
    if (uc.lo != 0.0) {
        double corr = uc.lo / uc.hi;
        lu = dd_add_d(lu, corr - 0.5 * corr * corr);
    }
    return lu.hi + lu.lo;
}
