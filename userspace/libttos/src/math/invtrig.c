/*
 * TTOS 1.0 - libm inverse trigonometric functions (spec 10.6)
 *
 * Implements: atan, atan2, asin, acos.
 */
#include "libm_internal.h"

static const double PI_HI      = 0x1.921fb54442d18p+1;
static const double PI_LO      = 0x1.1a62633145c07p-53;
static const double PIO2_HI    = 0x1.921fb54442d18p+0;
static const double PIO2_LO    = 0x1.1a62633145c07p-54;
static const double ATAN_05_HI = 0x1.dac670561bb4fp-2;
static const double ATAN_05_LO = 0x1.a2b7f222f65e2p-56;
static const double ATAN_10_HI = 0x1.921fb54442d18p-1;
static const double ATAN_10_LO = 0x1.1a62633145c07p-55;
static const double ATAN_15_HI = 0x1.f730bd281f69bp-1;
static const double ATAN_15_LO = 0x1.007887af0cbbdp-56;

/*
 * Alternating series for atan(t) = t - t^3/3 + t^5/5 - ... on |t| <= 7/16.
 * Using 15 terms in z = t^2 gives residual < (7/16)^33 / 33 < 4e-14... wait:
 * actually (7/16)^2 = 49/256 = 0.1914. Wait: 0.1914^22 / 45 ~ 3e-18!
 * With 23 terms (or better, FDLIBM's exact 11-term minimax on |t| <= 7/16,
 * or 22 exact Taylor terms), let's use exact Taylor up to z^22 since it is
 * guaranteed exact and fast (~22 FMAs/muls)!
 */
static double atan_poly(double t) {
    double z = t * t;
    double w = z * z;
    /* Split into even and odd powers of z for better pipelining & accuracy */
    double even =
         1.0 / 3.0  + w * (
         1.0 / 7.0  + w * (
         1.0 / 11.0 + w * (
         1.0 / 15.0 + w * (
         1.0 / 19.0 + w * (
         1.0 / 23.0 + w * (
         1.0 / 27.0 + w * (
         1.0 / 31.0 + w * (
         1.0 / 35.0 + w * (
         1.0 / 39.0 + w * (
         1.0 / 43.0 + w * (1.0 / 47.0)))))))))));
    double odd =
         1.0 / 5.0  + w * (
         1.0 / 9.0  + w * (
         1.0 / 13.0 + w * (
         1.0 / 17.0 + w * (
         1.0 / 21.0 + w * (
         1.0 / 25.0 + w * (
         1.0 / 29.0 + w * (
         1.0 / 33.0 + w * (
         1.0 / 37.0 + w * (
         1.0 / 41.0 + w * (
         1.0 / 45.0 + w * (1.0 / 49.0)))))))))));
    /* atan(t) = t - t * z * (even - z * odd) */
    return -t * z * (even - z * odd);
}

double atan(double x) {
    if (isnan(x) || x == 0.0) {
        return x;
    }
    if (isinf(x)) {
        return copysign(M_PI_2, x);
    }

    double ax = fabs(x);
    if (ax < 0x1p-28) {
        return x;
    }
    if (ax >= 0x1p66) {
        return copysign(M_PI_2, x);
    }

    double t, hi, lo;
    if (ax < 0.4375) {
        /* |x| < 7/16 */
        double r = ax + atan_poly(ax);
        return copysign(r, x);
    } else if (ax < 0.6875) {
        /* [7/16, 11/16): pivot 0.5 -> t = (2*ax - 1) / (2 + ax) */
        t = (2.0 * ax - 1.0) / (2.0 + ax);
        hi = ATAN_05_HI;
        lo = ATAN_05_LO;
    } else if (ax < 1.1875) {
        /* [11/16, 19/16): pivot 1.0 -> t = (ax - 1) / (ax + 1) */
        t = (ax - 1.0) / (ax + 1.0);
        hi = ATAN_10_HI;
        lo = ATAN_10_LO;
    } else if (ax < 2.4375) {
        /* [19/16, 39/16): pivot 1.5 -> t = (ax - 1.5) / (1 + 1.5*ax) */
        t = (ax - 1.5) / (1.0 + 1.5 * ax);
        hi = ATAN_15_HI;
        lo = ATAN_15_LO;
    } else {
        /* >= 39/16: pivot inf -> t = -1 / ax */
        t = -1.0 / ax;
        hi = PIO2_HI;
        lo = PIO2_LO;
    }

    double r = hi + (t + (atan_poly(t) + lo));
    return copysign(r, x);
}

