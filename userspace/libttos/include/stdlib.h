/*
 * TTOS 1.0 - libttos <stdlib.h> (spec rev 4 §10.5, owner kernel_core)
 * Declarations are compatible with ttos.h; this header does not include it.
 */
#ifndef TTOS_LIBC_STDLIB_H
#define TTOS_LIBC_STDLIB_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define EXIT_SUCCESS 0
#define EXIT_FAILURE 1
#define RAND_MAX     0x7FFFFFFF
#define MB_CUR_MAX   1

typedef struct {
    int quot;
    int rem;
} div_t;

/* ---- memory (first-fit heap on ttos_mmap_anon, 16-byte aligned) ---------- */
void*  malloc(size_t n);
void*  calloc(size_t count, size_t size);
void*  realloc(void* p, size_t n);
void   free(void* p);

/* ---- integer arithmetic --------------------------------------------------- */
int       abs(int v);
long      labs(long v);
long long llabs(long long v);
div_t     div(int num, int den);

/* ---- conversions (errno = ERANGE on overflow) ----------------------------- */
long               strtol(const char* s, char** end, int base);
unsigned long      strtoul(const char* s, char** end, int base);
long long          strtoll(const char* s, char** end, int base);
unsigned long long strtoull(const char* s, char** end, int base);
double             strtod(const char* s, char** end);
float              strtof(const char* s, char** end);
int                atoi(const char* s);
long               atol(const char* s);
double             atof(const char* s);

/* ---- searching & sorting -------------------------------------------------- */
void  qsort(void* base, size_t count, size_t size,
            int (*cmp)(const void*, const void*));
void* bsearch(const void* key, const void* base, size_t count, size_t size,
              int (*cmp)(const void*, const void*));

/* ---- process -------------------------------------------------------------- */
__attribute__((__noreturn__)) void abort(void);     /* exit code -6, no flush        */
__attribute__((__noreturn__)) void exit(int code);  /* atexit handlers, flush stdout */
__attribute__((__noreturn__)) void _Exit(int code); /* immediate exit, no flush      */
int   atexit(void (*fn)(void));                     /* at most 8 handlers, 0 = ok    */
char* getenv(const char* name);                     /* always NULL                   */

/* ---- pseudo random numbers (LCG) ------------------------------------------ */
int   rand(void);
void  srand(unsigned int seed);

#ifdef __cplusplus
}
#endif

#endif /* TTOS_LIBC_STDLIB_H */
