/* TTOS 1.0 - libttos freestanding mini-libc (spec 10.3) */

#include "ttos.h"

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

int isdigit(int c) {
    return (c >= '0' && c <= '9');
}

int isalpha(int c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

int isalnum(int c) {
    return isalpha(c) || isdigit(c);
}

int isspace(int c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\v' || c == '\f';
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

long strtol(const char* s, char** end, int base) {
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

    if (base == 0) {
        if (p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) {
            base = 16;
            p += 2;
        } else if (p[0] == '0') {
            base = 8;
            ++p;
        } else {
            base = 10;
        }
    } else if (base == 16 && p[0] == '0' && (p[1] == 'x' || p[1] == 'X')) {
        p += 2;
    }

    if (base < 2 || base > 36) {
        if (end) {
            *end = (char*)s;
        }
        return 0;
    }

    const char* start = p;
    unsigned long acc = 0;
    unsigned long ubase = (unsigned long)base;
    for (;;) {
        int d = digit_val((unsigned char)*p);
        if (d < 0 || d >= base) {
            break;
        }
        acc = acc * ubase + (unsigned long)d;
        ++p;
    }

    if (end) {
        *end = (p == start) ? (char*)s : (char*)p;
    }
    if (neg) {
        return -(long)acc;
    }
    return (long)acc;
}

int atoi(const char* s) {
    return (int)strtol(s, NULL, 10);
}
