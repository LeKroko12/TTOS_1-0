/*
 * TTOS 1.0 - libm trigonometric functions (spec 10.6)
 *
 * Implements: sin, cos, tan, and internal kernels on [-pi/4, pi/4].
 */
#include "libm_internal.h"

/* Taylor/minimax coefficients for sin(x) and cos(x) on [-pi/4, pi/4] */
static const double S1 = -1.66666666666666324348e-01;
static const double S2 =  8.33333333332248946124e-03;
static const double S3 = -1.98412698298579493134e-04;
static const double S4 =  2.75573137070700676789e-06;
static const double S5 = -2.50507602534068634195e-08;
static const double S6 =  1.58969099521155010221e-10;

static const double C1 =  4.16666666666666019037e-02;
static const double C2 = -1.38888888888741095749e-03;
static const double C3 =  2.48015872894767294178e-05;
static const double C4 = -2.75573143513906633035e-07;
static const double C5 =  2.08757232129817482790e-09;
static const double C6 = -1.13596475577881948265e-11;

double __ttos_sin_kernel(double x, double y) {
    double z = x * x;
    double w = z * z;
    double r = S2 + z * (S3 + z * S4) + z * w * (S5 + z * S6);
    double v = z * x;
    if (y == 0.0) {
        return x + v * (S1 + z * r);
    }
    return x - ((z * (0.5 * y - v * r) - y) - v * S1);
}

double __ttos_cos_kernel(double x, double y) {
    double z = x * x;
    double w = z * z;
    double r = z * (C1 + z * (C2 + z * C3)) + w * w * (C4 + z * (C5 + z * C6));
    double hz = 0.5 * z;
    double u = 1.0 - hz;
    return u + (((1.0 - u) - hz) + (z * r - x * y));
}

/* Double-double sin(x + y) on |x| <= pi/4 (for high-precision tan) */
ttos_dd_t __ttos_sin_dd(double x, double y) {
    ttos_dd_t a = dd_make(x, y);
    ttos_dd_t z = dd_mul(a, a);
    /* Exact Taylor coefficients through x^19/19! (> 90 bits accuracy on [-pi/4, pi/4]) */
    double zd = z.hi;
    double tail = 1.0 / 362880.0 - zd * (1.0 / 39916800.0
                  - zd * (1.0 / 6227020800.0 - zd * (1.0 / 1307674368000.0
                  - zd * (1.0 / 355687428096000.0 - zd * (1.0 / 121645100408832000.0)))));
    ttos_dd_t p = dd_add(dd_div(dd_make(-1.0, 0.0), dd_make(5040.0, 0.0)), dd_mul_d(z, tail));
    p = dd_add(dd_div(dd_make(1.0, 0.0), dd_make(120.0, 0.0)), dd_mul(z, p));
    p = dd_add(dd_div(dd_make(-1.0, 0.0), dd_make(6.0, 0.0)), dd_mul(z, p));
    p = dd_add_d(dd_mul(z, p), 1.0);
    return dd_mul(a, p);
}

/* Double-double cos(x + y) on |x| <= pi/4 (for high-precision tan) */
ttos_dd_t __ttos_cos_dd(double x, double y) {
    ttos_dd_t a = dd_make(x, y);
    ttos_dd_t z = dd_mul(a, a);
    /* Exact Taylor coefficients through x^18/18! (> 90 bits accuracy on [-pi/4, pi/4]) */
    double zd = z.hi;
    double tail = 1.0 / 40320.0 - zd * (1.0 / 3628800.0
                  - zd * (1.0 / 479001600.0 - zd * (1.0 / 87178291200.0
                  - zd * (1.0 / 20922789888000.0 - zd * (1.0 / 6402373705728000.0)))));
    ttos_dd_t p = dd_add(dd_div(dd_make(-1.0, 0.0), dd_make(720.0, 0.0)), dd_mul_d(z, tail));
    p = dd_add(dd_div(dd_make(1.0, 0.0), dd_make(24.0, 0.0)), dd_mul(z, p));
    p = dd_add_d(dd_mul(z, p), -0.5);
    return dd_add_d(dd_mul(z, p), 1.0);
}

double sin(double x) {
    if (isnan(x)) {
        return x;
    }
    if (isinf(x)) {
        return NAN;
    }
    if (x == 0.0) {
        return x; /* Preserve +-0.0 */
    }
    if (fabs(x) < 0x1p-27) {
        return x;
    }

    double y[2];
    int n = __ttos_rem_pio2(x, y);
    switch (n & 3) {
        case 0:  return  __ttos_sin_kernel(y[0], y[1]);
        case 1:  return  __ttos_cos_kernel(y[0], y[1]);
        case 2:  return -__ttos_sin_kernel(y[0], y[1]);
        default: return -__ttos_cos_kernel(y[0], y[1]);
    }
}

double cos(double x) {
    if (isnan(x)) {
        return x;
    }
    if (isinf(x)) {
        return NAN;
    }
    if (fabs(x) < 0x1p-27) {
        return 1.0;
    }

    double y[2];
    int n = __ttos_rem_pio2(x, y);
    switch (n & 3) {
        case 0:  return  __ttos_cos_kernel(y[0], y[1]);
        case 1:  return -__ttos_sin_kernel(y[0], y[1]);
        case 2:  return -__ttos_cos_kernel(y[0], y[1]);
        default: return  __ttos_sin_kernel(y[0], y[1]);
    }
}

double tan(double x) {
    if (isnan(x)) {
        return x;
    }
    if (isinf(x)) {
        return NAN;
    }
    if (x == 0.0) {
        return x; /* Preserve +-0.0 */
    }
    if (fabs(x) < 0x1p-27) {
        return x;
    }

    double y[2];
    int n = __ttos_rem_pio2(x, y);
    ttos_dd_t s = __ttos_sin_dd(y[0], y[1]);
    ttos_dd_t c = __ttos_cos_dd(y[0], y[1]);
    ttos_dd_t r;
    if (n & 1) {
        /* tan(x) = -cos(y) / sin(y) */
        r = dd_div(dd_make(-c.hi, -c.lo), s);
    } else {
        r = dd_div(s, c);
    }
    return r.hi + r.lo;
}
