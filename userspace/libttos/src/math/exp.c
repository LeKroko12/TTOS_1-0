/*
 * TTOS 1.0 - libm exponential functions (spec 10.6)
 *
 * Implements: exp, exp2, expm1, and internal __ttos_exp_dd.
 */
#include "libm_internal.h"

/* Exact high/low constants verified to 120 digits */
static const double LN2_HI32   =  0x1.62e42fee00000p-1;
static const double LN2_LO32   =  0x1.a39ef35793c76p-33;
static const double LN2_HI     =  0x1.62e42fefa39efp-1;
static const double LN2_LO     =  0x1.abc9e3b39803fp-56;
static const double INV_LN2    =  0x1.71547652b82fep+0;

/*
 * Polynomial for (exp(r) - 1 - r) on |r| <= ln(2)/2 (~0.3466):
 * Pade/Remez identity: r*(exp(r)+1)/(exp(r)-1) = 2 + r^2 * R(r^2),
 * where R(t) = 1/6 - t/360 + t^2/15120 - t^3/604800 + t^4/23950080 - t^5/946028160...
 * Using exact Bernoulli coefficients B_{2k}/(2k)! for |r| <= 0.35 gives < 2^-62 error.
 */
static const double P1 =  0x1.5555555555555p-3;  /*  2*B_2/2!  */
static const double P2 = -0x1.6c16c16c16c17p-9;  /*  2*B_4/4!  */
static const double P3 =  0x1.1566abc011567p-14; /*  2*B_6/6!  */
static const double P4 = -0x1.bbd779334ef0bp-20; /*  2*B_8/8!  */
static const double P5 =  0x1.66a8f2bf70ebep-25; /*  2*B_10/10! */
static const double P6 = -0x1.22805d644267fp-30; /*  2*B_12/12! */
static const double P7 =  0x1.d6db2c4e09162p-36; /*  2*B_14/14! */

/* Compute exp(hi + lo) - 1 for |hi| <= ln(2)/2, |lo| << |hi| */
static double expm1_reduced(double hi, double lo) {
    double r = hi + lo;
    double t = r * r;
    double c = r - t * (P1 + t * (P2 + t * (P3 + t * (P4 + t * (P5 + t * (P6 + t * P7))))));
    /* exp(r) - 1 = r + (r * c) / (2.0 - c) = hi + (lo + (r * c) / (2.0 - c)) */
    return hi + ((r * c) / (2.0 - c) + lo);
}

/* Internal: compute exp(x.hi + x.lo) to < 0.6 ULP */
double __ttos_exp_dd(ttos_dd_t x) {
    if (isnan(x.hi)) {
        return x.hi;
    }
    if (x.hi > 709.7827128933840) {
        return INFINITY;
    }
    if (x.hi < -745.1332191019412) {
        return 0.0;
    }

    int k = (int)(x.hi * INV_LN2 + (x.hi >= 0.0 ? 0.5 : -0.5));
    /* Subtract k * (LN2_HI + LN2_LO) in double-double */
    ttos_dd_t kln2 = dd_mul_d(dd_make(LN2_HI, LN2_LO), (double)k);
    ttos_dd_t r = dd_sub(x, kln2);

    double em1 = expm1_reduced(r.hi, r.lo);
    double y = 1.0 + em1;
    return scalbn(y, k);
}

double exp(double x) {
    if (isnan(x)) {
        return x;
    }
    if (x > 709.7827128933840) {
        return INFINITY;
    }
    if (x < -745.1332191019412) {
        return 0.0;
    }
    if (fabs(x) < 0x1p-54) {
        return 1.0 + x;
    }

    int k = (int)(x * INV_LN2 + (x >= 0.0 ? 0.5 : -0.5));
    double hi = x - (double)k * LN2_HI32;
    double lo = -(double)k * LN2_LO32;
    double em1 = expm1_reduced(hi, lo);
    return scalbn(1.0 + em1, k);
}

double exp2(double x) {
    if (isnan(x)) {
        return x;
    }
    if (x >= 1024.0) {
        return INFINITY;
    }
    if (x <= -1075.0) {
        return 0.0;
    }

    int k = (int)(x + (x >= 0.0 ? 0.5 : -0.5));
    double f = x - (double)k; /* Exact, |f| <= 0.5 */
    if (f == 0.0) {
        return scalbn(1.0, k);
    }
    ttos_dd_t r = dd_mul_d(dd_make(LN2_HI, LN2_LO), f);
    double em1 = expm1_reduced(r.hi, r.lo);
    return scalbn(1.0 + em1, k);
}

double expm1(double x) {
    if (isnan(x)) {
        return x;
    }
    if (x == 0.0) {
        return x; /* Preserve +-0.0 */
    }
    if (x > 709.7827128933840) {
        return INFINITY;
    }
    if (x < -37.42994775023705) {
        return -1.0;
    }

    double ax = fabs(x);
    if (ax < 0x1p-54) {
        return x;
    }
    if (ax < 0.34657359027997265) {
        /* Direct evaluation without cancellation for |x| < ln(2)/2 */
        double t = x * x;
        double c = x - t * (P1 + t * (P2 + t * (P3 + t * (P4 + t * (P5 + t * (P6 + t * P7))))));
        double e = (x * c) / (2.0 - c);
        ttos_dd_t s = dd_two_sum(x, e);
        return s.hi + s.lo;
    }

    int k = (int)(x * INV_LN2 + (x >= 0.0 ? 0.5 : -0.5));
    double hi = x - (double)k * LN2_HI32;
    double lo = -(double)k * LN2_LO32;
    double em1 = expm1_reduced(hi, lo);

    if (k >= 56) {
        return scalbn(1.0 + em1, k);
    }
    if (k <= -56) {
        return -1.0;
    }
    /* Compute 2^k * (1 + em1) - 1 = 2^k * (em1 + (1 - 2^-k)) without cancellation */
    double one_minus = 1.0 - scalbn(1.0, -k);
    return scalbn(one_minus + em1, k);
}
