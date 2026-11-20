/* TTOS 1.0 - libttos stdio: streams and printf family (spec rev 4 §10.3, §10.5)
 *
 * stdout: fd 1, 256-byte line buffer (flushed on '\n', when full, by fflush,
 *         exit(), ttos_exit() and before ttos_readline() blocks).
 * stderr: fd 2, unbuffered.
 * Floating point conversions are exact: the binary double is expanded into
 * all of its decimal digits (base 1e9 big integer) and then rounded half
 * away from zero ("kaufmaennisch") to the requested number of digits.
 */

#include "ttos.h"
#include <stdio.h>
#include <string.h>
#include "libc_internal.h"

/* ---- streams ---------------------------------------------------------------- */

struct ttos_libc_file {
    int fd;
    int buffered;
    size_t pos;
    char buf[256];
};

static struct ttos_libc_file g_stdout_file = { TTOS_FD_STDOUT, 1, 0, { 0 } };
static struct ttos_libc_file g_stderr_file = { TTOS_FD_STDERR, 0, 0, { 0 } };

FILE* stdout = &g_stdout_file;
FILE* stderr = &g_stderr_file;

static int file_valid(const FILE* f) {
    return f == &g_stdout_file || f == &g_stderr_file;
}

static int fd_write_all(int fd, const char* data, size_t len) {
    size_t off = 0;
    while (off < len) {
        int64_t r = ttos_write(fd, data + off, len - off);
        if (r <= 0) {
            return -1;
        }
        off += (size_t)r;
    }
    return 0;
}

static int file_flush(FILE* f) {
    if (!f->buffered || f->pos == 0) {
        return 0;
    }
    size_t n = f->pos;
    f->pos = 0;
    return fd_write_all(f->fd, f->buf, n);
}

void __ttos_stdio_flush(void) {
    (void)file_flush(&g_stdout_file);
}

static int file_write(FILE* f, const char* data, size_t len) {
    if (!f->buffered) {
        return fd_write_all(f->fd, data, len);
    }
    int rc = 0;
    for (size_t i = 0; i < len; ++i) {
        f->buf[f->pos++] = data[i];
        if (data[i] == '\n' || f->pos >= sizeof(f->buf)) {
            if (file_flush(f) < 0) {
                rc = -1;
            }
        }
    }
    return rc;
}

/* ---- output sink ------------------------------------------------------------ */

typedef struct {
    FILE* f;          /* stream target, or NULL for a memory buffer */
    char* buf;        /* memory target */
    size_t cap;
    size_t pos;
    size_t total;     /* characters produced (also beyond cap) */
    size_t spos;      /* staged bytes for stream targets */
    char stage[128];
} sink_t;

static void sink_drain(sink_t* s) {
    if (s->f && s->spos > 0) {
        (void)file_write(s->f, s->stage, s->spos);
        s->spos = 0;
    }
}

static void sink_putc(sink_t* s, char c) {
    ++s->total;
    if (s->f) {
        s->stage[s->spos++] = c;
        if (s->spos >= sizeof(s->stage)) {
            sink_drain(s);
        }
    } else if (s->buf && s->pos + 1 < s->cap) {
        s->buf[s->pos++] = c;
    }
}

static void sink_rep(sink_t* s, char c, size_t n) {
    for (size_t i = 0; i < n; ++i) {
        sink_putc(s, c);
    }
}

static void sink_mem(sink_t* s, const char* p, size_t n) {
    for (size_t i = 0; i < n; ++i) {
        sink_putc(s, p[i]);
    }
}

/* ---- flags & padding -------------------------------------------------------- */

#define F_LEFT  0x01
#define F_PLUS  0x02
#define F_SPACE 0x04
#define F_ALT   0x08
#define F_ZERO  0x10

static size_t pad_count(int width, size_t len) {
    if (width <= 0 || (size_t)width <= len) {
        return 0;
    }
    return (size_t)width - len;
}

/* [spaces] prefix [zeros-from-width] [extra zeros] body [spaces] */
static void emit_parts(sink_t* s, const char* prefix, size_t plen, size_t zeros,
                       const char* body, size_t blen, int width, int flags) {
    size_t pad = pad_count(width, plen + zeros + blen);
    int left = (flags & F_LEFT) != 0;
    int zpad = !left && (flags & F_ZERO);
    if (!left && !zpad) {
        sink_rep(s, ' ', pad);
    }
    sink_mem(s, prefix, plen);
    if (zpad) {
        sink_rep(s, '0', pad);
    }
    sink_rep(s, '0', zeros);
    sink_mem(s, body, blen);
    if (left) {
        sink_rep(s, ' ', pad);
    }
}

