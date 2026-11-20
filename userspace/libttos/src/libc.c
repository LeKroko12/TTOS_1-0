/* TTOS 1.0 - libttos freestanding C11 standard library (spec rev 4 §10.3, §10.5)
 *
 * Implements string.h, ctype.h, errno.h, assert.h, time.h and the non-heap /
 * non-float parts of stdlib.h. Heap allocator is in malloc.c, stdio/printf in
 * printf.c, strtod/strtof/atof in strtod.c, setjmp/longjmp in setjmp.S.
 */

#include "ttos.h"
#include <assert.h>
#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "libc_internal.h"

/* ---- errno ------------------------------------------------------------------ */

int errno = 0;

/* ---- string.h --------------------------------------------------------------- */

void* memcpy(void* dst, const void* src, size_t n) {
    uint8_t* d = (uint8_t*)dst;
    const uint8_t* s = (const uint8_t*)src;
    for (size_t i = 0; i < n; ++i) {
        d[i] = s[i];
    }
    return dst;
}

void* memmove(void* dst, const void* src, size_t n) {
    uint8_t* d = (uint8_t*)dst;
    const uint8_t* s = (const uint8_t*)src;
    if (d < s) {
        for (size_t i = 0; i < n; ++i) {
            d[i] = s[i];
        }
    } else if (d > s) {
        for (size_t i = n; i > 0; --i) {
            d[i - 1] = s[i - 1];
        }
    }
    return dst;
}

void* memset(void* dst, int c, size_t n) {
    uint8_t* d = (uint8_t*)dst;
    uint8_t v = (uint8_t)c;
    for (size_t i = 0; i < n; ++i) {
        d[i] = v;
    }
    return dst;
}

int memcmp(const void* a, const void* b, size_t n) {
    const uint8_t* p1 = (const uint8_t*)a;
    const uint8_t* p2 = (const uint8_t*)b;
    for (size_t i = 0; i < n; ++i) {
        if (p1[i] != p2[i]) {
            return (int)p1[i] - (int)p2[i];
        }
    }
    return 0;
}

void* memchr(const void* s, int c, size_t n) {
    const unsigned char* p = (const unsigned char*)s;
    unsigned char target = (unsigned char)c;
    for (size_t i = 0; i < n; ++i) {
        if (p[i] == target) {
            return (void*)(p + i);
        }
    }
    return NULL;
}

size_t strlen(const char* s) {
    size_t n = 0;
    if (!s) {
        return 0;
    }
    while (s[n] != '\0') {
        ++n;
    }
    return n;
}

size_t strnlen(const char* s, size_t maxlen) {
    size_t n = 0;
    if (!s) {
        return 0;
    }
    while (n < maxlen && s[n] != '\0') {
        ++n;
    }
    return n;
}

int strcmp(const char* a, const char* b) {
    while (*a && *a == *b) {
        ++a;
        ++b;
    }
    return (int)(unsigned char)*a - (int)(unsigned char)*b;
}

int strncmp(const char* a, const char* b, size_t n) {
    for (size_t i = 0; i < n; ++i) {
        unsigned char ca = (unsigned char)a[i];
        unsigned char cb = (unsigned char)b[i];
        if (ca != cb || ca == '\0') {
            return (int)ca - (int)cb;
        }
    }
    return 0;
}

char* strcpy(char* dst, const char* src) {
    char* d = dst;
    while ((*d++ = *src++) != '\0') {
    }
    return dst;
}

char* strncpy(char* dst, const char* src, size_t n) {
    size_t i = 0;
    for (; i < n && src[i] != '\0'; ++i) {
        dst[i] = src[i];
    }
    for (; i < n; ++i) {
        dst[i] = '\0';
    }
    return dst;
}

size_t strlcpy(char* dst, const char* src, size_t cap) {
    size_t slen = strlen(src);
    if (cap > 0) {
        size_t copy = (slen < cap - 1) ? slen : (cap - 1);
        for (size_t i = 0; i < copy; ++i) {
            dst[i] = src[i];
        }
        dst[copy] = '\0';
    }
    return slen;
}

char* strcat(char* dst, const char* src) {
    char* d = dst + strlen(dst);
    while ((*d++ = *src++) != '\0') {
    }
    return dst;
}

char* strncat(char* dst, const char* src, size_t n) {
    char* d = dst + strlen(dst);
    size_t i = 0;
    for (; i < n && src[i] != '\0'; ++i) {
        d[i] = src[i];
    }
    d[i] = '\0';
    return dst;
}

