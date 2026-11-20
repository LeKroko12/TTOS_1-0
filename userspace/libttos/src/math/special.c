/*
 * TTOS 1.0 - libm error and gamma functions (spec 10.6)
 *
 * Implements: erf, erfc, lgamma, tgamma, and internal __ttos_lgamma_dd.
 */
#include "libm_internal.h"

/* ---- erf & erfc Chebyshev tables (verified to 120 decimal digits) ------- */

/* Region 1: erf(x)/x on u = x^2 in [0, 49/64], t = u * (128/49) - 1, tail = 6.60e-25 */
static const double ERF1_C[16] = {
     0x1.ffc211d0545c8p-1,
    -0x1.d71f177e39ef3p-4,
     0x1.9d9d7bd29f9abp-7,
    -0x1.260c37fe081c0p-10,
     0x1.589b759b50a86p-14,
    -0x1.5591e6efc1330p-18,
     0x1.24a6c932d1f27p-22,
    -0x1.b91bee9ffb38ap-27,
     0x1.2889fcce0ae4ap-31,
    -0x1.67b67dd411f3dp-36,
     0x1.8d62c75a31a30p-41,
    -0x1.92f5a728f7119p-46,
     0x1.799140826b704p-51,
    -0x1.48c5ba4c98a66p-56,
     0x1.0bf1a62c7489bp-61,
    -0x1.98af82069ee24p-67,
};

/* Region 2: erfc(x)*exp(x^2) on x in [0.875, 2.0], t = (x - 1.4375) * (16/9), tail = 2.99e-19 */
static const double ERFC2_C[19] = {
     0x1.5416a05961e1cp-2,
    -0x1.8fd6bfe346411p-4,
     0x1.ac77f721684c7p-6,
    -0x1.a9921abf04351p-8,
     0x1.8c55624ba72fdp-10,
    -0x1.5d063230f08e7p-12,
     0x1.248567c2e9f01p-14,
    -0x1.d50913b36554cp-17,
     0x1.692f57b4acf1dp-19,
    -0x1.0c102fa66b5d6p-21,
     0x1.8097bb9e9c665p-24,
    -0x1.0b500978c938ep-26,
     0x1.68cd64ab6cdc7p-29,
    -0x1.d9c7454e2d501p-32,
     0x1.2f077fddab01bp-34,
    -0x1.785a501c6463dp-37,
     0x1.cb1b6d8a55162p-40,
    -0x1.2fca1fb55eb5fp-42,
     0x1.6163a42999645p-45,
};

/* Region 3: x*erfc(x)*exp(x^2) on u = 1/x in [0.2, 0.5], t = (u - 0.35)/0.15, tail = 2.08e-18 */
static const double ERFC3_C[17] = {
     0x1.11b5bbfbb5228p-1,
    -0x1.686468b3818cdp-6,
    -0x1.37e92c8ff6705p-9,
     0x1.4db6b0a26ff5cp-11,
    -0x1.d153992ad9f13p-15,
    -0x1.68576a88c9d8bp-18,
     0x1.73a6d473f3df2p-19,
    -0x1.fde382d1a2b73p-22,
     0x1.6097b4879a1fbp-26,
     0x1.bde6148d4da42p-27,
    -0x1.38b21597ac6ebp-28,
     0x1.af9bba51b788dp-31,
    -0x1.20f77f09efed6p-35,
    -0x1.ee89589140cafp-36,
     0x1.84f6d03c3a5aap-37,
    -0x1.135619e1e0383p-39,
     0x1.33399097e74dep-44,
};

/* Region 4: x*erfc(x)*exp(x^2) on u = 1/x in [0.0, 0.2], t = 10*u - 1, tail = 2.67e-17 */
static const double ERFC4_C[16] = {
     0x1.1f711f3bfe6b6p-1,
    -0x1.670d6d15bfb36p-8,
    -0x1.526c4ea9a8999p-9,
     0x1.3a8e0ae1b1568p-13,
     0x1.e1fb5a44902f5p-16,
    -0x1.36ccadd353df3p-18,
    -0x1.437c17d53c88cp-22,
     0x1.478d48d823429p-23,
    -0x1.9e6fddaca660ep-28,
    -0x1.42ff1046d02adp-28,
     0x1.c30b3f3f62850p-31,
     0x1.925f9f397e2a2p-34,
    -0x1.c4ec855106a30p-35,
     0x1.ca3f26768a130p-39,
     0x1.226056631d0dcp-39,
    -0x1.ec1fe28a6352ap-42,
};

