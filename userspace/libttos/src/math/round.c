/*
 * TTOS 1.0 - libm rounding functions (spec 10.6)
 *
 * Implements: floor, floorf, ceil, ceilf, trunc, round, lround,
 *             rint, lrint, nearbyint.
 */
#include "libm_internal.h"

double trunc(double x) {
    uint64_t ux = ttos_d2u(x);
    int e = (int)((ux >> 52) & 0x7ffU) - 1023;

    if (e >= 52) {
        return x;
    }
    if (e < 0) {
        return ttos_u2d(ux & UINT64_C(0x8000000000000000));
    }
    uint64_t mask = UINT64_C(0x000fffffffffffff) >> e;
    return ttos_u2d(ux & ~mask);
}

double floor(double x) {
    uint64_t ux = ttos_d2u(x);
    int e = (int)((ux >> 52) & 0x7ffU) - 1023;

    if (e >= 52) {
        return x;
    }
    if (e < 0) {
        if ((ux << 1) == 0) {
            return x; /* Preserve +-0.0 */
        }
        return (ux >> 63) ? -1.0 : 0.0;
    }
    uint64_t mask = UINT64_C(0x000fffffffffffff) >> e;
    if ((ux & mask) == 0) {
        return x;
    }
    if (ux >> 63) {
        ux += UINT64_C(0x0010000000000000) >> e;
    }
    return ttos_u2d(ux & ~mask);
}

double ceil(double x) {
    uint64_t ux = ttos_d2u(x);
    int e = (int)((ux >> 52) & 0x7ffU) - 1023;

    if (e >= 52) {
        return x;
    }
    if (e < 0) {
        if ((ux << 1) == 0) {
            return x; /* Preserve +-0.0 */
        }
        return (ux >> 63) ? -0.0 : 1.0;
    }
    uint64_t mask = UINT64_C(0x000fffffffffffff) >> e;
    if ((ux & mask) == 0) {
        return x;
    }
    if (!(ux >> 63)) {
        ux += UINT64_C(0x0010000000000000) >> e;
    }
    return ttos_u2d(ux & ~mask);
}

float floorf(float x) {
    uint32_t ux = ttos_f2u(x);
    int e = (int)((ux >> 23) & 0xffU) - 127;

    if (e >= 23) {
        return x;
    }
    if (e < 0) {
        if ((ux << 1) == 0) {
            return x;
        }
        return (ux >> 31) ? -1.0f : 0.0f;
    }
    uint32_t mask = 0x007fffffU >> e;
    if ((ux & mask) == 0) {
        return x;
    }
    if (ux >> 31) {
        ux += 0x00800000U >> e;
    }
    return ttos_u2f(ux & ~mask);
}

float ceilf(float x) {
    uint32_t ux = ttos_f2u(x);
    int e = (int)((ux >> 23) & 0xffU) - 127;

    if (e >= 23) {
        return x;
    }
    if (e < 0) {
        if ((ux << 1) == 0) {
            return x;
        }
        return (ux >> 31) ? -0.0f : 1.0f;
    }
    uint32_t mask = 0x007fffffU >> e;
    if ((ux & mask) == 0) {
        return x;
    }
    if (!(ux >> 31)) {
        ux += 0x00800000U >> e;
    }
    return ttos_u2f(ux & ~mask);
}

double round(double x) {
    uint64_t ux = ttos_d2u(x);
    uint64_t sign = ux & UINT64_C(0x8000000000000000);
    int e = (int)((ux >> 52) & 0x7ffU) - 1023;

    if (e >= 52) {
        return x;
    }
    if (e < -1) {
        return ttos_u2d(sign);
    }
    if (e == -1) {
        return ttos_u2d(sign | UINT64_C(0x3ff0000000000000));
    }
    uint64_t mask = UINT64_C(0x000fffffffffffff) >> e;
    ux += UINT64_C(0x0008000000000000) >> e;
    return ttos_u2d(ux & ~mask);
}

long lround(double x) {
    if (isnan(x)) {
        return LONG_MIN;
    }
    double r = round(x);
    if (r >= 0x1p63) {
        return LONG_MAX;
    }
    if (r <= -0x1p63) {
        return LONG_MIN;
    }
    return (long)r;
}

double rint(double x) {
    uint64_t ux = ttos_d2u(x);
    int s = (int)(ux >> 63);
    int e = (int)((ux >> 52) & 0x7ffU);

    if (e >= 0x3ff + 52) {
        return x;
    }
    /* Force SSE2 rounding in the active MXCSR rounding mode without folding */
    volatile double t;
    double y;
    if (s == 0) {
        t = x + 0x1p52;
        y = t - 0x1p52;
    } else {
        t = x - 0x1p52;
        y = t + 0x1p52;
    }
    if (y == 0.0) {
        return s ? -0.0 : 0.0;
    }
    return y;
}

long lrint(double x) {
    long r;
    __asm__ ("cvtsd2si %1, %0" : "=r"(r) : "x"(x));
    return r;
}

double nearbyint(double x) {
    uint32_t mxcsr = 0;
    __asm__ volatile ("stmxcsr %0" : "=m"(mxcsr));
    double r = rint(x);
    __asm__ volatile ("ldmxcsr %0" : : "m"(mxcsr));
    return r;
}

long long llround(double x) {
    if (isnan(x)) {
        return LLONG_MIN;
    }
    double r = round(x);
    if (r >= 0x1p63) {
        return LLONG_MAX;
    }
    if (r <= -0x1p63) {
        return LLONG_MIN;
    }
    return (long long)r;
}

long long llrint(double x) {
    long long r;
    __asm__ ("cvtsd2si %1, %0" : "=r"(r) : "x"(x));
    return r;
}

float truncf(float x) {
    uint32_t ux = ttos_f2u(x);
    int e = (int)((ux >> 23) & 0xffU) - 127;

    if (e >= 23) {
        return x;
    }
    if (e < 0) {
        return ttos_u2f(ux & 0x80000000U);
    }
    uint32_t mask = 0x007fffffU >> e;
    return ttos_u2f(ux & ~mask);
}

float roundf(float x) {
    uint32_t ux = ttos_f2u(x);
    uint32_t sign = ux & 0x80000000U;
    int e = (int)((ux >> 23) & 0xffU) - 127;

    if (e >= 23) {
        return x;
    }
    if (e < -1) {
        return ttos_u2f(sign);
    }
    if (e == -1) {
        return ttos_u2f(sign | 0x3f800000U);
    }
    uint32_t mask = 0x007fffffU >> e;
    ux += 0x00400000U >> e;
    return ttos_u2f(ux & ~mask);
}