char* strchr(const char* s, int c) {
    char target = (char)c;
    while (*s != '\0') {
        if (*s == target) {
            return (char*)s;
        }
        ++s;
    }
    return (target == '\0') ? (char*)s : NULL;
}

char* strrchr(const char* s, int c) {
    char target = (char)c;
    const char* last = NULL;
    while (*s != '\0') {
        if (*s == target) {
            last = s;
        }
        ++s;
    }
    if (target == '\0') {
        return (char*)s;
    }
    return (char*)last;
}

char* strstr(const char* hay, const char* needle) {
    if (*needle == '\0') {
        return (char*)hay;
    }
    size_t nlen = strlen(needle);
    for (const char* p = hay; *p != '\0'; ++p) {
        if (*p == *needle && strncmp(p, needle, nlen) == 0) {
            return (char*)p;
        }
    }
    return NULL;
}

size_t strspn(const char* s, const char* accept) {
    size_t n = 0;
    while (s[n] != '\0') {
        if (!strchr(accept, (unsigned char)s[n])) {
            break;
        }
        ++n;
    }
    return n;
}

size_t strcspn(const char* s, const char* reject) {
    size_t n = 0;
    while (s[n] != '\0') {
        if (strchr(reject, (unsigned char)s[n])) {
            break;
        }
        ++n;
    }
    return n;
}

char* strpbrk(const char* s, const char* accept) {
    for (; *s != '\0'; ++s) {
        if (strchr(accept, (unsigned char)*s)) {
            return (char*)s;
        }
    }
    return NULL;
}

char* strdup(const char* s) {
    if (!s) {
        return NULL;
    }
    size_t len = strlen(s);
    char* copy = (char*)malloc(len + 1);
    if (!copy) {
        errno = ENOMEM;
        return NULL;
    }
    memcpy(copy, s, len + 1);
    return copy;
}

char* strndup(const char* s, size_t n) {
    if (!s) {
        return NULL;
    }
    size_t len = strnlen(s, n);
    char* copy = (char*)malloc(len + 1);
    if (!copy) {
        errno = ENOMEM;
        return NULL;
    }
    memcpy(copy, s, len);
    copy[len] = '\0';
    return copy;
}

char* strerror(int errnum) {
    if (errnum <= 0) {
        return (char*)ttos_strerror((int64_t)errnum);
    }
    switch (errnum) {
        case ENOENT: return (char*)ttos_strerror(TTOS_ERR_NOENT);
        case EIO:    return (char*)ttos_strerror(TTOS_ERR_IO);
        case ENOMEM: return (char*)ttos_strerror(TTOS_ERR_NOMEM);
        case EINVAL: return (char*)ttos_strerror(TTOS_ERR_INVAL);
        case EDOM:   return (char*)ttos_strerror(TTOS_ERR_INVAL);
        case ERANGE: return (char*)ttos_strerror(TTOS_ERR_TOOBIG);
        default:     return (char*)ttos_strerror(-999);
    }
}

/* ---- ctype.h (ASCII only) --------------------------------------------------- */

int isdigit(int c) {
    return c >= '0' && c <= '9';
}

int isupper(int c) {
    return c >= 'A' && c <= 'Z';
}

int islower(int c) {
    return c >= 'a' && c <= 'z';
}

int isalpha(int c) {
    return isupper(c) || islower(c);
}

int isalnum(int c) {
    return isalpha(c) || isdigit(c);
}

int isspace(int c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\v' || c == '\f';
}

int isxdigit(int c) {
    return isdigit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

int isprint(int c) {
    return c >= 0x20 && c <= 0x7E;
}

int isgraph(int c) {
    return c >= 0x21 && c <= 0x7E;
}

int ispunct(int c) {
    return isgraph(c) && !isalnum(c);
}

int iscntrl(int c) {
    return (c >= 0x00 && c <= 0x1F) || c == 0x7F;
}

int toupper(int c) {
    if (c >= 'a' && c <= 'z') {
        return c - 'a' + 'A';
    }
    return c;
}

int tolower(int c) {
    if (c >= 'A' && c <= 'Z') {
        return c - 'A' + 'a';
    }
    return c;
}

/* ---- stdlib.h: integer arithmetic ------------------------------------------- */

int abs(int v) {
    return v < 0 ? -v : v;
}

long labs(long v) {
    return v < 0 ? -v : v;
}

long long llabs(long long v) {
    return v < 0 ? -v : v;
}

div_t div(int num, int den) {
    div_t r;
    r.quot = num / den;
    r.rem = num % den;
    return r;
}

/* ---- stdlib.h: integer conversions ------------------------------------------ */

static int digit_val(int c) {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'z') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'Z') {
        return c - 'A' + 10;
    }
    return -1;
}