static size_t format_uint(uint64_t v, unsigned base, int upper, char out[32]) {
    const char* alphabet = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    char rev[32];
    size_t n = 0;
    do {
        rev[n++] = alphabet[v % base];
        v /= base;
    } while (v > 0 && n < sizeof(rev));
    for (size_t i = 0; i < n; ++i) {
        out[i] = rev[n - 1 - i];
    }
    return n;
}

/* ---- exact double -> decimal ------------------------------------------------ */

#define FP_LIMBS  100   /* base 1e9; m * 5^1074 needs 86 limbs */
#define FP_DIGITS 800   /* at most 86 * 9 = 774 significant digits */
#define FP_BASE   1000000000u

typedef struct {
    char d[FP_DIGITS]; /* significant digits, d[0] != '0' unless the value is 0 */
    int n;             /* number of digits, >= 1, no trailing zeros (except "0") */
    int x;             /* decimal exponent: value = d0.d1d2... * 10^x */
} fpdec_t;

static void limbs_mul(uint32_t* limb, int* len, uint32_t mul) {
    uint64_t carry = 0;
    for (int i = 0; i < *len; ++i) {
        uint64_t t = (uint64_t)limb[i] * mul + carry;
        limb[i] = (uint32_t)(t % FP_BASE);
        carry = t / FP_BASE;
    }
    while (carry != 0 && *len < FP_LIMBS) {
        limb[(*len)++] = (uint32_t)(carry % FP_BASE);
        carry /= FP_BASE;
    }
}

static void fp_strip(fpdec_t* f) {
    while (f->n > 1 && f->d[f->n - 1] == '0') {
        --f->n;
    }
}

static void fp_set_zero(fpdec_t* f) {
    f->d[0] = '0';
    f->n = 1;
    f->x = 0;
}

/* Exact decimal expansion of m * 2^e2 (m != 0). */
static void fp_decimal(uint64_t m, int e2, fpdec_t* f) {
    static const uint32_t pow5[14] = {
        1u, 5u, 25u, 125u, 625u, 3125u, 15625u, 78125u, 390625u, 1953125u,
        9765625u, 48828125u, 244140625u, 1220703125u
    };
    uint32_t limb[FP_LIMBS];
    int len = 0;
    int shift = 0;

    while ((m & 1u) == 0) {
        m >>= 1;
        ++e2;
    }
    limb[len++] = (uint32_t)(m % FP_BASE);
    if (m >= FP_BASE) {
        limb[len++] = (uint32_t)((m / FP_BASE) % FP_BASE);
    }
    if (m >= (uint64_t)FP_BASE * FP_BASE) {
        limb[len++] = (uint32_t)(m / ((uint64_t)FP_BASE * FP_BASE));
    }

    if (e2 >= 0) {
        while (e2 > 0) {
            int k = e2 > 29 ? 29 : e2;
            limbs_mul(limb, &len, 1u << k);
            e2 -= k;
        }
    } else {
        /* m / 2^s == m * 5^s / 10^s */
        int s = -e2;
        shift = s;
        while (s > 0) {
            int k = s > 13 ? 13 : s;
            limbs_mul(limb, &len, pow5[k]);
            s -= k;
        }
    }

    /* limbs -> digit string (most significant limb without leading zeros) */
    int n = 0;
    char tmp[10];
    uint32_t top = limb[len - 1];
    int tn = 0;
    do {
        tmp[tn++] = (char)('0' + (top % 10u));
        top /= 10u;
    } while (top != 0);
    while (tn > 0) {
        f->d[n++] = tmp[--tn];
    }
    for (int i = len - 2; i >= 0; --i) {
        uint32_t v = limb[i];
        for (int k = 8; k >= 0; --k) {
            f->d[n + k] = (char)('0' + (v % 10u));
            v /= 10u;
        }
        n += 9;
    }
    f->n = n;
    f->x = n - 1 - shift;
    fp_strip(f);
}

