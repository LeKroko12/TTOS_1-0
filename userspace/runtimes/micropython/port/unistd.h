/* TTOS 1.0 - minimal <unistd.h> shim for MicroPython upstream sources */
#ifndef TTOS_MP_UNISTD_H
#define TTOS_MP_UNISTD_H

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

#ifndef SEEK_SET
#define SEEK_SET 0
#define SEEK_CUR 1
#define SEEK_END 2
#endif

#endif /* TTOS_MP_UNISTD_H */
