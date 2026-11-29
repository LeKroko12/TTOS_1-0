/* TTOS 1.0 - TypeScript type stripper (spec rev 5 §7.10). FROZEN. */
#ifndef TTOS_TS_STRIP_H
#define TTOS_TS_STRIP_H

#include <stddef.h>
#include <stdint.h>

typedef struct ts_strip_error {
    uint32_t    line;     /* 1-based line of the offending token            */
    uint32_t    column;   /* 1-based byte column of the offending token     */
    const char* reason;   /* static ASCII text, German (spec §7.10.5)       */
} ts_strip_error_t;

/* Copies src[0..len) to out, replacing every TypeScript-only byte by ' '
 * (CR and LF are always kept). out must have room for len + 1 bytes; out[len] = '\0'.
 * Returns 0 on success, -1 on an unsupported or malformed construct (err filled,
 * out content undefined), -2 if cap < len + 1 or a pointer is NULL (err may be NULL then). */
int ts_strip(const char* src, size_t len, char* out, size_t cap, ts_strip_error_t* err);

#endif /* TTOS_TS_STRIP_H */
