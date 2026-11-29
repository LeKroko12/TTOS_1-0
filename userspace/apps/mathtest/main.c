/*
 * TTOS 1.0 - /bin/mathtest: libm accuracy & C99 Annex F reference test suite
 *
 * Spec rev 5 section 10.6, 13.3. Owner: rust_drivers.
 * Verifies exact functions and special values bit-for-bit, and all remaining
 * functions within relative tolerance 1e-15 across 160+ reference cases.
 */
#include <limits.h>
#include "ttos.h"
#include "math.h"

/* Prevent compile-time constant folding of math calls under -O2 */
static double vd(double x) {
    volatile double v = x;
    return v;
}

static float vf(float x) {
    volatile float v = x;
    return v;
}

static uint64_t d2u(double x) {
    union { double d; uint64_t u; } v;
    v.d = x;
    return v.u;
}

static uint32_t f2u(float x) {
    union { float f; uint32_t u; } v;
    v.f = x;
    return v.u;
}

static int g_case = 0;
static int g_first_fail = 0;

static void record_result(const char *name, int ok) {
    ++g_case;
    if (!ok) {
        printf("mathtest %d FAIL %s\n", g_case, name);
        if (g_first_fail == 0) {
            g_first_fail = g_case;
        }
    }
}

static void check_cond(const char *name, int cond) {
    record_result(name, cond != 0);
}

static void check_exact_d(const char *name, double got, double expected) {
    record_result(name, d2u(got) == d2u(expected));
}

static void check_exact_bits_d(const char *name, double got, uint64_t expected_bits) {
    record_result(name, d2u(got) == expected_bits);
}

static void check_exact_f(const char *name, float got, float expected) {
    record_result(name, f2u(got) == f2u(expected));
}

static void check_exact_bits_f(const char *name, float got, uint32_t expected_bits) {
    record_result(name, f2u(got) == expected_bits);
}

static void check_nan_d(const char *name, double got) {
    record_result(name, isnan(got) != 0);
}

static void check_nan_f(const char *name, float got) {
    record_result(name, isnan(got) != 0);
}

static void check_rel_d(const char *name, double got, double expected) {
    if (isnan(got) || isinf(got)) {
        record_result(name, 0);
        return;
    }
    double diff = fabs(got - expected);
    double scale = fabs(expected);
    double tol = (scale > 0.0) ? (1e-15 * scale) : 1e-15;
    record_result(name, diff <= tol);
}

