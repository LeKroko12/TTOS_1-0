/* TTOS 1.0 - libttos internal declarations (not installed, src/ only) */
#ifndef TTOS_LIBC_INTERNAL_H
#define TTOS_LIBC_INTERNAL_H

/* Writes any buffered stdout bytes to fd 1 (printf.c). Called by exit(),
 * ttos_exit(), __ttos_assert_fail() and before ttos_readline() blocks. */
void __ttos_stdio_flush(void);

#endif /* TTOS_LIBC_INTERNAL_H */
