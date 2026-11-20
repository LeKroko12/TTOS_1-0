/*
 * TTOS 1.0 - libm power, cube root, and hypotenuse functions (spec 10.6)
 *
 * Implements: pow, cbrt, hypot.
 */
#include "libm_internal.h"

/* Classify finite double y: 0 = non-integer, 1 = odd integer, 2 = even integer */
static int classify_int(double y) {
    uint64_t uy = ttos_d2u(y) & UINT64_C(0x7fffffffffffffff);
    int e = (int)(uy >> 52) - 1023;
    if (e < 0) {
        return 0;
    }
    if (e >= 53) {
        return 2; /* All doubles >= 2^53 are even integers */
    }
    if (e == 52) {
        return (uy & 1U) ? 1 : 2;
    }
    uint64_t frac_mask = UINT64_C(0x000fffffffffffff) >> e;
    if ((uy & frac_mask) != 0) {
        return 0;
    }
    uint64_t lsb = UINT64_C(0x0010000000000000) >> e;
    return (uy & lsb) ? 1 : 2;
}

double pow(double x, double y) {
    /* C99 Annex F.9.4.4 special cases */
    if (y == 0.0) {
        return 1.0;
    }
    if (x == 1.0) {
        return 1.0;
    }
    if (isnan(x) || isnan(y)) {
        return x + y;
    }

    int yint = isinf(y) ? 0 : classify_int(y);

    if (isinf(y)) {
        double ax = fabs(x);
        if (ax == 1.0) {
            return 1.0;
        }
        if ((ax > 1.0) == (y > 0.0)) {
            return INFINITY;
        }
        return 0.0;
    }

    if (x == 0.0) {
        if (y < 0.0) {
            return (yint == 1) ? copysign(INFINITY, x) : INFINITY;
        }
        return (yint == 1) ? x : 0.0;
    }

    if (isinf(x)) {
        if (x > 0.0) {
            return (y > 0.0) ? INFINITY : 0.0;
        }
        if (y < 0.0) {
            return (yint == 1) ? -0.0 : 0.0;
        }
        return (yint == 1) ? -INFINITY : INFINITY;
    }

    int neg = 0;
    if (x < 0.0) {
        if (yint == 0) {
            return NAN;
        }
        neg = (yint == 1);
        x = -x;
    }

    /* Fast exact/direct cases */
    if (y == 1.0) {
        return neg ? -x : x;
    }
    if (y == -1.0) {
        double r = 1.0 / x;
        return neg ? -r : r;
    }
    if (y == 2.0) {
        return x * x;
    }
    if (y == 0.5) {
        return sqrt(x);
    }

    /* General positive finite x, finite y: exp(y * log(x)) in double-double */
    ttos_dd_t lnx = __ttos_log_dd(x);
    /* Early overflow/underflow guard before dd_mul (Veltkamp split limit 2^995) */
    if (fabs(y) > 0x1p60) {
        double prod_est = lnx.hi * y;
        if (prod_est > 800.0) {
            return neg ? -INFINITY : INFINITY;
        }
        if (prod_est < -800.0) {
            return neg ? -0.0 : 0.0;
        }
    }
    ttos_dd_t prod = dd_mul_d(lnx, y);
    double r = __ttos_exp_dd(prod);
    return neg ? -r : r;
}

double cbrt(double x) {
    if (isnan(x) || isinf(x) || x == 0.0) {
        return x;
    }

    double ax = fabs(x);
    int e = 0;
    double m = frexp(ax, &e); /* m in [0.5, 1.0), ax = m * 2^e */

    /* Adjust exponent e to be divisible by 3, scaling m into [0.5, 4.0) */
    int rem = e % 3;
    if (rem < 0) {
        rem += 3;
    }
    e -= rem;
    m = scalbn(m, rem);

    /* Initial linear/quadratic guess on [0.5, 4.0) */
    double y;
    if (m < 1.0) {
        y = 0.5090 + 0.4910 * m;
    } else if (m < 2.0) {
        y = 0.7400 + 0.2600 * m;
    } else {
        y = 0.9470 + 0.1600 * m;
    }

    /* Three Halley iterations (cubic convergence: ~5 -> 15 -> 45 -> 53 bits) */
    for (int i = 0; i < 3; ++i) {
        double y3 = y * y * y;
        y = y * (y3 + m + m) / (y3 + y3 + m);
    }

    /* Final double-double Newton refinement: y <- y - (y^3 - m) / (3 * y^2) */
    ttos_dd_t y2 = dd_two_prod(y, y);
    ttos_dd_t y3 = dd_mul_d(y2, y);
    ttos_dd_t diff = dd_add_d(y3, -m);
    double corr = (diff.hi + diff.lo) / (3.0 * y2.hi);
    y -= corr;

    return copysign(scalbn(y, e / 3), x);
}

double hypot(double x, double y) {
    /* C99 Annex F.9.4.3: hypot(+-inf, NaN) == +inf */
    if (isinf(x) || isinf(y)) {
        return INFINITY;
    }
    if (isnan(x) || isnan(y)) {
        return x + y;
    }

    double ax = fabs(x);
    double ay = fabs(y);
    if (ax < ay) {
        double tmp = ax;
        ax = ay;
        ay = tmp;
    }
    if (ay == 0.0) {
        return ax;
    }

    int ex = (int)((ttos_d2u(ax) >> 52) & 0x7ffU);
    int ey = (int)((ttos_d2u(ay) >> 52) & 0x7ffU);
    if (ex - ey > 60) {
        return ax + ay;
    }

    /* Scale to avoid overflow/underflow during squaring and Veltkamp split */
    int scale = 0;
    if (ax > 0x1p450) {
        scale = 600;
        ax *= 0x1p-600;
        ay *= 0x1p-600;
    } else if (ay < 0x1p-450) {
        scale = -600;
        ax *= 0x1p600;
        ay *= 0x1p600;
    }

    ttos_dd_t sum = dd_add(dd_two_prod(ax, ax), dd_two_prod(ay, ay));
    double r = sqrt(sum.hi);
    /* One Newton correction using sum.lo for < 0.55 ULP accuracy */
    if (r > 0.0) {
        ttos_dd_t r2 = dd_two_prod(r, r);
        ttos_dd_t rem = dd_sub(sum, r2);
        r += (rem.hi + rem.lo) / (2.0 * r);
    }
    return (scale != 0) ? scalbn(r, scale) : r;
}