static unsigned long long parse_int_core(const char* s, char** end, int base,
                                         int* out_neg, int* out_overflow,
                                         unsigned long long max_val) {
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

    if (base < 0 || base == 1 || base > 36) {
        if (end) {
            *end = (char*)s;
        }
        errno = EINVAL;
        *out_neg = 0;
        *out_overflow = 0;
        return 0;
    }

    if (base == 0) {
        if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X') &&
            digit_val((unsigned char)p[2]) >= 0 && digit_val((unsigned char)p[2]) < 16) {
            base = 16;
            p += 2;
        } else if (p[0] == '0') {
            base = 8;
        } else {
            base = 10;
        }
    } else if (base == 16 && p[0] == '0' && (p[1] == 'x' || p[1] == 'X') &&
               digit_val((unsigned char)p[2]) >= 0 && digit_val((unsigned char)p[2]) < 16) {
        p += 2;
    }

    const char* start = p;
    unsigned long long acc = 0;
    unsigned long long ubase = (unsigned long long)base;
    unsigned long long cutoff = max_val / ubase;
    unsigned long long cutlim = max_val % ubase;
    int overflow = 0;

    for (;;) {
        int d = digit_val((unsigned char)*p);
        if (d < 0 || d >= base) {
            break;
        }
        if (!overflow) {
            if (acc > cutoff || (acc == cutoff && (unsigned long long)d > cutlim)) {
                overflow = 1;
            } else {
                acc = acc * ubase + (unsigned long long)d;
            }
        }
        ++p;
    }

    if (end) {
        *end = (p == start) ? (char*)s : (char*)p;
    }
    *out_neg = neg;
    *out_overflow = overflow;
    return acc;
}

long strtol(const char* s, char** end, int base) {
    int neg = 0;
    int overflow = 0;
    unsigned long long limit = (unsigned long long)LONG_MAX;
    const char* p = s;
    while (isspace((unsigned char)*p)) {
        ++p;
    }
    if (*p == '-') {
        limit = (unsigned long long)LONG_MAX + 1ULL;
    }
    unsigned long long acc = parse_int_core(s, end, base, &neg, &overflow, limit);
    if (overflow) {
        errno = ERANGE;
        return neg ? LONG_MIN : LONG_MAX;
    }
    if (neg) {
        if (acc == (unsigned long long)LONG_MAX + 1ULL) {
            return LONG_MIN;
        }
        return -(long)acc;
    }
    return (long)acc;
}

unsigned long strtoul(const char* s, char** end, int base) {
    int neg = 0;
    int overflow = 0;
    unsigned long long acc = parse_int_core(s, end, base, &neg, &overflow, (unsigned long long)ULONG_MAX);
    if (overflow) {
        errno = ERANGE;
        return ULONG_MAX;
    }
    unsigned long val = (unsigned long)acc;
    return neg ? (0UL - val) : val;
}

long long strtoll(const char* s, char** end, int base) {
    int neg = 0;
    int overflow = 0;
    unsigned long long limit = (unsigned long long)LLONG_MAX;
    const char* p = s;
    while (isspace((unsigned char)*p)) {
        ++p;
    }
    if (*p == '-') {
        limit = (unsigned long long)LLONG_MAX + 1ULL;
    }
    unsigned long long acc = parse_int_core(s, end, base, &neg, &overflow, limit);
    if (overflow) {
        errno = ERANGE;
        return neg ? LLONG_MIN : LLONG_MAX;
    }
    if (neg) {
        if (acc == (unsigned long long)LLONG_MAX + 1ULL) {
            return LLONG_MIN;
        }
        return -(long long)acc;
    }
    return (long long)acc;
}

unsigned long long strtoull(const char* s, char** end, int base) {
    int neg = 0;
    int overflow = 0;
    unsigned long long acc = parse_int_core(s, end, base, &neg, &overflow, ULLONG_MAX);
    if (overflow) {
        errno = ERANGE;
        return ULLONG_MAX;
    }
    return neg ? (0ULL - acc) : acc;
}

int atoi(const char* s) {
    return (int)strtol(s, NULL, 10);
}

long atol(const char* s) {
    return strtol(s, NULL, 10);
}

/* ---- stdlib.h: qsort (O(n log n) heapsort, O(1) stack) & bsearch ------------ */

static void swap_bytes(uint8_t* a, uint8_t* b, size_t size) {
    if (a == b) {
        return;
    }
    while (size >= 8) {
        uint64_t ta, tb;
        memcpy(&ta, a, 8);
        memcpy(&tb, b, 8);
        memcpy(a, &tb, 8);
        memcpy(b, &ta, 8);
        a += 8;
        b += 8;
        size -= 8;
    }
    while (size > 0) {
        uint8_t t = *a;
        *a++ = *b;
        *b++ = t;
        --size;
    }
}

