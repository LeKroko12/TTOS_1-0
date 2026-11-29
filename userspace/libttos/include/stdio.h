/*
 * TTOS 1.0 - libttos <stdio.h> (spec rev 5 §10.3, §10.5, §10.7, owner kernel_core)
 *
 * stdin : fd 0, read only, 256-byte buffer.
 * stdout: fd 1, line buffered (256 bytes). stderr: fd 2, unbuffered.
 * File streams (fopen) keep the whole file content (<= TTOS_FILE_MAX = 48 KiB)
 * in a user buffer ("snapshot" model): the kernel fd is only open during
 * fopen and fflush. At most FOPEN_MAX file streams are open at the same time.
 * Declarations are compatible with ttos.h; this header does not include it.
 */
#ifndef TTOS_LIBC_STDIO_H
#define TTOS_LIBC_STDIO_H

#include <stddef.h>
#include <stdarg.h>

#ifdef __cplusplus
extern "C" {
#endif

#define EOF       (-1)
#define FOPEN_MAX 16    /* open file streams (stdin/stdout/stderr not counted) */
#define BUFSIZ    256

#ifndef SEEK_SET
#define SEEK_SET 0
#define SEEK_CUR 1
#define SEEK_END 2
#endif

typedef struct ttos_libc_file FILE;   /* opaque */

extern FILE* stdin;
extern FILE* stdout;
extern FILE* stderr;

/* ---- file streams (spec §10.7) ---------------------------------------------- */
/* Modes r w a r+ w+ a+, each optionally with 'b' (no effect). */
FILE*  fopen(const char* path, const char* mode);
int    fclose(FILE* f);                          /* 0 or EOF                     */
size_t fread(void* data, size_t size, size_t count, FILE* f);
char*  fgets(char* buf, int cap, FILE* f);
int    fgetc(FILE* f);
int    getc(FILE* f);
int    getchar(void);
int    ungetc(int c, FILE* f);                   /* one character of push-back   */
int    fseek(FILE* f, long offset, int whence);  /* target in [0, size], else -1 */
long   ftell(FILE* f);
void   rewind(FILE* f);
int    feof(FILE* f);
int    ferror(FILE* f);
void   clearerr(FILE* f);
int    remove(const char* path);                 /* 0 or -1 with errno           */
int    rename(const char* from, const char* to); /* 0 or -1 with errno           */
void   perror(const char* s);                    /* "<s>: <strerror(errno)>\n"   */

/* ---- formatted output ------------------------------------------------------- */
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

/* ---- character / block output ----------------------------------------------- */
int    puts(const char* s);           /* appends '\n' */
int    fputs(const char* s, FILE* f); /* no '\n'      */
int    putchar(int c);
int    fputc(int c, FILE* f);
int    putc(int c, FILE* f);
size_t fwrite(const void* data, size_t size, size_t count, FILE* f);
int    fflush(FILE* f);               /* NULL flushes stdout and all file streams */

#ifdef __cplusplus
}
#endif

#endif /* TTOS_LIBC_STDIO_H */
