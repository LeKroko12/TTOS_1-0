/*
 * TTOS 1.0 - libttos <malloc.h> (spec rev 5 §10.5, owner kernel_core)
 * Allocator declarations of <stdlib.h> plus malloc_usable_size().
 */
#ifndef TTOS_LIBC_MALLOC_H
#define TTOS_LIBC_MALLOC_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

void*  malloc(size_t n);
void*  calloc(size_t count, size_t size);
void*  realloc(void* p, size_t n);
void   free(void* p);
size_t malloc_usable_size(void* p);   /* >= requested size, NULL -> 0 */

#ifdef __cplusplus
}
#endif

#endif /* TTOS_LIBC_MALLOC_H */