static void sift_down(uint8_t* arr, size_t root, size_t end, size_t size,
                      int (*cmp)(const void*, const void*)) {
    for (;;) {
        size_t child = root * 2u + 1u;
        if (child >= end) {
            break;
        }
        if (child + 1u < end && cmp(arr + child * size, arr + (child + 1u) * size) < 0) {
            ++child;
        }
        if (cmp(arr + root * size, arr + child * size) < 0) {
            swap_bytes(arr + root * size, arr + child * size, size);
            root = child;
        } else {
            break;
        }
    }
}

void qsort(void* base, size_t count, size_t size, int (*cmp)(const void*, const void*)) {
    if (!base || count < 2 || size == 0 || !cmp) {
        return;
    }
    uint8_t* arr = (uint8_t*)base;
    for (size_t i = count / 2u; i > 0; --i) {
        sift_down(arr, i - 1u, count, size, cmp);
    }
    for (size_t end = count - 1u; end > 0; --end) {
        swap_bytes(arr, arr + end * size, size);
        sift_down(arr, 0, end, size, cmp);
    }
}

void* bsearch(const void* key, const void* base, size_t count, size_t size,
              int (*cmp)(const void*, const void*)) {
    if (!key || !base || size == 0 || !cmp) {
        return NULL;
    }
    const uint8_t* arr = (const uint8_t*)base;
    size_t lo = 0;
    size_t hi = count;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2u;
        const void* elem = arr + mid * size;
        int c = cmp(key, elem);
        if (c == 0) {
            return (void*)elem;
        }
        if (c < 0) {
            hi = mid;
        } else {
            lo = mid + 1u;
        }
    }
    return NULL;
}

/* ---- stdlib.h: process lifecycle, atexit, getenv, rand ---------------------- */

#define TTOS_ATEXIT_MAX 8

static void (*g_atexit_fns[TTOS_ATEXIT_MAX])(void);
static size_t g_atexit_count = 0;
static int g_exiting = 0;

int atexit(void (*fn)(void)) {
    if (!fn || g_atexit_count >= TTOS_ATEXIT_MAX) {
        return -1;
    }
    g_atexit_fns[g_atexit_count++] = fn;
    return 0;
}

__attribute__((__noreturn__)) void _Exit(int code) {
    (void)ttos_syscall1(TTOS_SYS_EXIT, (uint64_t)(int64_t)code);
    for (;;) {
        __asm__ volatile("pause" ::: "memory");
    }
}

__attribute__((__noreturn__)) void exit(int code) {
    if (!g_exiting) {
        g_exiting = 1;
        while (g_atexit_count > 0) {
            void (*fn)(void) = g_atexit_fns[--g_atexit_count];
            if (fn) {
                fn();
            }
        }
        __ttos_stdio_flush();
    }
    _Exit(code);
}

__attribute__((__noreturn__)) void abort(void) {
    _Exit(-6);
}

char* getenv(const char* name) {
    (void)name;
    return NULL;
}

static uint64_t g_rand_state = 1ULL;

void srand(unsigned int seed) {
    g_rand_state = (uint64_t)seed;
}

int rand(void) {
    g_rand_state = g_rand_state * 6364136223846793005ULL + 1442695040888963407ULL;
    return (int)((g_rand_state >> 33) & 0x7FFFFFFFULL);
}

/* ---- assert.h --------------------------------------------------------------- */

__attribute__((__noreturn__)) void __ttos_assert_fail(const char* expr, const char* file, int line) {
    __ttos_stdio_flush();
    char msg[256];
    int n = snprintf(msg, sizeof(msg), "Assertion failed: %s (%s:%d)\n",
                     expr ? expr : "?", file ? file : "?", line);
    if (n > 0) {
        size_t len = (size_t)n;
        if (len >= sizeof(msg)) {
            len = sizeof(msg) - 1u;
        }
        (void)ttos_write(TTOS_FD_STDERR, msg, len);
    }
    _Exit(-6);
}

/* ---- time.h ----------------------------------------------------------------- */

time_t time(time_t* out) {
    int64_t r = ttos_time();
    if (r < 0) {
        errno = EIO;
        return (time_t)-1;
    }
    time_t t = (time_t)r;
    if (out) {
        *out = t;
    }
    return t;
}

clock_t clock(void) {
    return (clock_t)ttos_uptime_ms();
}
