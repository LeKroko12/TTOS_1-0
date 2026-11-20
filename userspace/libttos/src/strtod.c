/* TTOS 1.0 - libttos exact strtod / strtof / atof (spec rev 4 §10.5)
 *
 * Supports:
 *   - decimal floating-point with optional exponent ([eE][+-]?digits)
 *   - hexadecimal floating-point (0x/0X with optional binary exponent [pP][+-]?digits)
 *   - case-insensitive inf / infinity / nan / nan(...)
 *   - correctly rounded (<= 0.5 ULP) via exact base-2^32 big-integer arithmetic
 *   - errno = ERANGE on overflow (returns +/-INFINITY) and underflow to 0
 */

#include <ctype.h>
#include <errno.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* ---- IEEE-754 bit packing --------------------------------------------------- */

static double bits_to_double(uint64_t u) {
    union {
        uint64_t u;
        double d;
    } v;
    v.u = u;
    return v.d;
}

static float bits_to_float(uint32_t u) {
    union {
        uint32_t u;
        float f;
    } v;
    v.u = u;
    return v.f;
}

/* ---- exact unsigned big integer (base 2^32) --------------------------------- */

#define BI_MAX_WORDS 128

typedef struct {
    uint32_t w[BI_MAX_WORDS];
    int len; /* number of active words, top word != 0 when len > 0 */
} bigint_t;

static void bi_zero(bigint_t* a) {
    a->len = 0;
}

static void bi_set_u64(bigint_t* a, uint64_t v) {
    if (v == 0) {
        a->len = 0;
        return;
    }
    a->w[0] = (uint32_t)v;
    if (v >> 32) {
        a->w[1] = (uint32_t)(v >> 32);
        a->len = 2;
    } else {
        a->len = 1;
    }
}

static void bi_trim(bigint_t* a) {
    while (a->len > 0 && a->w[a->len - 1] == 0) {
        --a->len;
    }
}

static void bi_mul_add(bigint_t* a, uint32_t mul, uint32_t add) {
    uint64_t carry = add;
    for (int i = 0; i < a->len; ++i) {
        uint64_t t = (uint64_t)a->w[i] * mul + carry;
        a->w[i] = (uint32_t)t;
        carry = t >> 32;
    }
    while (carry != 0 && a->len < BI_MAX_WORDS) {
        a->w[a->len++] = (uint32_t)carry;
        carry >>= 32;
    }
}

static void bi_mul_pow5(bigint_t* a, int exp5) {
    static const uint32_t p5[14] = {
        1u, 5u, 25u, 125u, 625u, 3125u, 15625u, 78125u, 390625u, 1953125u,
        9765625u, 48828125u, 244140625u, 1220703125u
    };
    while (exp5 > 0) {
        int k = exp5 > 13 ? 13 : exp5;
        bi_mul_add(a, p5[k], 0);
        exp5 -= k;
    }
}

static void bi_shl(bigint_t* a, int bits) {
    if (a->len == 0 || bits <= 0) {
        return;
    }
    int word_shift = bits / 32;
    int bit_shift = bits % 32;
    if (word_shift > 0) {
        int new_len = a->len + word_shift;
        if (new_len > BI_MAX_WORDS) {
            new_len = BI_MAX_WORDS;
        }
        for (int i = new_len - 1; i >= word_shift; --i) {
            a->w[i] = a->w[i - word_shift];
        }
        for (int i = 0; i < word_shift && i < BI_MAX_WORDS; ++i) {
            a->w[i] = 0;
        }
        a->len = new_len;
    }
    if (bit_shift > 0) {
        uint32_t carry = 0;
        for (int i = 0; i < a->len; ++i) {
            uint32_t next_carry = a->w[i] >> (32 - bit_shift);
            a->w[i] = (a->w[i] << bit_shift) | carry;
            carry = next_carry;
        }
        if (carry != 0 && a->len < BI_MAX_WORDS) {
            a->w[a->len++] = carry;
        }
    }
    bi_trim(a);
}

static int bi_bitlen(const bigint_t* a) {
    if (a->len == 0) {
        return 0;
    }
    uint32_t top = a->w[a->len - 1];
    int bits = (a->len - 1) * 32;
    while (top != 0) {
        top >>= 1;
        ++bits;
    }
    return bits;
}

static int bi_cmp(const bigint_t* a, const bigint_t* b) {
    if (a->len != b->len) {
        return a->len < b->len ? -1 : 1;
    }
    for (int i = a->len - 1; i >= 0; --i) {
        if (a->w[i] != b->w[i]) {
            return a->w[i] < b->w[i] ? -1 : 1;
        }
    }
    return 0;
}