static double eval_poly(const double *c, int n, double t) {
    double r = c[n - 1];
    for (int i = n - 2; i >= 0; --i) {
        r = r * t + c[i];
    }
    return r;
}

/* Compute exp(-x*x) with exact high-bit splitting so large x (up to 27.3) keeps < 0.7 ULP */
static double exp_neg_sq(double x) {
    ttos_dd_t x2 = dd_two_prod(x, x);
    return __ttos_exp_dd(dd_make(-x2.hi, -x2.lo));
}

/* Positive ax >= 0.875: compute erfc(ax) accurately up to underflow */
static double erfc_pos_ge_0875(double ax) {
    if (ax >= 28.0) {
        return 0.0;
    }
    double e = exp_neg_sq(ax);
    if (ax < 2.0) {
        double t = (ax - 1.4375) * (16.0 / 9.0);
        return e * eval_poly(ERFC2_C, 19, t);
    }
    double u = 1.0 / ax;
    double s;
    if (ax < 5.0) {
        double t = (u - 0.35) / 0.15;
        s = eval_poly(ERFC3_C, 17, t);
    } else {
        double t = 10.0 * u - 1.0;
        s = eval_poly(ERFC4_C, 16, t);
    }
    return (e * s) * u;
}

double erf(double x) {
    if (isnan(x) || x == 0.0) {
        return x;
    }
    if (isinf(x)) {
        return copysign(1.0, x);
    }

    double ax = fabs(x);
    if (ax < 0x1p-28) {
        return x * M_2_SQRTPI;
    }
    if (ax < 0.875) {
        double u = ax * ax;
        double t = u * (128.0 / 49.0) - 1.0;
        double r = ax * eval_poly(ERF1_C, 16, t);
        return copysign(r, x);
    }
    if (ax >= 6.0) {
        return copysign(1.0, x);
    }
    double r = 1.0 - erfc_pos_ge_0875(ax);
    return copysign(r, x);
}

double erfc(double x) {
    if (isnan(x)) {
        return x;
    }
    if (x == 0.0) {
        return 1.0;
    }
    if (isinf(x)) {
        return (x > 0.0) ? 0.0 : 2.0;
    }

    double ax = fabs(x);
    if (ax < 0.875) {
        if (ax < 0x1p-54) {
            return 1.0;
        }
        double u = ax * ax;
        double t = u * (128.0 / 49.0) - 1.0;
        double e = x * eval_poly(ERF1_C, 16, t);
        return 1.0 - e;
    }
    if (x < 0.0) {
        if (ax >= 6.0) {
            return 2.0;
        }
        return 2.0 - erfc_pos_ge_0875(ax);
    }
    return erfc_pos_ge_0875(ax);
}

/* ---- lgamma & tgamma ---------------------------------------------------- */

static const double PI_HI           =  0x1.921fb54442d18p+1;
static const double PI_LO           =  0x1.1a62633145c07p-53;
static const double HALF_LOG_2PI_HI =  0x1.d67f1c864beb5p-1;
static const double HALF_LOG_2PI_LO = -0x1.65b5a1b7ff5dfp-55;

/* Stirling series coefficients B_{2k} / (2k * (2k - 1)), k = 1..10 */
static const double STIR_HI[10] = {
     0x1.5555555555555p-4,
    -0x1.6c16c16c16c17p-9,
     0x1.a01a01a01a01ap-11,
    -0x1.3813813813814p-11,
     0x1.b951e2b18ff23p-11,
    -0x1.f6ab0d9993c7dp-10,
     0x1.a41a41a41a41ap-8,
    -0x1.e4286cb0f5398p-6,
     0x1.6fe96381e0680p-3,
    -0x1.6476701181f3ap+0,
};
static const double STIR_LO[10] = {
     0x1.5555555555555p-58,
     0x1.f49f49f49f49fp-64,
     0x1.a01a01a01a01ap-71,
     0x1.fb1fb1fb1fb20p-65,
     0x1.5c3a9ce01b952p-65,
     0x1.f82553c999b0ep-64,
     0x1.0690690690690p-62,
     0x1.1efcdab896745p-61,
    -0x1.79e2405a71f88p-61,
     0x1.24246319da678p-56,
};