/* Keep `keep` significant digits, rounding half away from zero. */
static void fp_round(fpdec_t* f, long keep) {
    if (f->d[0] == '0') {
        return;
    }
    if (keep >= f->n) {
        return;
    }
    if (keep < 0) {
        fp_set_zero(f);
        return;
    }
    if (keep == 0) {
        if (f->d[0] >= '5') {
            f->d[0] = '1';
            f->n = 1;
            f->x += 1;
        } else {
            fp_set_zero(f);
        }
        return;
    }
    int up = f->d[keep] >= '5';
    f->n = (int)keep;
    if (up) {
        int i = (int)keep - 1;
        while (i >= 0 && f->d[i] == '9') {
            f->d[i] = '0';
            --i;
        }
        if (i < 0) {
            f->d[0] = '1';
            f->n = 1;
            f->x += 1;
        } else {
            f->d[i] = (char)(f->d[i] + 1);
        }
    }
    fp_strip(f);
}

typedef struct {
    const fpdec_t* f;
    int expmode;   /* 0 = fixed, 1 = exponent */
    long intlen;   /* fixed: number of integer digits */
    int point;     /* emit '.' */
    long fraclen;  /* fraction digits */
    char echar;    /* 'e' or 'E' */
    char ebuf[8];  /* exponent text incl. sign */
    int elen;
} fpbody_t;

static size_t fp_body_len(const fpbody_t* b) {
    size_t len = (size_t)b->point + (size_t)b->fraclen;
    if (b->expmode) {
        len += 1u + 1u + (size_t)b->elen;
    } else {
        len += (size_t)b->intlen;
    }
    return len;
}

static void fp_body_emit(sink_t* s, const fpbody_t* b) {
    const fpdec_t* f = b->f;
    if (b->expmode) {
        sink_putc(s, f->d[0]);
        if (b->point) {
            sink_putc(s, '.');
        }
        for (long j = 1; j <= b->fraclen; ++j) {
            sink_putc(s, j < f->n ? f->d[j] : '0');
        }
        sink_putc(s, b->echar);
        sink_mem(s, b->ebuf, (size_t)b->elen);
        return;
    }
    for (long i = 0; i < b->intlen; ++i) {
        if (f->x < 0) {
            sink_putc(s, '0');
        } else {
            sink_putc(s, i < f->n ? f->d[i] : '0');
        }
    }
    if (b->point) {
        sink_putc(s, '.');
    }
    for (long j = 1; j <= b->fraclen; ++j) {
        long idx = (long)f->x + j;
        sink_putc(s, (idx >= 0 && idx < f->n) ? f->d[idx] : '0');
    }
}

