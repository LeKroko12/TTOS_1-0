/*
 * TTOS 1.0 - libttos <sys/time.h> (spec rev 5 §10.5, owner kernel_core)
 * gettimeofday(): RTC seconds sampled once plus the uptime in milliseconds
 * (monotonic, ms resolution). The time zone argument is ignored.
 */
#ifndef TTOS_LIBC_SYS_TIME_H
#define TTOS_LIBC_SYS_TIME_H

#include <time.h>

#ifdef __cplusplus
extern "C" {
#endif

struct timeval {
    time_t tv_sec;
    long   tv_usec;
};

struct timezone {
    int tz_minuteswest;
    int tz_dsttime;
};

int gettimeofday(struct timeval* tv, void* tz);   /* always 0 */

#ifdef __cplusplus
}
#endif

#endif /* TTOS_LIBC_SYS_TIME_H */
