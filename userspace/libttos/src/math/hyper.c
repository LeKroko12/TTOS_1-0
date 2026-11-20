/*
 * TTOS 1.0 - libm hyperbolic and inverse hyperbolic functions (spec 10.6)
 *
 * Implements: sinh, cosh, tanh, asinh, acosh, atanh.
 */
#include "libm_internal.h"

double sinh(double x) {
    if (isnan(x) || isinf(x) || x == 0.0) {
        return x;
    }

    double ax = fabs(x);
    double r;
    if (ax < 0x1p-28) {
        return x;
    }
    if (ax < 22.0) {
        double t = expm1(ax);
        if (ax < 1.0) {
            r = 0.5 * (2.0 * t - (t * t) / (t + 1.0));
        } else {
            r = 0.5 * (t + t / (t + 1.0));
        }
    } else if (ax < 709.7827128933840) {
        r = 0.5 * exp(ax);
    } else if (ax <= 710.4758600739439) {
        double w = exp(0.5 * ax);
        r = (0.5 * w) * w;
    } else {
        r = INFINITY;
    }
    return copysign(r, x);
}

double cosh(double x) {
    if (isnan(x)) {
        return x;
    }
    if (isinf(x)) {
        return INFINITY;
    }

    double ax = fabs(x);
    if (ax < 0x1p-28) {
        return 1.0;
    }
    if (ax < 0.34657359027997265) {
        double t = expm1(ax);
        double w = 1.0 + t;
        return 1.0 + (t * t) / (w + w);
    }
    if (ax < 22.0) {
        double t = exp(ax);
        return 0.5 * t + 0.5 / t;
    }
    if (ax < 709.7827128933840) {
        return 0.5 * exp(ax);
    }
    if (ax <= 710.4758600739439) {
        double w = exp(0.5 * ax);
        return (0.5 * w) * w;
    }
    return INFINITY;
}

double tanh(double x) {
    if (isnan(x) || x == 0.0) {
        return x;
    }
    if (isinf(x)) {
        return copysign(1.0, x);
    }

    double ax = fabs(x);
    if (ax < 0x1p-28) {
        return x;
    }
    double r;
    if (ax >= 22.0) {
        r = 1.0;
    } else if (ax >= 1.0) {
        double t = expm1(2.0 * ax);
        r = 1.0 - 2.0 / (t + 2.0);
    } else {
        double t = expm1(-2.0 * ax);
        r = -t / (t + 2.0);
    }
    return copysign(r, x);
}

double asinh(double x) {
    if (isnan(x) || isinf(x) || x == 0.0) {
        return x;
    }

    double ax = fabs(x);
    double r;
    if (ax < 0x1p-28) {
        return x;
    }
    if (ax < 2.0) {
        double t = ax * ax;
        r = log1p(ax + t / (1.0 + sqrt(1.0 + t)));
    } else if (ax < 0x1p28) {
        r = log(2.0 * ax + 1.0 / (ax + sqrt(ax * ax + 1.0)));
    } else {
        r = log(ax) + M_LN2;
    }
    return copysign(r, x);
}

double acosh(double x) {
    if (isnan(x)) {
        return x;
    }
    if (x < 1.0) {
        return NAN;
    }
    if (x == 1.0) {
        return 0.0;
    }
    if (isinf(x)) {
        return INFINITY;
    }

    if (x < 2.0) {
        double t = x - 1.0;
        return log1p(t + sqrt(2.0 * t + t * t));
    }
    if (x < 0x1p28) {
        return log(2.0 * x - 1.0 / (x + sqrt(x * x - 1.0)));
    }
    return log(x) + M_LN2;
}

double atanh(double x) {
    if (isnan(x) || x == 0.0) {
        return x;
    }
    double ax = fabs(x);
    if (ax > 1.0) {
        return NAN;
    }
    if (ax == 1.0) {
        return copysign(INFINITY, x);
    }
    if (ax < 0x1p-28) {
        return x;
    }

    double r;
    if (ax < 0.5) {
        r = 0.5 * log1p(2.0 * ax + (2.0 * ax * ax) / (1.0 - ax));
    } else {
        r = 0.5 * log1p((2.0 * ax) / (1.0 - ax));
    }
    return copysign(r, x);
}