/* Compares a against b << shift (shift >= 0) without mutating either operand. */
static int bi_cmp_shifted(const bigint_t* a, const bigint_t* b, int shift) {
    if (b->len == 0) {
        return a->len == 0 ? 0 : 1;
    }
    int alen = bi_bitlen(a);
    int blen = bi_bitlen(b) + shift;
    if (alen != blen) {
        return alen < blen ? -1 : 1;
    }
    int ws = shift / 32;
    int bs = shift % 32;
    int top_idx = a->len - 1;
    for (int i = top_idx; i >= 0; --i) {
        uint32_t av = a->w[i];
        uint32_t bv = 0;
        int bi_idx = i - ws;
        if (bi_idx >= 0 && bi_idx < b->len) {
            bv |= b->w[bi_idx] << bs;
        }
        if (bs != 0 && bi_idx - 1 >= 0 && bi_idx - 1 < b->len) {
            bv |= b->w[bi_idx - 1] >> (32 - bs);
        }
        if (av != bv) {
            return av < bv ? -1 : 1;
        }
    }
    return 0;
}

/* a -= b (requires a >= b) */
static void bi_sub(bigint_t* a, const bigint_t* b) {
    uint64_t borrow = 0;
    for (int i = 0; i < a->len; ++i) {
        uint64_t bv = (i < b->len) ? (uint64_t)b->w[i] : 0ULL;
        uint64_t av = (uint64_t)a->w[i];
        uint64_t sub = bv + borrow;
        if (av >= sub) {
            a->w[i] = (uint32_t)(av - sub);
            borrow = 0;
        } else {
            a->w[i] = (uint32_t)((1ULL << 32) + av - sub);
            borrow = 1;
        }
    }
    bi_trim(a);
}

/* Computes floor(a / b) where the exact quotient fits in <= 60 bits, leaving
 * the remainder in *a. */
static uint64_t bi_div_small_q(bigint_t* a, const bigint_t* b) {
    int cmp = bi_cmp(a, b);
    if (cmp < 0) {
        return 0;
    }
    int shift = bi_bitlen(a) - bi_bitlen(b);
    if (shift < 0) {
        return 0;
    }
    bigint_t d = *b;
    bi_shl(&d, shift);
    uint64_t q = 0;
    for (int bit = shift; bit >= 0; --bit) {
        if (bi_cmp(a, &d) >= 0) {
            bi_sub(a, &d);
            q |= (1ULL << bit);
        }
        /* d >>= 1 */
        uint32_t carry = 0;
        for (int i = d.len - 1; i >= 0; --i) {
            uint32_t next_carry = (d.w[i] & 1u) << 31;
            d.w[i] = (d.w[i] >> 1) | carry;
            carry = next_carry;
        }
        bi_trim(&d);
    }
    return q;
}

/* ---- helper: case-insensitive prefix match ---------------------------------- */

static int match_ci(const char* p, const char* word) {
    while (*word) {
        if (tolower((unsigned char)*p) != *word) {
            return 0;
        }
        ++p;
        ++word;
    }
    return 1;
}