double atan2(double y, double x) {
    /* C99 Annex F.9.1.4 */
    if (isnan(x) || isnan(y)) {
        return x + y;
    }
    if (y == 0.0) {
        if (signbit(x)) {
            return copysign(M_PI, y);
        }
        return y;
    }
    if (x == 0.0) {
        return copysign(M_PI_2, y);
    }
    if (isinf(x)) {
        if (isinf(y)) {
            return signbit(x) ? copysign(3.0 * M_PI_4, y) : copysign(M_PI_4, y);
        }
        return signbit(x) ? copysign(M_PI, y) : copysign(0.0, y);
    }
    if (isinf(y)) {
        return copysign(M_PI_2, y);
    }

    /* Check extreme exponent ratio to avoid overflow/underflow in y/x */
    int ey = 0, ex = 0;
    (void)frexp(y, &ey);
    (void)frexp(x, &ex);
    int diff = ey - ex;
    if (diff > 60) {
        return copysign(M_PI_2, y);
    }
    if (diff < -60) {
        if (x > 0.0) {
            return y / x;
        }
        return copysign(M_PI, y);
    }

    double z = atan(fabs(y / x));
    if (x > 0.0) {
        return copysign(z, y);
    }
    return copysign(PI_HI - (z - PI_LO), y);
}

/*
 * Chebyshev polynomial for (asin(sqrt(z)) - sqrt(z)) / z^(3/2) on z in [0, 0.25],
 * evaluated in t = 8*z - 1 in [-1, 1] (tail = 8.53e-19).
 */
static const double ASIN_C[15] = {
    0x1.6a1887fac5ab8p-3,
    0x1.678fec81fd249p-7,
    0x1.df7ed1245b7c6p-11,
    0x1.702d48c47f72ap-14,
    0x1.3316da04b0180p-17,
    0x1.0e70f980c6fd4p-20,
    0x1.eefaf46cc70bap-24,
    0x1.d2194371f137dp-27,
    0x1.c0b2a29234595p-30,
    0x1.b79c00fb10eadp-33,
    0x1.b4e777cf0155fp-36,
    0x1.b6afae7fb92abp-39,
    0x1.bd9e797cbe017p-42,
    0x1.e73747a06605bp-45,
    0x1.f74bdb0d4b5bep-48,
};

static double asin_poly_small(double z) {
    double t = 8.0 * z - 1.0;
    double r = ASIN_C[14];
    for (int i = 13; i >= 0; --i) {
        r = r * t + ASIN_C[i];
    }
    return r;
}

/* Compute sqrt(t) in double-double for high-precision asin/acos near +-1 */
static ttos_dd_t sqrt_dd(double t) {
    double s = sqrt(t);
    if (s == 0.0) {
        return dd_make(0.0, 0.0);
    }
    ttos_dd_t s2 = dd_two_prod(s, s);
    double rem = (t - s2.hi) - s2.lo;
    return dd_quick_two_sum(s, rem / (2.0 * s));
}

double asin(double x) {
    if (isnan(x) || x == 0.0) {
        return x;
    }
    double ax = fabs(x);
    if (ax > 1.0) {
        return NAN;
    }
    if (ax == 1.0) {
        return copysign(M_PI_2, x);
    }
    if (ax < 0x1p-27) {
        return x;
    }

    if (ax <= 0.5) {
        double z = ax * ax;
        double r = ax + (ax * z) * asin_poly_small(z);
        return copysign(r, x);
    }

    /* 0.5 < ax < 1.0: asin(ax) = pi/2 - 2*asin(sqrt((1 - ax)/2)) */
    double z = 0.5 * (1.0 - ax); /* Exact by Sterbenz */
    ttos_dd_t s = sqrt_dd(z);
    double p = asin_poly_small(z);
    /* 2 * (s + s*z*p) = 2*s.hi + (2*s.lo + 2*s.hi*z*p) */
    ttos_dd_t two_asin_s = dd_add_d(dd_make(2.0 * s.hi, 2.0 * s.lo), (2.0 * s.hi * z) * p);
    ttos_dd_t res = dd_sub(dd_make(PIO2_HI, PIO2_LO), two_asin_s);
    return copysign(res.hi + res.lo, x);
}

double acos(double x) {
    if (isnan(x)) {
        return x;
    }
    double ax = fabs(x);
    if (ax > 1.0) {
        return NAN;
    }
    if (x == 1.0) {
        return 0.0;
    }
    if (x == -1.0) {
        return M_PI;
    }

    if (ax <= 0.5) {
        double z = x * x;
        double as = x + (x * z) * asin_poly_small(z);
        return PIO2_HI - (as - PIO2_LO);
    }
    if (x > 0.5) {
        /* acos(x) = 2 * asin(sqrt((1 - x) / 2)) */
        double z = 0.5 * (1.0 - x);
        ttos_dd_t s = sqrt_dd(z);
        double p = asin_poly_small(z);
        ttos_dd_t res = dd_add_d(dd_make(2.0 * s.hi, 2.0 * s.lo), (2.0 * s.hi * z) * p);
        return res.hi + res.lo;
    }
    /* x < -0.5: acos(x) = pi - 2 * asin(sqrt((1 + x) / 2)) */
    double z = 0.5 * (1.0 + x);
    ttos_dd_t s = sqrt_dd(z);
    double p = asin_poly_small(z);
    ttos_dd_t two_asin_s = dd_add_d(dd_make(2.0 * s.hi, 2.0 * s.lo), (2.0 * s.hi * z) * p);
    ttos_dd_t res = dd_sub(dd_make(PI_HI, PI_LO), two_asin_s);
    return res.hi + res.lo;
}
