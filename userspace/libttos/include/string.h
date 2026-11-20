/*
 * TTOS 1.0 - libttos <string.h> (spec rev 4 §10.5, owner kernel_core)
 * Declarations are compatible with ttos.h; this header does not include it.
 */
#ifndef TTOS_LIBC_STRING_H
#define TTOS_LIBC_STRING_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

void*  memcpy(void* dst, const void* src, size_t n);
void*  memmove(void* dst, const void* src, size_t n);
void*  memset(void* dst, int c, size_t n);
int    memcmp(const void* a, const void* b, size_t n);
void*  memchr(const void* s, int c, size_t n);

size_t strlen(const char* s);
size_t strnlen(const char* s, size_t maxlen);
int    strcmp(const char* a, const char* b);
int    strncmp(const char* a, const char* b, size_t n);
char*  strcpy(char* dst, const char* src);
char*  strncpy(char* dst, const char* src, size_t n);
size_t strlcpy(char* dst, const char* src, size_t cap);
char*  strcat(char* dst, const char* src);
char*  strncat(char* dst, const char* src, size_t n);
char*  strchr(const char* s, int c);
char*  strrchr(const char* s, int c);
char*  strstr(const char* hay, const char* needle);
size_t strspn(const char* s, const char* accept);
size_t strcspn(const char* s, const char* reject);
char*  strpbrk(const char* s, const char* accept);
char*  strdup(const char* s);                 /* malloc'ed copy, NULL on OOM      */
char*  strndup(const char* s, size_t n);      /* at most n bytes plus NUL         */
char*  strerror(int errnum);                  /* errno value or TTOS_ERR_* code   */

#ifdef __cplusplus
}
#endif

#endif /* TTOS_LIBC_STRING_H */