static int hex_val(int c) {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

/* ---- IEEE-754 packing for double (prec=53) or float (prec=24) --------------- */

typedef struct {
    int prec;
    int min_exp;
    int max_exp;
    int bias;
} fp_fmt_t;

static const fp_fmt_t FMT_DOUBLE = { 53, -1022, 1023, 1023 };
static const fp_fmt_t FMT_FLOAT  = { 24,  -126,  127,  127 };

/* Packs (sig * 2^exp2) with exact round-to-nearest-even into raw IEEE bits.
 * `extra_sticky` is 1 if exact value > sig * 2^exp2 (strictly above). */
static uint64_t round_binary_sig(uint64_t sig, int64_t exp2, int extra_sticky,
                                 int neg, const fp_fmt_t* fmt) {
    uint64_t sign_bit = neg ? (1ULL << (fmt->prec == 53 ? 63 : 31)) : 0ULL;
    uint64_t inf_bits = sign_bit | ((uint64_t)((1 << (fmt->prec == 53 ? 11 : 8)) - 1) << (fmt->prec - 1));

    if (sig == 0) {
        return sign_bit;
    }

    /* Normalize sig so MSB is at bit 63 (track value = sig * 2^exp2). */
    int lz = __builtin_clzll(sig);
    sig <<= lz;
    exp2 -= lz;

    /* Value = (sig / 2^63) * 2^(exp2 + 63); binary exponent e = exp2 + 63. */
    int64_t e = exp2 + 63;
    int shift_right = 64 - fmt->prec; /* normal: keep top `prec` bits */

    if (e < fmt->min_exp) {
        int64_t sub = (int64_t)fmt->min_exp - e;
        if (sub > fmt->prec + 2) {
            errno = ERANGE;
            return sign_bit;
        }
        shift_right += (int)sub;
        e = fmt->min_exp - 1;
    }

    uint64_t q;
    int half = 0;
    int sticky = extra_sticky;
    if (shift_right >= 64) {
        q = 0;
        if (shift_right == 64) {
            half = (int)(sig >> 63);
            sticky |= ((sig & ((1ULL << 63) - 1u)) != 0);
        } else {
            sticky = 1;
        }
    } else {
        q = sig >> shift_right;
        uint64_t rem = sig & ((1ULL << shift_right) - 1u);
        uint64_t mid = 1ULL << (shift_right - 1);
        half = (rem >= mid);
        sticky |= ((rem & (mid - 1u)) != 0);
    }

    if (half && (sticky || (q & 1u))) {
        ++q;
    }

    if (e < fmt->min_exp) {
        if (q == (1ULL << (fmt->prec - 1))) {
            /* Rounded up to smallest normal. */
            return sign_bit | (1ULL << (fmt->prec - 1));
        }
        if (q == 0) {
            errno = ERANGE;
            return sign_bit;
        }
        return sign_bit | q;
    }

    if (q == (1ULL << fmt->prec)) {
        q >>= 1;
        ++e;
    }
    if (e > fmt->max_exp) {
        errno = ERANGE;
        return inf_bits;
    }

    uint64_t exp_bits = (uint64_t)(e + fmt->bias);
    uint64_t mant = q & ((1ULL << (fmt->prec - 1)) - 1u);
    return sign_bit | (exp_bits << (fmt->prec - 1)) | mant;
}

/* Exact conversion of (num / den) * 2^shift using round-to-nearest-even. */
static uint64_t round_rational(bigint_t* num, bigint_t* den, int shift,
                               int neg, const fp_fmt_t* fmt) {
    uint64_t sign_bit = neg ? (1ULL << (fmt->prec == 53 ? 63 : 31)) : 0ULL;
    uint64_t inf_bits = sign_bit | ((uint64_t)((1 << (fmt->prec == 53 ? 11 : 8)) - 1) << (fmt->prec - 1));

    int bn = bi_bitlen(num);
    int bd = bi_bitlen(den);
    int diff = bn - bd;
    int e = shift + diff;
    int cmp;
    if (diff >= 0) {
        cmp = bi_cmp_shifted(num, den, diff);
    } else {
        cmp = -bi_cmp_shifted(den, num, -diff);
    }
    if (cmp < 0) {
        --e;
    }

    if (e > fmt->max_exp) {
        errno = ERANGE;
        return inf_bits;
    }

    int subnormal = (e < fmt->min_exp);
    int lsb_exp = subnormal ? (fmt->min_exp - (fmt->prec - 1)) : (e - (fmt->prec - 1));
    if (e < lsb_exp - 1) {
        errno = ERANGE;
        return sign_bit;
    }

    int s = shift - lsb_exp;
    if (s > 0) {
        bi_shl(num, s);
    } else if (s < 0) {
        bi_shl(den, -s);
    }

    uint64_t q = bi_div_small_q(num, den);
    /* Compare 2 * remainder (in num) against den for round-to-nearest-even. */
    bi_shl(num, 1);
    int rcmp = bi_cmp(num, den);
    if (rcmp > 0 || (rcmp == 0 && (q & 1u))) {
        ++q;
    }

    if (subnormal) {
        if (q == (1ULL << (fmt->prec - 1))) {
            return sign_bit | (1ULL << (fmt->prec - 1));
        }
        if (q == 0) {
            errno = ERANGE;
            return sign_bit;
        }
        return sign_bit | q;
    }

    if (q == (1ULL << fmt->prec)) {
        q >>= 1;
        ++e;
    }
    if (e > fmt->max_exp) {
        errno = ERANGE;
        return inf_bits;
    }

    uint64_t exp_bits = (uint64_t)(e + fmt->bias);
    uint64_t mant = q & ((1ULL << (fmt->prec - 1)) - 1u);
    return sign_bit | (exp_bits << (fmt->prec - 1)) | mant;
}

/* ---- unified parser --------------------------------------------------------- */

#define MAX_SIG_DIGITS 770

static uint64_t parse_fp_bits(const char* s, char** end, const fp_fmt_t* fmt) {
    const char* p = s;
    while (isspace((unsigned char)*p)) {
        ++p;
    }

    int neg = 0;
    if (*p == '-') {
        neg = 1;
        ++p;
    } else if (*p == '+') {
        ++p;
    }

    uint64_t sign_bit = neg ? (1ULL << (fmt->prec == 53 ? 63 : 31)) : 0ULL;
    uint64_t inf_bits = sign_bit | ((uint64_t)((1 << (fmt->prec == 53 ? 11 : 8)) - 1) << (fmt->prec - 1));
    uint64_t nan_bits = sign_bit | (fmt->prec == 53 ? 0x7FF8000000000000ULL : 0x7FC00000ULL);

    /* inf / infinity */
    if (match_ci(p, "infinity")) {
        if (end) {
            *end = (char*)(p + 8);
        }
        return inf_bits;
    }
    if (match_ci(p, "inf")) {
        if (end) {
            *end = (char*)(p + 3);
        }
        return inf_bits;
    }

    /* nan / nan(n-char-sequence) */
    if (match_ci(p, "nan")) {
        p += 3;
        if (*p == '(') {
            const char* q = p + 1;
            while (isalnum((unsigned char)*q) || *q == '_') {
                ++q;
            }
            if (*q == ')') {
                p = q + 1;
            }
        }
        if (end) {
            *end = (char*)p;
        }
        return nan_bits;
    }

    /* Hexadecimal floating-point: 0x... [pP][+-]?digits */
    if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) {
        const char* hp = p + 2;
        uint64_t sig = 0;
        int sig_bits = 0;
        int sticky = 0;
        int seen_digit = 0;
        int seen_dot = 0;
        int64_t frac_hex = 0;
        int64_t extra_int_hex = 0;

        for (;;) {
            if (*hp == '.' && !seen_dot) {
                seen_dot = 1;
                ++hp;
                continue;
            }
            int d = hex_val((unsigned char)*hp);
            if (d < 0) {
                break;
            }
            seen_digit = 1;
            if (sig == 0 && d == 0) {
                if (seen_dot) {
                    ++frac_hex;
                }
            } else if (sig_bits <= 60) {
                sig = (sig << 4) | (uint64_t)d;
                sig_bits += 4;
                if (seen_dot) {
                    ++frac_hex;
                }
            } else {
                if (d != 0) {
                    sticky = 1;
                }
                if (!seen_dot) {
                    ++extra_int_hex;
                }
            }
            ++hp;
        }

        if (seen_digit) {
            int64_t exp2 = (extra_int_hex - frac_hex) * 4;
            if (*hp == 'p' || *hp == 'P') {
                const char* ep = hp + 1;
                int eneg = 0;
                if (*ep == '-') {
                    eneg = 1;
                    ++ep;
                } else if (*ep == '+') {
                    ++ep;
                }
                if (isdigit((unsigned char)*ep)) {
                    int64_t eval = 0;
                    while (isdigit((unsigned char)*ep)) {
                        if (eval < 10000000) {
                            eval = eval * 10 + (*ep - '0');
                        }
                        ++ep;
                    }
                    exp2 += eneg ? -eval : eval;
                    hp = ep;
                }
            }
            if (end) {
                *end = (char*)hp;
            }
            if (sig == 0) {
                return sign_bit;
            }
            if (exp2 > 10000) {
                errno = ERANGE;
                return inf_bits;
            }
            if (exp2 < -10000) {
                errno = ERANGE;
                return sign_bit;
            }
            return round_binary_sig(sig, exp2, sticky, neg, fmt);
        }
        /* "0x" with no hex digits: fall through so decimal parses "0" and stops at 'x'. */
    }

    /* Decimal floating-point */
    char digits[MAX_SIG_DIGITS + 2];
    int ndig = 0;
    int sticky = 0;
    int seen_digit = 0;
    int seen_dot = 0;
    int64_t dec_pos = 0; /* exponent of the first stored digit + 1 */

    for (;;) {
        if (*p == '.' && !seen_dot) {
            seen_dot = 1;
            ++p;
            continue;
        }
        if (!isdigit((unsigned char)*p)) {
            break;
        }
        seen_digit = 1;
        char ch = *p++;
        if (ndig == 0 && ch == '0') {
            if (seen_dot) {
                --dec_pos;
            }
        } else {
            if (!seen_dot) {
                ++dec_pos;
            }
            if (ndig < MAX_SIG_DIGITS) {
                digits[ndig++] = ch;
            } else if (ch != '0') {
                sticky = 1;
            }
        }
    }

    if (!seen_digit) {
        if (end) {
            *end = (char*)s;
        }
        return 0ULL;
    }

    int64_t exp10_in = 0;
    if (*p == 'e' || *p == 'E') {
        const char* ep = p + 1;
        int eneg = 0;
        if (*ep == '-') {
            eneg = 1;
            ++ep;
        } else if (*ep == '+') {
            ++ep;
        }
        if (isdigit((unsigned char)*ep)) {
            int64_t eval = 0;
            while (isdigit((unsigned char)*ep)) {
                if (eval < 10000000) {
                    eval = eval * 10 + (*ep - '0');
                }
                ++ep;
            }
            exp10_in = eneg ? -eval : eval;
            p = ep;
        }
    }

    if (end) {
        *end = (char*)p;
    }

    if (ndig == 0) {
        return sign_bit;
    }

    /* Strip trailing zeros unless sticky is set. */
    if (!sticky) {
        while (ndig > 1 && digits[ndig - 1] == '0') {
            --ndig;
        }
    } else {
        /* Append a '1' so the rational value is strictly above any midpoint. */
        digits[ndig++] = '1';
    }

    /* Value = D * 10^e10, top digit is at 10^(top_exp). */
    int64_t top_exp = dec_pos - 1 + exp10_in;
    int64_t e10 = dec_pos - ndig + exp10_in;

    if (fmt->prec == 53) {
        if (top_exp > 309) {
            errno = ERANGE;
            return inf_bits;
        }
        if (top_exp < -326) {
            errno = ERANGE;
            return sign_bit;
        }
    } else {
        if (top_exp > 39) {
            errno = ERANGE;
            return inf_bits;
        }
        if (top_exp < -47) {
            errno = ERANGE;
            return sign_bit;
        }
    }

    /* Fast exact IEEE-754 path when both integer D and 10^|e10| are exact. */
    if (fmt->prec == 53 && ndig <= 15 && e10 >= -22 && e10 <= 22) {
        static const double pow10_exact[23] = {
            1e0,  1e1,  1e2,  1e3,  1e4,  1e5,  1e6,  1e7,
            1e8,  1e9,  1e10, 1e11, 1e12, 1e13, 1e14, 1e15,
            1e16, 1e17, 1e18, 1e19, 1e20, 1e21, 1e22
        };
        uint64_t iv = 0;
        for (int i = 0; i < ndig; ++i) {
            iv = iv * 10ULL + (uint64_t)(digits[i] - '0');
        }
        double val = (double)iv;
        if (e10 > 0) {
            val *= pow10_exact[e10];
        } else if (e10 < 0) {
            val /= pow10_exact[-e10];
        }
        union {
            double d;
            uint64_t u;
        } cv;
        cv.d = val;
        return cv.u | sign_bit;
    }

    /* General exact path: D * 10^e10 = (num / den) * 2^e10. */
    bigint_t num;
    bigint_t den;
    bi_zero(&num);
    int idx = 0;
    while (idx < ndig) {
        uint32_t chunk = 0;
        uint32_t mul = 1;
        for (int k = 0; k < 9 && idx < ndig; ++k, ++idx) {
            chunk = chunk * 10u + (uint32_t)(digits[idx] - '0');
            mul *= 10u;
        }
        bi_mul_add(&num, mul, chunk);
    }
    bi_set_u64(&den, 1ULL);

    if (e10 >= 0) {
        bi_mul_pow5(&num, (int)e10);
    } else {
        bi_mul_pow5(&den, (int)(-e10));
    }

    return round_rational(&num, &den, (int)e10, neg, fmt);
}

/* ---- public API ------------------------------------------------------------- */

double strtod(const char* s, char** end) {
    if (!s) {
        if (end) {
            *end = NULL;
        }
        return 0.0;
    }
    return bits_to_double(parse_fp_bits(s, end, &FMT_DOUBLE));
}

float strtof(const char* s, char** end) {
    if (!s) {
        if (end) {
            *end = NULL;
        }
        return 0.0f;
    }
    return bits_to_float((uint32_t)parse_fp_bits(s, end, &FMT_FLOAT));
}

double atof(const char* s) {
    return strtod(s, NULL);
}