static void fmt_double(sink_t* s, double v, char spec, int flags, int width, int prec) {
    union {
        double d;
        uint64_t u;
    } bits;
    bits.d = v;
    int neg = (bits.u >> 63) != 0;
    int bexp = (int)((bits.u >> 52) & 0x7FFu);
    uint64_t frac = bits.u & ((1ULL << 52) - 1u);
    int upper = (spec == 'F' || spec == 'E' || spec == 'G');
    char lower = (char)(upper ? spec - 'A' + 'a' : spec);

    char sign = 0;
    if (neg) {
        sign = '-';
    } else if (flags & F_PLUS) {
        sign = '+';
    } else if (flags & F_SPACE) {
        sign = ' ';
    }

    if (bexp == 0x7FF) {
        const char* txt = frac ? (upper ? "NAN" : "nan") : (upper ? "INF" : "inf");
        emit_parts(s, &sign, sign ? 1u : 0u, 0, txt, 3, width, flags & ~F_ZERO);
        return;
    }

    if (prec < 0) {
        prec = 6;
    }

    fpdec_t f;
    if (bexp == 0 && frac == 0) {
        fp_set_zero(&f);
    } else if (bexp == 0) {
        fp_decimal(frac, -1074, &f);
    } else {
        fp_decimal(frac | (1ULL << 52), bexp - 1075, &f);
    }

    int strip = 0;
    int expmode = (lower == 'e');
    long p = prec;
    if (lower == 'g') {
        p = (prec == 0) ? 1 : prec;
        fp_round(&f, p);
        if (f.x < p && f.x >= -4) {
            expmode = 0;
            p = p - 1 - f.x;
        } else {
            expmode = 1;
            p = p - 1;
        }
        strip = !(flags & F_ALT);
    }

    fpbody_t b;
    b.f = &f;
    b.expmode = expmode;
    b.echar = upper ? 'E' : 'e';
    b.elen = 0;
    b.intlen = 0;

    if (expmode) {
        fp_round(&f, p + 1);
        long avail = f.n - 1;
        b.fraclen = strip ? (avail < p ? avail : p) : p;
        if (b.fraclen < 0) {
            b.fraclen = 0;
        }
        int ex = f.x;
        b.ebuf[b.elen++] = ex < 0 ? '-' : '+';
        unsigned ue = (unsigned)(ex < 0 ? -ex : ex);
        char tmp[8];
        int tn = 0;
        do {
            tmp[tn++] = (char)('0' + ue % 10u);
            ue /= 10u;
        } while (ue != 0);
        if (tn < 2) {
            tmp[tn++] = '0';
        }
        while (tn > 0) {
            b.ebuf[b.elen++] = tmp[--tn];
        }
    } else {
        fp_round(&f, (long)f.x + 1 + p);
        b.intlen = f.x >= 0 ? (long)f.x + 1 : 1;
        long avail = (long)f.n - 1 - f.x;
        if (f.d[0] == '0') {
            avail = 0;
        }
        b.fraclen = strip ? (avail < p ? avail : p) : p;
        if (b.fraclen < 0) {
            b.fraclen = 0;
        }
    }
    b.point = (b.fraclen > 0 || (flags & F_ALT)) ? 1 : 0;

    size_t blen = fp_body_len(&b);
    size_t plen = sign ? 1u : 0u;
    size_t pad = pad_count(width, plen + blen);
    int left = (flags & F_LEFT) != 0;
    int zpad = !left && (flags & F_ZERO);
    if (!left && !zpad) {
        sink_rep(s, ' ', pad);
    }
    if (sign) {
        sink_putc(s, sign);
    }
    if (zpad) {
        sink_rep(s, '0', pad);
    }
    fp_body_emit(s, &b);
    if (left) {
        sink_rep(s, ' ', pad);
    }
}

/* ---- format engine ---------------------------------------------------------- */

enum { LEN_NONE, LEN_HH, LEN_H, LEN_L, LEN_LL, LEN_Z, LEN_J, LEN_T, LEN_BIG_L };