/* lgamma(1 + t)/t on t in [-0.25, 0.25], s = 4*t, tail = 6.39e-17 */
static const double LG1_C[18] = {
    -0x1.2788cfc6fb619p-1,
     0x1.a51a6625307d3p-3,
    -0x1.9a4d55beab175p-6,
     0x1.151322ac7d6f8p-8,
    -0x1.a8b9c17aefac9p-11,
     0x1.5b40cb1052307p-13,
    -0x1.2703a1adda3c6p-15,
     0x1.010b3682c2b43p-17,
    -0x1.c8068e8407602p-20,
     0x1.9a0200241b18fp-22,
    -0x1.7486d02d90373p-24,
     0x1.5565b6bdf3941p-26,
    -0x1.3badd89453b99p-28,
     0x1.252010b5e6de2p-30,
    -0x1.085dfb0fbca82p-32,
     0x1.ef7253115adafp-35,
    -0x1.37b77d9485b55p-36,
     0x1.26d79c979792bp-38,
};

/* lgamma(2 + t)/t on t in [-0.25, 0.25], s = 4*t, tail = 2.01e-22 */
static const double LG2_C[18] = {
     0x1.b0ee6072093cep-2,
     0x1.4a34cc4a60fa6p-4,
    -0x1.13e001a557607p-8,
     0x1.51322ac7d8483p-12,
    -0x1.e404fc218f601p-16,
     0x1.7add6eadb6c3cp-19,
    -0x1.38ac5c2bf672dp-22,
     0x1.0b36af8637442p-25,
    -0x1.d3fd4c7d0f3e0p-29,
     0x1.a127b0f735b68p-32,
    -0x1.78de5759738a9p-35,
     0x1.580dcab7add5ap-38,
    -0x1.3cbe7c9231057p-41,
     0x1.25996c33ce309p-44,
    -0x1.113b636cda728p-47,
     0x1.ffe7f15b42074p-51,
    -0x1.00ee7f5a598b5p-53,
     0x1.e5410b91d4f87p-57,
};

/* Compute log(dd_val) to ~100 bits for positive dd_val */
static ttos_dd_t log_of_dd(ttos_dd_t v) {
    ttos_dd_t lhi = __ttos_log_dd(v.hi);
    if (v.lo != 0.0) {
        ttos_dd_t corr = dd_div(dd_make(v.lo, 0.0), dd_make(v.hi, 0.0));
        lhi = dd_add(lhi, corr);
    }
    return lhi;
}

/* Stirling lgamma(z) in double-double for z.hi >= 18.0 */
static ttos_dd_t lgamma_stirling_dd(ttos_dd_t z) {
    if (z.hi >= 0x1p200) {
        /* Huge z: avoid Veltkamp split overflow; z*(log(z) - 1) is > 53 bits accurate */
        double l = log(z.hi);
        double r = z.hi * (l - 1.0);
        return dd_make(r, 0.0);
    }

    ttos_dd_t lz = log_of_dd(z);
    ttos_dd_t zmh = dd_add_d(z, -0.5);
    ttos_dd_t res = dd_mul(zmh, lz);
    res = dd_sub(res, z);
    res = dd_add(res, dd_make(HALF_LOG_2PI_HI, HALF_LOG_2PI_LO));

    ttos_dd_t invz = dd_div(dd_make(1.0, 0.0), z);
    ttos_dd_t invz2 = dd_mul(invz, invz);

    /* Horner evaluation of asymptotic Bernoulli series */
    ttos_dd_t ser = dd_make(STIR_HI[9], STIR_LO[9]);
    for (int k = 8; k >= 0; --k) {
        ser = dd_add(dd_make(STIR_HI[k], STIR_LO[k]), dd_mul(invz2, ser));
    }
    return dd_add(res, dd_mul(invz, ser));
}

/* Compute lgamma(x) in double-double for positive finite x (passed as exact dd) */
static ttos_dd_t lgamma_pos_dd(ttos_dd_t x) {
    if (x.hi >= 18.0) {
        return lgamma_stirling_dd(x);
    }
    ttos_dd_t prod = dd_make(1.0, 0.0);
    ttos_dd_t z = x;
    while (z.hi < 18.0) {
        prod = dd_mul(prod, z);
        z = dd_add_d(z, 1.0);
    }
    ttos_dd_t st = lgamma_stirling_dd(z);
    ttos_dd_t lp = log_of_dd(prod);
    return dd_sub(st, lp);
}

