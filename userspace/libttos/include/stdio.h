/*
 * TTOS 1.0 - libttos <stdio.h> (spec rev 4 §10.3, §10.5, owner kernel_core)
 * Only stdout (fd 1, line buffered, 256 bytes) and stderr (fd 2, unbuffered)
 * exist; there is no fopen. Declarations are compatible with ttos.h.
 */
#ifndef TTOS_LIBC_STDIO_H
#define TTOS_LIBC_STDIO_H

#include <stddef.h>
#include <stdarg.h>

#ifdef __cplusplus
extern "C" {
#endif

#define EOF (-1)

typedef struct ttos_libc_file FILE;   /* opaque */

extern FILE* stdout;
extern FILE* stderr;

/* Conversions: %d %i %u %o %x %X %c %s %p %% and %f %F %e %E %g %G (double).
 * Flags '-' '+' ' ' '#' '0', width and precision (both also as '*'),
 * length modifiers hh h l ll z j t (L is accepted, the argument is a double). */
int printf(const char* fmt, ...) __attribute__((__format__(__printf__, 1, 2)));
int fprintf(FILE* f, const char* fmt, ...) __attribute__((__format__(__printf__, 2, 3)));
int vprintf(const char* fmt, va_list ap) __attribute__((__format__(__printf__, 1, 0)));
int vfprintf(FILE* f, const char* fmt, va_list ap) __attribute__((__format__(__printf__, 2, 0)));
int snprintf(char* buf, size_t cap, const char* fmt, ...) __attribute__((__format__(__printf__, 3, 4)));
int vsnprintf(char* buf, size_t cap, const char* fmt, va_list ap) __attribute__((__format__(__printf__, 3, 0)));
int sprintf(char* buf, const char* fmt, ...) __attribute__((__format__(__printf__, 2, 3)));

int    puts(const char* s);           /* appends '\n' */
int    fputs(const char* s, FILE* f); /* no '\n'      */
int    putchar(int c);
int    fputc(int c, FILE* f);
int    putc(int c, FILE* f);
size_t fwrite(const void* data, size_t size, size_t count, FILE* f);
int    fflush(FILE* f);               /* NULL flushes all streams */

#ifdef __cplusplus
}
#endif

#endif /* TTOS_LIBC_STDIO_H */
