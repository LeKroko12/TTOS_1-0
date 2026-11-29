/*
 * TTOS 1.0 - libm exact remainder functions (spec 10.6)
 *
 * Implements: fmod, remainder.
 */
#include "libm_internal.h"

double fmod(double x, double y) {
    uint64_t ux = ttos_d2u(x);
    uint64_t uy = ttos_d2u(y);
    int ex = (int)((ux >> 52) & 0x7ffU);
    int ey = (int)((uy >> 52) & 0x7ffU);
    uint64_t sx = ux & UINT64_C(0x8000000000000000);

    if ((uy << 1) == 0 || isnan(y) || ex == 0x7ff) {
        return (x * y) / (x * y);
    }
    if ((ux << 1) <= (uy << 1)) {
        if ((ux << 1) == (uy << 1)) {
            return ttos_u2d(sx);
        }
        return x;
    }

    /* Normalize x and y significands to have bit 52 set */
    if (ex == 0) {
        uint64_t m = ux << 12;
        while ((m >> 63) == 0) {
            m <<= 1;
            --ex;
        }
        ux = m >> 11;
    } else {
        ux = (ux & UINT64_C(0x000fffffffffffff)) | UINT64_C(0x0010000000000000);
    }

    if (ey == 0) {
        uint64_t m = uy << 12;
        while ((m >> 63) == 0) {
            m <<= 1;
            --ey;
        }
        uy = m >> 11;
    } else {
        uy = (uy & UINT64_C(0x000fffffffffffff)) | UINT64_C(0x0010000000000000);
    }

    /* Exact binary long division */
    for (; ex > ey; --ex) {
        uint64_t diff = ux - uy;
        if ((diff >> 63) == 0) {
            if (diff == 0) {
                return ttos_u2d(sx);
            }
            ux = diff;
        }
        ux <<= 1;
    }
    {
        uint64_t diff = ux - uy;
        if ((diff >> 63) == 0) {
            if (diff == 0) {
                return ttos_u2d(sx);
            }
            ux = diff;
        }
    }

    /* Re-normalize result */
    while (ux < UINT64_C(0x0010000000000000)) {
        ux <<= 1;
        --ex;
    }

    if (ex > 0) {
        ux = (ux - UINT64_C(0x0010000000000000)) | ((uint64_t)ex << 52);
    } else {
        ux >>= (1 - ex);
    }
    return ttos_u2d(ux | sx);
}

double remainder(double x, double y) {
    if (isnan(x) || isnan(y) || isinf(x) || y == 0.0) {
        return (x * y) / (x * y);
    }
    if (isinf(y)) {
        return x;
    }

    int sx = signbit(x) ? 1 : 0;
    double ax = fabs(x);
    double ay = fabs(y);

    if (ay < 0x1p1023) {
        ax = fmod(ax, ay + ay);
    }
    if (ax == ay) {
        return sx ? -0.0 : 0.0;
    }

    if (ay < 0x1p-1021) {
        if (ax + ax > ay) {
            ax -= ay;
            if (ax + ax >= ay) {
                ax -= ay;
            }
        }
    } else {
        double y_half = 0.5 * ay;
        if (ax > y_half) {
            ax -= ay;
            if (ax >= y_half) {
                ax -= ay;
            }
        }
    }

    if (ax == 0.0) {
        return sx ? -0.0 : 0.0;
    }
    return sx ? -ax : ax;
}

float fmodf(float x, float y) {
    uint32_t ux = ttos_f2u(x);
    uint32_t uy = ttos_f2u(y);
    int ex = (int)((ux >> 23) & 0xffU);
    int ey = (int)((uy >> 23) & 0xffU);
    uint32_t sx = ux & 0x80000000U;

    if ((uy << 1) == 0 || isnan(y) || ex == 0xff) {
        return (x * y) / (x * y);
    }
    if ((ux << 1) <= (uy << 1)) {
        if ((ux << 1) == (uy << 1)) {
            return ttos_u2f(sx);
        }
        return x;
    }

    /* Normalize x and y significands to have bit 23 set */
    if (ex == 0) {
        uint32_t m = ux << 9;
        while ((m >> 31) == 0) {
            m <<= 1;
            --ex;
        }
        ux = m >> 8;
    } else {
        ux = (ux & 0x007fffffU) | 0x00800000U;
    }

    if (ey == 0) {
        uint32_t m = uy << 9;
        while ((m >> 31) == 0) {
            m <<= 1;
            --ey;
        }
        uy = m >> 8;
    } else {
        uy = (uy & 0x007fffffU) | 0x00800000U;
    }

    /* Exact binary long division */
    for (; ex > ey; --ex) {
        uint32_t diff = ux - uy;
        if ((diff >> 31) == 0) {
            if (diff == 0) {
                return ttos_u2f(sx);
            }
            ux = diff;
        }
        ux <<= 1;
    }
    {
        uint32_t diff = ux - uy;
        if ((diff >> 31) == 0) {
            if (diff == 0) {
                return ttos_u2f(sx);
            }
            ux = diff;
        }
    }

    /* Re-normalize result */
    while (ux < 0x00800000U) {
        ux <<= 1;
        --ex;
    }

    if (ex > 0) {
        ux = (ux - 0x00800000U) | ((uint32_t)ex << 23);
    } else {
        ux >>= (1 - ex);
    }
    return ttos_u2f(ux | sx);
}
