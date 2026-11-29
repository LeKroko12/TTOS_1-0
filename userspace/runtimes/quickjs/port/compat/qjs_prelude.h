/* TTOS 1.0 - QuickJS upstream prelude (spec rev 5 §7.9.4).
 *
 * Force-included (-include) in front of every QuickJS upstream source only.
 * __linux__ is not defined for x86_64-unknown-none-elf, so upstream does not
 * include <malloc.h> on its own; this prelude makes the libttos declarations of
 * malloc_usable_size, gettimeofday, struct tm, localtime_r and clock_gettime
 * visible. <alloca.h> is added because upstream calls alloca() and expects the
 * glibc behaviour of <stdlib.h> declaring it (libttos keeps it in <alloca.h>).
 * It defines no functions and overrides no QuickJS configuration macro.
 */
#ifndef TTOS_QJS_PRELUDE_H
#define TTOS_QJS_PRELUDE_H

#include <alloca.h>
#include <malloc.h>
#include <sys/time.h>
#include <time.h>

#endif /* TTOS_QJS_PRELUDE_H */
