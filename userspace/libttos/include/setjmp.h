/*
 * TTOS 1.0 - libttos <setjmp.h> (spec rev 4 §10.5, owner kernel_core)
 * jmp_buf layout: rbx, rbp, r12, r13, r14, r15, rsp, rip (8 x uint64_t).
 * Implemented in src/setjmp.S. longjmp(env, 0) makes setjmp return 1.
 */
#ifndef TTOS_LIBC_SETJMP_H
#define TTOS_LIBC_SETJMP_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef uint64_t jmp_buf[8];

int setjmp(jmp_buf env) __attribute__((__returns_twice__));
__attribute__((__noreturn__)) void longjmp(jmp_buf env, int val);

#ifdef __cplusplus
}
#endif

#endif /* TTOS_LIBC_SETJMP_H */
