/*
 * TTOS 1.0 - libttos <time.h> (spec rev 4 §10.5, owner kernel_core)
 * time() returns the local RTC wall clock in seconds since 1970-01-01
 * (syscall 27, see ttos_time), clock() the system uptime in milliseconds.
 */
#ifndef TTOS_LIBC_TIME_H
#define TTOS_LIBC_TIME_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef int64_t time_t;
typedef long    clock_t;

#define CLOCKS_PER_SEC 1000

time_t  time(time_t* out);   /* (time_t)-1 if the RTC is unavailable */
clock_t clock(void);

#ifdef __cplusplus
}
#endif

#endif /* TTOS_LIBC_TIME_H */