static void format_core(sink_t* s, const char* fmt, va_list ap) {
    if (!fmt) {
        return;
    }
    for (size_t i = 0; fmt[i] != '\0'; ++i) {
        if (fmt[i] != '%') {
            sink_putc(s, fmt[i]);
            continue;
        }
        ++i;
        if (fmt[i] == '\0') {
            break;
        }

        int flags = 0;
        for (;;) {
            char c = fmt[i];
            if (c == '-') {
                flags |= F_LEFT;
            } else if (c == '+') {
                flags |= F_PLUS;
            } else if (c == ' ') {
                flags |= F_SPACE;
            } else if (c == '#') {
                flags |= F_ALT;
            } else if (c == '0') {
                flags |= F_ZERO;
            } else {
                break;
            }
            ++i;
        }

        int width = 0;
        if (fmt[i] == '*') {
            width = va_arg(ap, int);
            if (width < 0) {
                flags |= F_LEFT;
                width = (width == -2147483647 - 1) ? 2147483647 : -width;
            }
            ++i;
        } else {
            while (fmt[i] >= '0' && fmt[i] <= '9') {
                if (width < 100000000) {
                    width = width * 10 + (fmt[i] - '0');
                }
                ++i;
            }
        }

        int prec = -1;
        if (fmt[i] == '.') {
            ++i;
            prec = 0;
            if (fmt[i] == '*') {
                prec = va_arg(ap, int);
                if (prec < 0) {
                    prec = -1;
                }
                ++i;
            } else {
                while (fmt[i] >= '0' && fmt[i] <= '9') {
                    if (prec < 100000000) {
                        prec = prec * 10 + (fmt[i] - '0');
                    }
                    ++i;
                }
            }
        }

        int length = LEN_NONE;
        switch (fmt[i]) {
            case 'h':
                ++i;
                if (fmt[i] == 'h') {
                    length = LEN_HH;
                    ++i;
                } else {
                    length = LEN_H;
                }
                break;
            case 'l':
                ++i;
                if (fmt[i] == 'l') {
                    length = LEN_LL;
                    ++i;
                } else {
                    length = LEN_L;
                }
                break;
            case 'z': length = LEN_Z; ++i; break;
            case 'j': length = LEN_J; ++i; break;
            case 't': length = LEN_T; ++i; break;
            case 'L': length = LEN_BIG_L; ++i; break;
            default: break;
        }

        char spec = fmt[i];
        if (spec == '\0') {
            break;
        }
        if (flags & F_LEFT) {
            flags &= ~F_ZERO;
        }

        char digits[32];
        switch (spec) {
            case '%':
                sink_putc(s, '%');
                break;

            case 'c': {
                char ch = (char)va_arg(ap, int);
                emit_parts(s, "", 0, 0, &ch, 1, width, flags & ~F_ZERO);
                break;
            }

            case 's': {
                const char* str = va_arg(ap, const char*);
                if (!str) {
                    str = "(null)";
                }
                size_t n = 0;
                if (prec >= 0) {
                    while (n < (size_t)prec && str[n] != '\0') {
                        ++n;
                    }
                } else {
                    n = strlen(str);
                }
                emit_parts(s, "", 0, 0, str, n, width, flags & ~F_ZERO);
                break;
            }

            case 'd':
            case 'i': {
                int64_t val;
                switch (length) {
                    case LEN_HH: val = (signed char)va_arg(ap, int); break;
                    case LEN_H:  val = (short)va_arg(ap, int); break;
                    case LEN_L:  val = (int64_t)va_arg(ap, long); break;
                    case LEN_LL: val = (int64_t)va_arg(ap, long long); break;
                    case LEN_Z:  val = (int64_t)va_arg(ap, ptrdiff_t); break;
                    case LEN_J:  val = (int64_t)va_arg(ap, intmax_t); break;
                    case LEN_T:  val = (int64_t)va_arg(ap, ptrdiff_t); break;
                    default:     val = (int64_t)va_arg(ap, int); break;
                }
                char pfx = 0;
                uint64_t mag;
                if (val < 0) {
                    pfx = '-';
                    mag = (uint64_t)(-(val + 1)) + 1ULL;
                } else {
                    mag = (uint64_t)val;
                    if (flags & F_PLUS) {
                        pfx = '+';
                    } else if (flags & F_SPACE) {
                        pfx = ' ';
                    }
                }
                size_t dlen = format_uint(mag, 10, 0, digits);
                size_t zeros = 0;
                if (prec >= 0) {
                    flags &= ~F_ZERO;
                    if (prec == 0 && mag == 0) {
                        dlen = 0;
                    } else if ((size_t)prec > dlen) {
                        zeros = (size_t)prec - dlen;
                    }
                }
                emit_parts(s, &pfx, pfx ? 1u : 0u, zeros, digits, dlen, width, flags);
                break;
            }

            case 'u':
            case 'o':
            case 'x':
            case 'X': {
                uint64_t val;
                switch (length) {
                    case LEN_HH: val = (unsigned char)va_arg(ap, unsigned int); break;
                    case LEN_H:  val = (unsigned short)va_arg(ap, unsigned int); break;
                    case LEN_L:  val = (uint64_t)va_arg(ap, unsigned long); break;
                    case LEN_LL: val = (uint64_t)va_arg(ap, unsigned long long); break;
                    case LEN_Z:  val = (uint64_t)va_arg(ap, size_t); break;
                    case LEN_J:  val = (uint64_t)va_arg(ap, uintmax_t); break;
                    case LEN_T:  val = (uint64_t)va_arg(ap, ptrdiff_t); break;
                    default:     val = (uint64_t)va_arg(ap, unsigned int); break;
                }
                unsigned base = (spec == 'u') ? 10u : (spec == 'o') ? 8u : 16u;
                size_t dlen = format_uint(val, base, spec == 'X', digits);
                size_t zeros = 0;
                if (prec >= 0) {
                    flags &= ~F_ZERO;
                    if (prec == 0 && val == 0) {
                        dlen = 0;
                    } else if ((size_t)prec > dlen) {
                        zeros = (size_t)prec - dlen;
                    }
                }
                const char* pfx = "";
                size_t plen = 0;
                if (flags & F_ALT) {
                    if (spec == 'o') {
                        if (zeros == 0 && (dlen == 0 || digits[0] != '0')) {
                            zeros = 1;
                        }
                    } else if (base == 16 && val != 0) {
                        pfx = (spec == 'X') ? "0X" : "0x";
                        plen = 2;
                    }
                }
                emit_parts(s, pfx, plen, zeros, digits, dlen, width, flags);
                break;
            }

            case 'p': {
                uintptr_t ptr = (uintptr_t)va_arg(ap, void*);
                size_t dlen = format_uint((uint64_t)ptr, 16u, 0, digits);
                emit_parts(s, "0x", 2, 0, digits, dlen, width, flags);
                break;
            }

            case 'f':
            case 'F':
            case 'e':
            case 'E':
            case 'g':
            case 'G': {
                double v;
                if (length == LEN_BIG_L) {
                    v = (double)va_arg(ap, long double);
                } else {
                    v = va_arg(ap, double);
                }
                fmt_double(s, v, spec, flags, width, prec);
                break;
            }

            default:
                sink_putc(s, '%');
                sink_putc(s, spec);
                break;
        }
    }
}

