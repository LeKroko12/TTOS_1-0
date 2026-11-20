/*
 * TTOS 1.0 - libttos <alloca.h> (spec rev 4 §10.5, owner kernel_core)
 */
#ifndef TTOS_LIBC_ALLOCA_H
#define TTOS_LIBC_ALLOCA_H

#include <stddef.h>

#define alloca(n) __builtin_alloca(n)

#endif /* TTOS_LIBC_ALLOCA_H */
