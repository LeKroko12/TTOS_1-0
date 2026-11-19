/* TTOS 1.0 - libttos printf family (no floating point, spec 10.3) */

#include "ttos.h"

typedef struct {
    char* buf;
    size_t cap;
    size_t pos;
    int to_stdout;
} fmt_sink_t;

static void write_all_stdout(const char* data, size_t len) {
    size_t off = 0;
    while (off < len) {
        int64_t r = ttos_write(TTOS_FD_STDOUT, data + off, len - off);
        if (r <= 0) {
            break;
        }
        off += (size_t)r;
    }
}

static void sink_flush(fmt_sink_t* s) {
    if (s->to_stdout && s->pos > 0) {
        write_all_stdout(s->buf, s->pos);
        s->pos = 0;
    }
}

static void sink_putc(fmt_sink_t* s, char c, size_t* total) {
    ++(*total);
    if (s->to_stdout) {
        s->buf[s->pos++] = c;
        if (c == '\n' || s->pos >= s->cap) {
            sink_flush(s);
        }
    } else if (s->buf && s->cap > 0 && s->pos + 1 < s->cap) {
        s->buf[s->pos++] = c;
    }
}

static void sink_emit_padded(fmt_sink_t* s, const char* prefix, size_t plen,
                             const char* digits, size_t dlen,
                             int width, int left_align, int zero_pad, size_t* total) {
    size_t content_len = plen + dlen;
    int pad = (width > (int)content_len) ? (width - (int)content_len) : 0;

    if (!left_align && !zero_pad) {
        for (int i = 0; i < pad; ++i) {
            sink_putc(s, ' ', total);
        }
    }
    for (size_t i = 0; i < plen; ++i) {
        sink_putc(s, prefix[i], total);
    }
    if (!left_align && zero_pad) {
        for (int i = 0; i < pad; ++i) {
            sink_putc(s, '0', total);
        }
    }
    for (size_t i = 0; i < dlen; ++i) {
        sink_putc(s, digits[i], total);
    }
    if (left_align) {
        for (int i = 0; i < pad; ++i) {
            sink_putc(s, ' ', total);
        }
    }
}

static size_t format_uint(uint64_t v, unsigned base, int upper, char out[32]) {
    const char* alphabet = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    char rev[32];
    size_t n = 0;
    if (v == 0) {
        out[0] = '0';
        return 1;
    }
    while (v > 0 && n < sizeof(rev)) {
        rev[n++] = alphabet[v % base];
        v /= base;
    }
    for (size_t i = 0; i < n; ++i) {
        out[i] = rev[n - 1 - i];
    }
    return n;
}

