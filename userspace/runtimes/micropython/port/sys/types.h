/* TTOS 1.0 - minimal <sys/types.h> shim for MicroPython upstream sources */
#ifndef TTOS_MP_SYS_TYPES_H
#define TTOS_MP_SYS_TYPES_H

#include <stddef.h>
#include <stdint.h>

#ifndef TTOS_MP_SSIZE_T_DEFINED
#define TTOS_MP_SSIZE_T_DEFINED
typedef intptr_t ssize_t;
#endif

#ifndef TTOS_MP_OFF_T_DEFINED
#define TTOS_MP_OFF_T_DEFINED
typedef int64_t off_t;
#endif

#endif /* TTOS_MP_SYS_TYPES_H */