static int clamp_total(size_t total) {
    return total > 0x7FFFFFFFu ? 0x7FFFFFFF : (int)total;
}

static int stream_vprintf(FILE* f, const char* fmt, va_list ap) {
    if (!file_valid(f)) {
        return EOF;
    }
    sink_t s;
    s.f = f;
    s.buf = NULL;
    s.cap = 0;
    s.pos = 0;
    s.total = 0;
    s.spos = 0;
    format_core(&s, fmt, ap);
    sink_drain(&s);
    return clamp_total(s.total);
}

/* ---- public API ------------------------------------------------------------- */

int vsnprintf(char* buf, size_t cap, const char* fmt, va_list ap) {
    sink_t s;
    s.f = NULL;
    s.buf = buf;
    s.cap = cap;
    s.pos = 0;
    s.total = 0;
    s.spos = 0;
    format_core(&s, fmt, ap);
    if (buf && cap > 0) {
        buf[s.pos] = '\0';
    }
    return clamp_total(s.total);
}

int snprintf(char* buf, size_t cap, const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int r = vsnprintf(buf, cap, fmt, ap);
    va_end(ap);
    return r;
}

int sprintf(char* buf, const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int r = vsnprintf(buf, (size_t)0x7FFFFFFF, fmt, ap);
    va_end(ap);
    return r;
}

int vfprintf(FILE* f, const char* fmt, va_list ap) {
    return stream_vprintf(f, fmt, ap);
}

int fprintf(FILE* f, const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int r = stream_vprintf(f, fmt, ap);
    va_end(ap);
    return r;
}

int vprintf(const char* fmt, va_list ap) {
    return stream_vprintf(stdout, fmt, ap);
}

int printf(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int r = stream_vprintf(stdout, fmt, ap);
    va_end(ap);
    return r;
}

int fputs(const char* str, FILE* f) {
    if (!file_valid(f)) {
        return EOF;
    }
    if (!str) {
        str = "(null)";
    }
    if (file_write(f, str, strlen(str)) < 0) {
        return EOF;
    }
    return 0;
}

int puts(const char* str) {
    if (!str) {
        str = "(null)";
    }
    size_t len = strlen(str);
    if (file_write(stdout, str, len) < 0 || file_write(stdout, "\n", 1) < 0) {
        return EOF;
    }
    return clamp_total(len + 1);
}

int fputc(int c, FILE* f) {
    if (!file_valid(f)) {
        return EOF;
    }
    char ch = (char)c;
    if (file_write(f, &ch, 1) < 0) {
        return EOF;
    }
    return (unsigned char)ch;
}

int putc(int c, FILE* f) {
    return fputc(c, f);
}

int putchar(int c) {
    return fputc(c, stdout);
}

size_t fwrite(const void* data, size_t size, size_t count, FILE* f) {
    if (!file_valid(f) || !data || size == 0 || count == 0) {
        return 0;
    }
    if (count > SIZE_MAX / size) {
        return 0;
    }
    if (file_write(f, (const char*)data, size * count) < 0) {
        return 0;
    }
    return count;
}

int fflush(FILE* f) {
    if (f == NULL) {
        return file_flush(&g_stdout_file) < 0 ? EOF : 0;
    }
    if (!file_valid(f)) {
        return EOF;
    }
    return file_flush(f) < 0 ? EOF : 0;
}
