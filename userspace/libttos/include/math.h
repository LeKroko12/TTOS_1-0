/*
 * TTOS 1.0 - C11 standard math header (freestanding, SSE2 double/float)
 *
 * Spec rev 4 section 10.6. Owner: rust_drivers.
 * Does not include ttos.h and does not use long double.
 */
#ifndef _TTOS_MATH_H
#define _TTOS_MATH_H

#ifdef __cplusplus
extern "C" {
#endif

typedef float  float_t;
typedef double double_t;

#define HUGE_VAL         ((double)__builtin_huge_val())
#define HUGE_VALF        ((float)__builtin_huge_valf())
#define INFINITY         (__builtin_inff())
#define NAN              (__builtin_nanf(""))

#define FP_NAN           0
#define FP_INFINITE      1
#define FP_ZERO          2
#define FP_SUBNORMAL     3
#define FP_NORMAL        4

#define FP_ILOGB0        (-2147483647 - 1)
#define FP_ILOGBNAN      (-2147483647 - 1)

#define MATH_ERRNO       1
#define MATH_ERREXCEPT   2
#define math_errhandling MATH_ERREXCEPT

#define M_E              2.7182818284590452354
#define M_LOG2E          1.4426950408889634074
#define M_LOG10E         0.43429448190325182765
#define M_LN2            0.69314718055994530942
#define M_LN10           2.30258509299404568402
#define M_PI             3.14159265358979323846
#define M_PI_2           1.57079632679489661923
#define M_PI_4           0.78539816339744830962
#define M_1_PI           0.31830988618379067154
#define M_2_PI           0.63661977236758134308
#define M_2_SQRTPI       1.12837916709551257390
#define M_SQRT2          1.41421356237309504880
#define M_SQRT1_2        0.70710678118654752440

#define fpclassify(x)    __builtin_fpclassify(FP_NAN, FP_INFINITE, FP_NORMAL, FP_SUBNORMAL, FP_ZERO, (x))
#define isinf(x)         __builtin_isinf(x)
#define isnan(x)         __builtin_isnan(x)
#define isfinite(x)      __builtin_isfinite(x)
#define isnormal(x)      __builtin_isnormal(x)
#define signbit(x)       __builtin_signbit(x)

#define isgreater(x, y)      __builtin_isgreater((x), (y))
#define isgreaterequal(x, y) __builtin_isgreaterequal((x), (y))
#define isless(x, y)         __builtin_isless((x), (y))
#define islessequal(x, y)    __builtin_islessequal((x), (y))
#define islessgreater(x, y)  __builtin_islessgreater((x), (y))
#define isunordered(x, y)    __builtin_isunordered((x), (y))

/* Basic, rounding, and remainder operations (double) */
double    fabs(double x);
double    floor(double x);
double    ceil(double x);
double    trunc(double x);
double    round(double x);
long      lround(double x);
long long llround(double x);
double    rint(double x);
long      lrint(double x);
long long llrint(double x);
double    nearbyint(double x);
double    fmod(double x, double y);
double    remainder(double x, double y);
double    modf(double x, double *iptr);
double    frexp(double x, int *exp);
double    ldexp(double x, int exp);
double    scalbn(double x, int n);
double    copysign(double x, double y);
double    nan(const char *tagp);
double    fmin(double x, double y);
double    fmax(double x, double y);
double    fdim(double x, double y);
double    nextafter(double x, double y);
double    fma(double x, double y, double z);
int       ilogb(double x);
double    logb(double x);

/* Power, root, exponential, and logarithmic functions (double) */
double sqrt(double x);
double cbrt(double x);
double hypot(double x, double y);
double pow(double x, double y);
double exp(double x);
double exp2(double x);
double expm1(double x);
double log(double x);
double log2(double x);
double log10(double x);
double log1p(double x);

/* Trigonometric and inverse trigonometric functions (double) */
double sin(double x);
double cos(double x);
double tan(double x);
double asin(double x);
double acos(double x);
double atan(double x);
double atan2(double y, double x);

/* Hyperbolic and inverse hyperbolic functions (double) */
double sinh(double x);
double cosh(double x);
double tanh(double x);
double asinh(double x);
double acosh(double x);
double atanh(double x);

/* Error and gamma functions (double) */
double erf(double x);
double erfc(double x);
double tgamma(double x);
double lgamma(double x);

/* Single-precision functions (float) */
float  sqrtf(float x);
float  fabsf(float x);
float  floorf(float x);
float  ceilf(float x);
float  truncf(float x);
float  roundf(float x);
float  fmodf(float x, float y);

#ifdef __cplusplus
}
#endif

#endif /* _TTOS_MATH_H */
