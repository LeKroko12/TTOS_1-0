/*
 * TTOS 1.0 - libm basic, bit-exact, and SSE2 root functions (spec 10.6)
 *
 * Implements: fabs, fabsf, copysign, nan, fmin, fmax, fdim,
 *             sqrt, sqrtf, frexp, scalbn, ldexp, modf.
 */
#include "libm_internal.h"

double fabs(double x) {
    return ttos_u2d(ttos_d2u(x) & UINT64_C(0x7fffffffffffffff));
}

float fabsf(float x) {
    return ttos_u2f(ttos_f2u(x) & 0x7fffffffU);
}

double copysign(double x, double y) {
    uint64_t ux = ttos_d2u(x) & UINT64_C(0x7fffffffffffffff);
    uint64_t sy = ttos_d2u(y) & UINT64_C(0x8000000000000000);
    return ttos_u2d(ux | sy);
}

double nan(const char *tagp) {
    (void)tagp;
    return ttos_u2d(UINT64_C(0x7ff8000000000000));
}

double fmin(double x, double y) {
    if (isnan(x)) {
        return y;
    }
    if (isnan(y)) {
        return x;
    }
    if (x == y) {
        return signbit(x) ? x : y;
    }
    return (x < y) ? x : y;
}

double fmax(double x, double y) {
    if (isnan(x)) {
        return y;
    }
    if (isnan(y)) {
        return x;
    }
    if (x == y) {
        return signbit(x) ? y : x;
    }
    return (x > y) ? x : y;
}

double fdim(double x, double y) {
    if (isnan(x)) {
        return x;
    }
    if (isnan(y)) {
        return y;
    }
    return (x > y) ? (x - y) : 0.0;
}

double sqrt(double x) {
    double r;
    __asm__ ("sqrtsd %1, %0" : "=x"(r) : "x"(x));
    return r;
}

float sqrtf(float x) {
    float r;
    __asm__ ("sqrtss %1, %0" : "=x"(r) : "x"(x));
    return r;
}

double frexp(double x, int *exp) {
    uint64_t ux = ttos_d2u(x);
    int e = (int)((ux >> 52) & 0x7ffU);

    if (e == 0) {
        if ((ux << 1) == 0) {
            *exp = 0;
            return x;
        }
        /* Subnormal: normalize by multiplying by 2^64 */
        x *= 0x1p64;
        ux = ttos_d2u(x);
        e = (int)((ux >> 52) & 0x7ffU) - 64;
    } else if (e == 0x7ff) {
        *exp = 0;
        return x;
    }

    *exp = e - 1022;
    ux = (ux & UINT64_C(0x800fffffffffffff)) | UINT64_C(0x3fe0000000000000);
    return ttos_u2d(ux);
}

double scalbn(double x, int n) {
    if (n > 1023) {
        x *= 0x1p1023;
        n -= 1023;
        if (n > 1023) {
            x *= 0x1p1023;
            n -= 1023;
            if (n > 1023) {
                n = 1023;
            }
        }
    } else if (n < -1022) {
        /* Multiply by 2^-969 to avoid double rounding on subnormal results */
        x *= 0x1p-969;
        n += 969;
        if (n < -1022) {
            x *= 0x1p-969;
            n += 969;
            if (n < -1022) {
                n = -1022;
            }
        }
    }
    return x * ttos_u2d((uint64_t)(0x3ff + n) << 52);
}

double ldexp(double x, int exp) {
    return scalbn(x, exp);
}

double modf(double x, double *iptr) {
    uint64_t ux = ttos_d2u(x);
    int e = (int)((ux >> 52) & 0x7ffU) - 1023;
    uint64_t sign = ux & UINT64_C(0x8000000000000000);

    if (e >= 52) {
        *iptr = x;
        if (e == 1024 && (ux << 12) != 0) {
            return x; /* NaN */
        }
        return ttos_u2d(sign);
    }
    if (e < 0) {
        *iptr = ttos_u2d(sign);
        return x;
    }

    uint64_t mask = UINT64_C(0x000fffffffffffff) >> e;
    if ((ux & mask) == 0) {
        *iptr = x;
        return ttos_u2d(sign);
    }
    double ix = ttos_u2d(ux & ~mask);
    *iptr = ix;
    return x - ix;
}

double nextafter(double x, double y) {
    if (isnan(x) || isnan(y)) {
        return x + y;
    }
    if (x == y) {
        return y;
    }
    uint64_t ux = ttos_d2u(x);
    uint64_t ax = ux & UINT64_C(0x7fffffffffffffff);

    if (ax == 0) {
        return ttos_u2d((y < 0.0 ? UINT64_C(0x8000000000000000) : UINT64_C(0)) | UINT64_C(1));
    }
    if ((x > 0.0 && y > x) || (x < 0.0 && y < x)) {
        ux++;
    } else {
        ux--;
    }
    return ttos_u2d(ux);
}

int ilogb(double x) {
    uint64_t ux = ttos_d2u(x);
    int e = (int)((ux >> 52) & 0x7ffU);
    uint64_t frac = ux & UINT64_C(0x000fffffffffffff);

    if (e == 0) {
        if (frac == 0) {
            return FP_ILOGB0;
        }
        int exp = -1022;
        while ((frac & UINT64_C(0x0010000000000000)) == 0) {
            frac <<= 1;
            exp--;
        }
        return exp;
    }
    if (e == 0x7ff) {
        return (frac != 0) ? FP_ILOGBNAN : INT_MAX;
    }
    return e - 1023;
}

double logb(double x) {
    if (isnan(x)) {
        return x;
    }
    if (isinf(x)) {
        return (double)INFINITY;
    }
    if (x == 0.0) {
        return -(double)INFINITY;
    }
    return (double)ilogb(x);
}