/* Compute sin(pi * t) in double-double for t in (0, 0.5] */
static ttos_dd_t sin_pi_dd(double t) {
    ttos_dd_t pit = dd_mul_d(dd_make(PI_HI, PI_LO), t);
    if (t <= 0.25) {
        return __ttos_sin_dd(pit.hi, pit.lo);
    }
    /* sin(pi * t) = cos(pi * (0.5 - t)) */
    ttos_dd_t u = dd_mul_d(dd_make(PI_HI, PI_LO), 0.5 - t);
    return __ttos_cos_dd(u.hi, u.lo);
}

/* Internal: compute lgamma(x) in double-double and sign of Gamma(x) */
ttos_dd_t __ttos_lgamma_dd(double x, int *signgamp) {
    *signgamp = 1;
    if (isnan(x)) {
        return dd_make(x, 0.0);
    }
    if (x == 0.0) {
        *signgamp = signbit(x) ? -1 : 1;
        return dd_make(INFINITY, 0.0);
    }
    if (isinf(x)) {
        return dd_make(INFINITY, 0.0);
    }
    if (x > 0.0) {
        if (x == 1.0 || x == 2.0) {
            return dd_make(0.0, 0.0);
        }
        return lgamma_pos_dd(dd_make(x, 0.0));
    }

    /* Negative finite x */
    double fl = floor(x);
    if (fl == x) {
        /* Negative integer pole */
        return dd_make(INFINITY, 0.0);
    }

    /* Determine sign of Gamma(x) on (fl, fl+1): negative for fl = -1, -3, -5, ... */
    if (fl >= -0x1p52) {
        int64_t k = (int64_t)fl;
        *signgamp = (k & 1) ? -1 : 1;
    } else {
        /* All doubles <= -2^52 are integers, already handled above */
        *signgamp = 1;
    }

    /* Reflection: log|Gamma(x)| = log(pi / sin(pi * d)) - lgamma(1 - x), d in (0, 0.5] */
    double n = round(x);
    double d = fabs(x - n); /* Exact, in (0, 0.5] */
    ttos_dd_t s = sin_pi_dd(d);
    ttos_dd_t ratio = dd_div(dd_make(PI_HI, PI_LO), s);
    ttos_dd_t lratio = log_of_dd(ratio);
    ttos_dd_t lg_pos = lgamma_pos_dd(dd_two_sum(1.0, -x));
    return dd_sub(lratio, lg_pos);
}

double lgamma(double x) {
    if (isnan(x)) {
        return x;
    }
    if (x == 1.0 || x == 2.0) {
        return 0.0;
    }
    if (x == 0.0 || isinf(x)) {
        return INFINITY;
    }

    /* Cancellation-free Chebyshev polynomials near zeros at x = 1 and x = 2 */
    if (x >= 0.75 && x <= 1.25) {
        double t = x - 1.0;
        return t * eval_poly(LG1_C, 18, 4.0 * t);
    }
    if (x >= 1.75 && x <= 2.25) {
        double t = x - 2.0;
        return t * eval_poly(LG2_C, 18, 4.0 * t);
    }

    int sign = 1;
    ttos_dd_t r = __ttos_lgamma_dd(x, &sign);
    return r.hi + r.lo;
}

double tgamma(double x) {
    /* C99 Annex F.9.5.4 */
    if (isnan(x)) {
        return x;
    }
    if (x == 0.0) {
        return copysign(INFINITY, x);
    }
    if (isinf(x)) {
        return (x > 0.0) ? INFINITY : NAN;
    }
    if (x < 0.0 && floor(x) == x) {
        return NAN;
    }
    if (x > 171.62437695630272) {
        return INFINITY;
    }

    /* Exact factorials for small positive integers 1..22 */
    if (x >= 1.0 && x <= 22.0 && floor(x) == x) {
        int n = (int)x;
        double f = 1.0;
        for (int i = 2; i < n; ++i) {
            f *= (double)i;
        }
        return f;
    }

    /* Underflow for very negative non-integers */
    if (x < -184.0) {
        int64_t k = (int64_t)floor(x);
        return (k & 1) ? -0.0 : 0.0;
    }

    int sign = 1;
    ttos_dd_t lg = __ttos_lgamma_dd(x, &sign);
    double r = __ttos_exp_dd(lg);
    return (sign < 0) ? -r : r;
}