int main(void) {
    const double pos_zero = vd(0.0);
    const double neg_zero = vd(-0.0);
    const double pos_inf  = vd((double)INFINITY);
    const double neg_inf  = vd(-(double)INFINITY);
    const double qnan     = vd((double)NAN);

    /* ---- 1. Classification macros and constants (cases 1-10) ------------ */
    check_cond("macro_isnan",        isnan(qnan) && !isnan(pos_zero) && !isnan(pos_inf));
    check_cond("macro_isinf",        isinf(pos_inf) && isinf(neg_inf) && !isinf(qnan) && !isinf(vd(1.0)));
    check_cond("macro_isfinite",     isfinite(vd(42.0)) && isfinite(neg_zero) && !isfinite(pos_inf) && !isfinite(qnan));
    check_cond("macro_signbit",      signbit(neg_zero) && signbit(neg_inf) && !signbit(pos_zero) && !signbit(pos_inf));
    check_cond("macro_isnormal",     isnormal(vd(1.0)) && !isnormal(pos_zero) && !isnormal(vd(1e-320)) && !isnormal(pos_inf));
    check_cond("macro_fpclassify",   fpclassify(qnan) == FP_NAN && fpclassify(pos_inf) == FP_INFINITE &&
                                     fpclassify(neg_zero) == FP_ZERO && fpclassify(vd(1e-320)) == FP_SUBNORMAL &&
                                     fpclassify(vd(1.5)) == FP_NORMAL);
    check_cond("macro_huge_val",     isinf(vd(HUGE_VAL)) && !signbit(vd(HUGE_VAL)));
    check_cond("macro_constants",    fabs(vd(M_PI) - 2.0 * vd(M_PI_2)) < 1e-15 &&
                                     fabs(vd(M_SQRT2) * vd(M_SQRT1_2) - 1.0) < 1e-15 &&
                                     fabs(vd(M_LOG2E) * vd(M_LN2) - 1.0) < 1e-15 &&
                                     fabs(vd(M_LOG10E) * vd(M_LN10) - 1.0) < 1e-15 &&
                                     fabs(vd(M_1_PI) * vd(M_PI) - 1.0) < 1e-15 &&
                                     fabs(vd(M_2_PI) * vd(M_PI_2) - 1.0) < 1e-15 &&
                                     fabs(vd(M_E) - 2.7182818284590452354) < 1e-15 &&
                                     fabs(vd(M_PI_4) * 4.0 - vd(M_PI)) < 1e-15 &&
                                     fabs(vd(M_2_SQRTPI) - 1.1283791670955125739) < 1e-15);

    /* ---- 2. Exact basic & bit-level double functions (cases 9-37) ------- */
    check_exact_d("fabs_neg",        fabs(vd(-3.5)), 3.5);
    check_exact_d("fabs_neg_zero",   fabs(neg_zero), pos_zero);
    check_exact_d("fabs_neg_inf",    fabs(neg_inf), pos_inf);
    check_exact_d("copysign_neg0",   copysign(vd(2.5), neg_zero), -2.5);
    check_exact_d("copysign_pos0",   copysign(vd(-2.5), pos_zero), 2.5);
    check_nan_d  ("nan_empty",       nan(""));
    check_exact_d("fmin_basic",      fmin(vd(3.0), vd(-2.0)), -2.0);
    check_exact_d("fmin_nan",        fmin(qnan, vd(4.0)), 4.0);
    check_exact_d("fmin_signed0",    fmin(pos_zero, neg_zero), neg_zero);
    check_exact_d("fmax_nan",        fmax(vd(4.0), qnan), 4.0);
    check_exact_d("fmax_signed0",    fmax(neg_zero, pos_zero), pos_zero);
    check_exact_d("fdim_pos",        fdim(vd(5.5), vd(2.0)), 3.5);
    check_exact_d("fdim_zero",       fdim(vd(2.0), vd(5.5)), pos_zero);
    check_nan_d  ("fdim_nan",        fdim(qnan, vd(1.0)));

    check_exact_bits_d("sqrt_2",     sqrt(vd(2.0)), UINT64_C(0x3ff6a09e667f3bcd));
    check_exact_d("sqrt_neg0",       sqrt(neg_zero), neg_zero);
    check_exact_d("sqrt_inf",        sqrt(pos_inf), pos_inf);
    check_nan_d  ("sqrt_neg",        sqrt(vd(-1.0)));

    check_exact_d("floor_pos",       floor(vd(2.75)), 2.0);
    check_exact_d("floor_neg",       floor(vd(-2.25)), -3.0);
    check_exact_d("floor_neg0",      floor(neg_zero), neg_zero);
    check_exact_d("ceil_pos",        ceil(vd(2.25)), 3.0);
    check_exact_d("ceil_neg",        ceil(vd(-2.75)), -2.0);
    check_exact_d("ceil_neg_half",   ceil(vd(-0.5)), neg_zero);
    check_exact_d("trunc_pos",       trunc(vd(2.9)), 2.0);
    check_exact_d("trunc_neg",       trunc(vd(-2.9)), -2.0);
    check_exact_d("trunc_neg_frac",  trunc(vd(-0.9)), neg_zero);
    check_exact_d("round_half_pos",  round(vd(2.5)), 3.0);
    check_exact_d("round_half_neg",  round(vd(-2.5)), -3.0);
    check_exact_d("round_below_half",round(vd(0.49999999999999994)), pos_zero);
    check_cond   ("lround_vals",     lround(vd(2.5)) == 3L && lround(vd(-2.5)) == -3L);
    check_exact_d("rint_even",       rint(vd(2.5)), 2.0);
    check_cond   ("lrint_even",      lrint(vd(2.5)) == 2L && lrint(vd(3.5)) == 4L);
    check_exact_d("nearbyint_even",  nearbyint(vd(-2.5)), -2.0);

    check_exact_d("fmod_basic",      fmod(vd(5.5), vd(2.0)), 1.5);
    check_exact_d("fmod_neg",        fmod(vd(-5.5), vd(2.0)), -1.5);
    check_exact_d("fmod_zero",       fmod(vd(-4.0), vd(2.0)), neg_zero);
    check_nan_d  ("fmod_div0",       fmod(vd(1.0), pos_zero));
    check_exact_d("remainder_tie0",  remainder(vd(0.5), vd(1.0)), 0.5);
    check_exact_d("remainder_tie2",  remainder(vd(1.5), vd(1.0)), -0.5);
    check_exact_d("remainder_tie_n", remainder(vd(-1.5), vd(1.0)), 0.5);

    {
        int e = -99;
        double m = frexp(vd(12.0), &e);
        check_cond("frexp_normal", d2u(m) == d2u(0.75) && e == 4);
    }
    {
        int e = -99;
        double m = frexp(vd(0x1p-1050), &e);
        check_cond("frexp_subnormal", d2u(m) == d2u(0.5) && e == -1049);
    }
    check_exact_d("ldexp_normal",    ldexp(vd(0.75), 4), 12.0);
    check_exact_d("ldexp_subnormal", ldexp(vd(1.0), -1074), 0x1p-1074);
    check_exact_d("scalbn_scale",    scalbn(vd(1.5), -10), 0x1.8p-10);
    {
        double ip = 0.0;
        double fp = modf(vd(-3.75), &ip);
        check_cond("modf_neg", d2u(ip) == d2u(-3.0) && d2u(fp) == d2u(-0.75));
    }

    /* ---- 3. Exact single-precision float functions (cases 55-60) -------- */
    check_exact_bits_f("sqrtf_2",    sqrtf(vf(2.0f)), 0x3fb504f3U);
    check_exact_f("fabsf_neg",       fabsf(vf(-1.25f)), 1.25f);
    check_exact_f("fabsf_neg0",      fabsf(vf(-0.0f)), 0.0f);
    check_exact_f("floorf_neg",      floorf(vf(-1.25f)), -2.0f);
    check_exact_f("ceilf_pos",       ceilf(vf(1.25f)), 2.0f);
    check_exact_f("ceilf_neg_half",  ceilf(vf(-0.5f)), -0.0f);

    /* ---- 4. Power, root, exponential & logarithmic functions ------------ */
    check_rel_d  ("cbrt_27",         cbrt(vd(27.0)), 3.0);
    check_rel_d  ("cbrt_neg2",       cbrt(vd(-2.0)), -0x1.428a2f98d728ap+0);
    check_exact_d("cbrt_neg0",       cbrt(neg_zero), neg_zero);
    check_rel_d  ("hypot_3_4",       hypot(vd(3.0), vd(4.0)), 5.0);
    check_rel_d  ("hypot_large",     hypot(vd(1e200), vd(1e200)), 0x1.d8f9811335b57p+664);
    check_exact_d("hypot_inf_nan",   hypot(pos_inf, qnan), pos_inf);

    check_rel_d  ("pow_2_10",        pow(vd(2.0), vd(10.0)), 1024.0);
    check_rel_d  ("pow_3_4p5",       pow(vd(3.0), vd(4.5)), 0x1.18979c707e084p+7);
    check_rel_d  ("pow_compound",    pow(vd(1.0001), vd(10000.0)), 0x1.5bec34aabbfd3p+1);
    check_exact_d("pow_nan_0",       pow(qnan, pos_zero), 1.0);
    check_exact_d("pow_1_nan",       pow(vd(1.0), qnan), 1.0);
    check_exact_d("pow_neg1_inf",    pow(vd(-1.0), pos_inf), 1.0);
    check_exact_d("pow_neg0_neg3",   pow(neg_zero, vd(-3.0)), neg_inf);
    check_nan_d  ("pow_neg_frac",    pow(vd(-2.0), vd(0.5)));

    check_rel_d  ("exp_1",           exp(vd(1.0)), 0x1.5bf0a8b145769p+1);
    check_rel_d  ("exp_neg5",        exp(vd(-5.0)), 0x1.b993fe00d5376p-8);
    check_exact_d("exp_neg_inf",     exp(neg_inf), pos_zero);
    check_rel_d  ("exp2_3p5",        exp2(vd(3.5)), 0x1.6a09e667f3bcdp+3);
    check_rel_d  ("expm1_tiny",      expm1(vd(1e-8)), 0x1.5798ee3fdb763p-27);
    check_rel_d  ("expm1_neg0p5",    expm1(vd(-0.5)), -0x1.92e9a0720d3edp-2);
    check_exact_d("expm1_neg0",      expm1(neg_zero), neg_zero);
    check_exact_d("expm1_neg_inf",   expm1(neg_inf), -1.0);

    check_rel_d  ("log_e",           log(vd(M_E)), 1.0);
    check_rel_d  ("log_10",          log(vd(10.0)), 0x1.26bb1bbb55516p+1);
    check_exact_d("log_0",           log(pos_zero), neg_inf);
    check_nan_d  ("log_neg",         log(vd(-1.0)));
    check_exact_d("log2_1024",       log2(vd(1024.0)), 10.0);
    check_rel_d  ("log2_3",          log2(vd(3.0)), 0x1.95c01a39fbd68p+0);
    check_rel_d  ("log10_1000",      log10(vd(1000.0)), 3.0);
    check_rel_d  ("log10_2",         log10(vd(2.0)), 0x1.34413509f79ffp-2);
    check_rel_d  ("log1p_tiny",      log1p(vd(1e-8)), 0x1.5798ee0636111p-27);
    check_rel_d  ("log1p_neg0p5",    log1p(vd(-0.5)), -0x1.62e42fefa39efp-1);
    check_exact_d("log1p_neg1",      log1p(vd(-1.0)), neg_inf);

    /* ---- 5. Trigonometric & inverse trigonometric functions ------------- */
    check_exact_d("sin_neg0",        sin(neg_zero), neg_zero);
    check_rel_d  ("sin_pi_6",        sin(vd(M_PI / 6.0)), 0.5);
    check_rel_d  ("sin_1e20",        sin(vd(1e20)), -0x1.4a5e605fd6450p-1);
    check_nan_d  ("sin_inf",         sin(pos_inf));
    check_exact_d("cos_0",           cos(pos_zero), 1.0);
    check_rel_d  ("cos_pi_3",        cos(vd(M_PI / 3.0)), 0.5);
    check_rel_d  ("cos_1e20",        cos(vd(1e20)), 0x1.872720fc60d3dp-1);
    check_exact_d("tan_neg0",        tan(neg_zero), neg_zero);
    check_rel_d  ("tan_pi_4",        tan(vd(M_PI_4)), 1.0);
    check_rel_d  ("tan_1p2",         tan(vd(1.2)), 0x1.493c43acb164dp+1);

    check_rel_d  ("asin_0p5",        asin(vd(0.5)), 0x1.0c152382d7366p-1);
    check_rel_d  ("asin_neg0p9",     asin(vd(-0.9)), -0x1.1ea93705fa172p+0);
    check_nan_d  ("asin_oob",        asin(vd(1.5)));
    check_rel_d  ("acos_0p5",        acos(vd(0.5)), 0x1.0c152382d7366p+0);
    check_rel_d  ("acos_neg0p8",     acos(vd(-0.8)), 0x1.3fc176b7a8560p+1);
    check_exact_d("acos_1",          acos(vd(1.0)), pos_zero);
    check_rel_d  ("atan_1",          atan(vd(1.0)), 0x1.921fb54442d18p-1);
    check_rel_d  ("atan_2p5",        atan(vd(2.5)), 0x1.30b6d796a4da8p+0);
    check_rel_d  ("atan2_q2",        atan2(vd(1.0), vd(-1.0)), 0x1.2d97c7f3321d2p+1);
    check_rel_d  ("atan2_q3",        atan2(vd(-1.0), vd(-1.0)), -0x1.2d97c7f3321d2p+1);
    check_exact_d("atan2_neg0_neg1", atan2(neg_zero, vd(-1.0)), -M_PI);

    /* ---- 6. Hyperbolic & inverse hyperbolic functions ------------------- */
    check_rel_d  ("sinh_1",          sinh(vd(1.0)), 0x1.2cd9fc44eb982p+0);
    check_rel_d  ("sinh_neg0p2",     sinh(vd(-0.2)), -0x1.9c560cd35ef81p-3);
    check_exact_d("sinh_neg0",       sinh(neg_zero), neg_zero);
    check_rel_d  ("cosh_1",          cosh(vd(1.0)), 0x1.8b07551d9f550p+0);
    check_exact_d("cosh_neg_inf",    cosh(neg_inf), pos_inf);
    check_rel_d  ("tanh_0p5",        tanh(vd(0.5)), 0x1.d9353d7568af3p-2);
    check_exact_d("tanh_neg_inf",    tanh(neg_inf), -1.0);
    check_rel_d  ("asinh_1",         asinh(vd(1.0)), 0x1.c34366179d427p-1);
    check_rel_d  ("acosh_2",         acosh(vd(2.0)), 0x1.5124271980434p+0);
    check_nan_d  ("acosh_lt1",       acosh(vd(0.5)));
    check_rel_d  ("atanh_0p5",       atanh(vd(0.5)), 0x1.193ea7aad030bp-1);
    check_exact_d("atanh_1",         atanh(vd(1.0)), pos_inf);

    /* ---- 7. Error & gamma functions ------------------------------------- */
    check_rel_d  ("erf_0p5",         erf(vd(0.5)), 0x1.0a7ef5c18edd2p-1);
    check_rel_d  ("erf_1p5",         erf(vd(1.5)), 0x1.eea5557137ae0p-1);
    check_exact_d("erf_neg_inf",     erf(neg_inf), -1.0);
    check_rel_d  ("erfc_1p5",        erfc(vd(1.5)), 0x1.15aaa8ec85205p-5);
    check_rel_d  ("erfc_5",          erfc(vd(5.0)), 0x1.b0c1a759f773ap-40);
    check_exact_d("erfc_neg_inf",    erfc(neg_inf), 2.0);
    check_exact_d("erfc_pos_inf",    erfc(pos_inf), pos_zero);

    check_rel_d  ("tgamma_0p5",      tgamma(vd(0.5)), 0x1.c5bf891b4ef6ap+0);
    check_exact_d("tgamma_6",        tgamma(vd(6.0)), 120.0);
    check_rel_d  ("tgamma_neg1p5",   tgamma(vd(-1.5)), 0x1.2e7fb0bcdf4f1p+1);
    check_exact_d("tgamma_neg0",     tgamma(neg_zero), neg_inf);
    check_nan_d  ("tgamma_neg3",     tgamma(vd(-3.0)));
    check_nan_d  ("tgamma_neg_inf",  tgamma(neg_inf));

    check_rel_d  ("lgamma_0p5",      lgamma(vd(0.5)), 0x1.250d048e7a1bcp-1);
    check_rel_d  ("lgamma_10",       lgamma(vd(10.0)), 0x1.99a8921a7f7cfp+3);
    check_rel_d  ("lgamma_neg2p5",   lgamma(vd(-2.5)), -0x1.ccbf9f5ed0f16p-5);
    check_exact_d("lgamma_1",        lgamma(vd(1.0)), pos_zero);
    check_exact_d("lgamma_2",        lgamma(vd(2.0)), pos_zero);
    check_exact_d("lgamma_neg_inf",  lgamma(neg_inf), pos_inf);
    check_exact_d("lgamma_neg3",     lgamma(vd(-3.0)), pos_inf);

    /* ---- 8. M5c libm extensions (spec rev 5 section 10.6) --------------- */
    check_exact_bits_d("nextafter_1_up",   nextafter(vd(1.0), vd(2.0)), UINT64_C(0x3ff0000000000001));
    check_exact_bits_d("nextafter_1_dn",   nextafter(vd(1.0), pos_zero), UINT64_C(0x3fefffffffffffff));
    check_exact_bits_d("nextafter_0_pos",  nextafter(pos_zero, vd(1.0)), UINT64_C(0x0000000000000001));
    check_exact_d     ("nextafter_0_neg0", nextafter(pos_zero, neg_zero), neg_zero);
    check_exact_bits_d("nextafter_inf_dn", nextafter(pos_inf, pos_zero), UINT64_C(0x7fefffffffffffff));
    check_nan_d       ("nextafter_nan",    nextafter(qnan, vd(1.0)));

    /* fma: exact single-rounded (cancellation, overflow avoidance, subnormals, specials) */
    check_exact_d     ("fma_cancel_104",   fma(vd(1.0 + 0x1p-52), vd(1.0 + 0x1p-52), vd(-(1.0 + 0x1p-51))), 0x1p-104);
    check_exact_d     ("fma_no_dbl_rnd",   fma(vd(1.0 + 0x1p-52), vd(0x1p-53), vd(1.0)), 1.0 + 0x1p-52);
    check_exact_d     ("fma_tie_even",     fma(vd(1.0), vd(0x1p-53), vd(1.0)), 1.0);
    check_exact_bits_d("fma_no_ovf",       fma(vd(0x1.fffffffffffffp+1023), vd(2.0), vd(-0x1.fffffffffffffp+1023)),
                                           UINT64_C(0x7fefffffffffffff));
    check_exact_d     ("fma_subnorm_norm", fma(vd(0x0.fffffffffffffp-1022), vd(1.0), vd(0x1p-1074)), 0x1p-1022);
    check_exact_d     ("fma_exact_zero",   fma(vd(2.0), vd(3.0), vd(-6.0)), pos_zero);
    check_exact_d     ("fma_neg0_neg0",    fma(neg_zero, vd(1.0), neg_zero), neg_zero);
    check_exact_d     ("fma_z_inf",        fma(vd(1.0), vd(2.0), pos_inf), pos_inf);
    check_nan_d       ("fma_0_inf",        fma(pos_zero, pos_inf, vd(1.0)));
    check_nan_d       ("fma_inf_sub_inf",  fma(pos_inf, vd(2.0), neg_inf));

    /* llrint & llround */
    check_cond        ("llrint_even",      llrint(vd(2.5)) == 2LL && llrint(vd(3.5)) == 4LL && llrint(vd(-2.5)) == -2LL);
    check_cond        ("llrint_large",     llrint(vd(1000000000000000.5)) == 1000000000000000LL);
    check_cond        ("llround_ties",     llround(vd(2.5)) == 3LL && llround(vd(-2.5)) == -3LL &&
                                           llround(vd(0.49999999999999994)) == 0LL);
    check_cond        ("llround_large",    llround(vd(1000000000000000.5)) == 1000000000000001LL);
    check_cond        ("llround_specials", llround(qnan) == LLONG_MIN && llround(pos_inf) == LLONG_MAX &&
                                           llround(neg_inf) == LLONG_MIN);

    /* ilogb & logb */
    check_cond        ("ilogb_normal",     ilogb(vd(1.0)) == 0 && ilogb(vd(-8.5)) == 3 && ilogb(vd(0.5)) == -1);
    check_cond        ("ilogb_subnormal",  ilogb(vd(0x1p-1074)) == -1074 && ilogb(vd(0x0.fffffffffffffp-1022)) == -1023);
    check_cond        ("ilogb_specials",   ilogb(pos_zero) == FP_ILOGB0 && ilogb(neg_zero) == FP_ILOGB0 &&
                                           ilogb(pos_inf) == INT_MAX && ilogb(neg_inf) == INT_MAX &&
                                           ilogb(qnan) == FP_ILOGBNAN);
    check_exact_d     ("logb_normal",      logb(vd(-8.5)), 3.0);
    check_exact_d     ("logb_subnormal",   logb(vd(0x1p-1074)), -1074.0);
    check_exact_d     ("logb_zero",        logb(neg_zero), neg_inf);
    check_exact_d     ("logb_neg_inf",     logb(neg_inf), pos_inf);
    check_nan_d       ("logb_nan",         logb(qnan));

    /* Single-precision float extensions: truncf, roundf, fmodf (all exact) */
    check_exact_f     ("truncf_pos",       truncf(vf(2.9f)), 2.0f);
    check_exact_f     ("truncf_neg_frac",  truncf(vf(-0.75f)), -0.0f);
    check_nan_f       ("truncf_nan",       truncf(vf(NAN)));
    check_exact_f     ("roundf_half_pos",  roundf(vf(2.5f)), 3.0f);
    check_exact_f     ("roundf_half_neg",  roundf(vf(-2.5f)), -3.0f);
    check_exact_f     ("roundf_below_half",roundf(vf(0x1.fffffep-2f)), 0.0f);
    check_exact_f     ("roundf_neg_inf",   roundf(vf(-INFINITY)), -INFINITY);
    check_exact_f     ("fmodf_basic",      fmodf(vf(5.5f), vf(2.0f)), 1.5f);
    check_exact_f     ("fmodf_neg_zero",   fmodf(vf(-4.0f), vf(2.0f)), -0.0f);
    check_nan_f       ("fmodf_div0",       fmodf(vf(1.0f), vf(0.0f)));

    if (g_first_fail == 0) {
        printf("mathtest ok %d\n", g_case);
    }
    return g_first_fail;
}
