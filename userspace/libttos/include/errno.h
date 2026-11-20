/*
 * TTOS 1.0 - libttos <errno.h> (spec rev 4 §10.5, owner kernel_core)
 * Positive error numbers (POSIX values). strerror() maps them to the texts
 * of ttos_strerror().
 */
#ifndef TTOS_LIBC_ERRNO_H
#define TTOS_LIBC_ERRNO_H

#ifdef __cplusplus
extern "C" {
#endif

extern int errno;

#define ENOENT  2
#define EIO     5
#define ENOMEM 12
#define EINVAL 22
#define EDOM   33
#define ERANGE 34

#ifdef __cplusplus
}
#endif

#endif /* TTOS_LIBC_ERRNO_H */
