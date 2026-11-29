/*
 * TTOS 1.0 - libttos <errno.h> (spec rev 6 §10.5, §10.7, owner kernel_core)
 * Positive error numbers with their Linux values. Every libc function that
 * performs a syscall maps a failing TTOS_ERR_* code to one of these values
 * (table spec §10.7). strerror() maps them back to the ttos_strerror() texts.
 */
#ifndef TTOS_LIBC_ERRNO_H
#define TTOS_LIBC_ERRNO_H

#ifdef __cplusplus
extern "C" {
#endif

extern int errno;

#define EPERM          1
#define ENOENT         2
#define ESRCH          3
#define EIO            5
#define ENOEXEC        8
#define EBADF          9
#define EAGAIN        11
#define ENOMEM        12
#define EACCES        13
#define EFAULT        14
#define EEXIST        17
#define ENOTDIR       20
#define EISDIR        21
#define EINVAL        22
#define EMFILE        24
#define EFBIG         27
#define ENOSPC        28
#define EROFS         30
#define EDOM          33
#define ERANGE        34
#define ENAMETOOLONG  36
#define ENOSYS        38
#define ENOTEMPTY     39
#define EAFNOSUPPORT  97
#define EADDRINUSE    98
#define EADDRNOTAVAIL 99
#define ENETDOWN     100
#define ENETUNREACH  101
#define ECONNABORTED 103
#define ECONNRESET   104
#define ENOTCONN     107
#define ETIMEDOUT    110
#define ECONNREFUSED 111
#define EHOSTUNREACH 113

#ifdef __cplusplus
}
#endif

#endif /* TTOS_LIBC_ERRNO_H */
