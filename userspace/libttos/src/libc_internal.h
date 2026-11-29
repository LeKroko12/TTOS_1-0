/* TTOS 1.0 - libttos internal declarations (not installed, src/ only) */
#ifndef TTOS_LIBC_INTERNAL_H
#define TTOS_LIBC_INTERNAL_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

/* Writes any buffered stdout bytes to fd 1 (stdio.c). Called by ttos_exit(),
 * __ttos_assert_fail(), before ttos_readline() blocks and before stdin reads. */
void __ttos_stdio_flush(void);

/* Flushes stdout and every dirty file stream (fflush(NULL) semantics, stdio.c).
 * Returns 0 or EOF. Called by exit(). */
int __ttos_stdio_flush_all(void);

/* Stream output used by the printf family (stdio.c).
 * __ttos_file_writable: 1 if f is a valid stream open for writing; otherwise
 *   0 with errno = EBADF (and the error flag set when f is a valid stream).
 * __ttos_file_write: writes len bytes, returns the number of bytes accepted.
 *   A short count means failure: error flag and errno are set. */
int    __ttos_file_writable(FILE* f);
size_t __ttos_file_write(FILE* f, const char* data, size_t len);

/* Maps a TTOS_ERR_* code (< 0) to its errno value (table spec §10.7, libc.c). */
int  __ttos_errno_from_err(int64_t err);
/* errno = __ttos_errno_from_err(err) */
void __ttos_set_errno(int64_t err);

#endif /* TTOS_LIBC_INTERNAL_H */