static int format_core(fmt_sink_t* s, const char* fmt, va_list ap) {
    size_t total = 0;
    if (!fmt) {
        return 0;
    }

    for (size_t i = 0; fmt[i] != '\0'; ++i) {
        if (fmt[i] != '%') {
            sink_putc(s, fmt[i], &total);
            continue;
        }
        ++i;
        if (fmt[i] == '\0') {
            break;
        }

        int left_align = 0;
        int zero_pad = 0;
        while (fmt[i] == '-' || fmt[i] == '0') {
            if (fmt[i] == '-') {
                left_align = 1;
            } else if (fmt[i] == '0') {
                zero_pad = 1;
            }
            ++i;
        }
        if (left_align) {
            zero_pad = 0;
        }

        int width = 0;
        while (fmt[i] >= '0' && fmt[i] <= '9') {
            width = width * 10 + (fmt[i] - '0');
            ++i;
        }

        int length = 0; /* 0 = int, 1 = long, 2 = long long, 3 = size_t */
        if (fmt[i] == 'l') {
            length = 1;
            ++i;
            if (fmt[i] == 'l') {
                length = 2;
                ++i;
            }
        } else if (fmt[i] == 'z') {
            length = 3;
            ++i;
        }

        char spec = fmt[i];
        if (spec == '\0') {
            break;
        }

        char digits[32];
        if (spec == '%') {
            sink_putc(s, '%', &total);
        } else if (spec == 'c') {
            char ch = (char)va_arg(ap, int);
            sink_emit_padded(s, "", 0, &ch, 1, width, left_align, 0, &total);
        } else if (spec == 's') {
            const char* str = va_arg(ap, const char*);
            if (!str) {
                str = "(null)";
            }
            sink_emit_padded(s, "", 0, str, strlen(str), width, left_align, 0, &total);
        } else if (spec == 'd' || spec == 'i') {
            int64_t val = 0;
            if (length == 2) {
                val = (int64_t)va_arg(ap, long long);
            } else if (length == 1) {
                val = (int64_t)va_arg(ap, long);
            } else if (length == 3) {
                val = (int64_t)va_arg(ap, ptrdiff_t);
            } else {
                val = (int64_t)va_arg(ap, int);
            }
            const char* pfx = "";
            size_t plen = 0;
            uint64_t mag = 0;
            if (val < 0) {
                pfx = "-";
                plen = 1;
                mag = (uint64_t)(-(val + 1)) + 1ULL;
            } else {
                mag = (uint64_t)val;
            }
            size_t dlen = format_uint(mag, 10, 0, digits);
            sink_emit_padded(s, pfx, plen, digits, dlen, width, left_align, zero_pad, &total);
        } else if (spec == 'u' || spec == 'x' || spec == 'X') {
            uint64_t val = 0;
            if (length == 2) {
                val = (uint64_t)va_arg(ap, unsigned long long);
            } else if (length == 1) {
                val = (uint64_t)va_arg(ap, unsigned long);
            } else if (length == 3) {
                val = (uint64_t)va_arg(ap, size_t);
            } else {
                val = (uint64_t)va_arg(ap, unsigned int);
            }
            unsigned base = (spec == 'u') ? 10u : 16u;
            size_t dlen = format_uint(val, base, spec == 'X', digits);
            sink_emit_padded(s, "", 0, digits, dlen, width, left_align, zero_pad, &total);
        } else if (spec == 'p') {
            uintptr_t ptr = (uintptr_t)va_arg(ap, void*);
            size_t dlen = format_uint((uint64_t)ptr, 16u, 0, digits);
            sink_emit_padded(s, "0x", 2, digits, dlen, width, left_align, zero_pad, &total);
        } else {
            sink_putc(s, '%', &total);
            sink_putc(s, spec, &total);
        }
    }

    if (s->to_stdout) {
        sink_flush(s);
    } else if (s->buf && s->cap > 0) {
        s->buf[s->pos] = '\0';
    }
    return (int)total;
}

int vsnprintf(char* buf, size_t cap, const char* fmt, va_list ap) {
    fmt_sink_t s;
    s.buf = buf;
    s.cap = cap;
    s.pos = 0;
    s.to_stdout = 0;
    return format_core(&s, fmt, ap);
}

int snprintf(char* buf, size_t cap, const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int r = vsnprintf(buf, cap, fmt, ap);
    va_end(ap);
    return r;
}

int printf(const char* fmt, ...) {
    char outbuf[256];
    fmt_sink_t s;
    s.buf = outbuf;
    s.cap = sizeof(outbuf);
    s.pos = 0;
    s.to_stdout = 1;
    va_list ap;
    va_start(ap, fmt);
    int r = format_core(&s, fmt, ap);
    va_end(ap);
    return r;
}

int puts(const char* s) {
    if (!s) {
        s = "(null)";
    }
    size_t len = strlen(s);
    if (len > 0) {
        write_all_stdout(s, len);
    }
    char nl = '\n';
    write_all_stdout(&nl, 1);
    return (int)(len + 1);
}

int putchar(int c) {
    char ch = (char)c;
    write_all_stdout(&ch, 1);
    return (unsigned char)ch;
}
