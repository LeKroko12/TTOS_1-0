/*
 * TTOS 1.0 - libttos <fenv.h> (spec rev 5 §10.5, owner kernel_core)
 * x86-64 values. fesetround() sets the SSE (MXCSR) and the x87 rounding
 * control together. Exception flags are tested and cleared in MXCSR (and,
 * for completeness, in the x87 status word).
 */
#ifndef TTOS_LIBC_FENV_H
#define TTOS_LIBC_FENV_H

#ifdef __cplusplus
extern "C" {
#endif

#define FE_INVALID    0x01
#define FE_DIVBYZERO  0x04
#define FE_OVERFLOW   0x08
#define FE_UNDERFLOW  0x10
#define FE_INEXACT    0x20
#define FE_ALL_EXCEPT (FE_INVALID | FE_DIVBYZERO | FE_OVERFLOW | FE_UNDERFLOW | FE_INEXACT)

#define FE_TONEAREST  0x000
#define FE_DOWNWARD   0x400
#define FE_UPWARD     0x800
#define FE_TOWARDZERO 0xC00

int fegetround(void);
int fesetround(int mode);          /* 0, or != 0 for an invalid mode    */
int feclearexcept(int excepts);    /* 0                                 */
int fetestexcept(int excepts);     /* subset of excepts that is raised  */

#ifdef __cplusplus
}
#endif

#endif /* TTOS_LIBC_FENV_H */
