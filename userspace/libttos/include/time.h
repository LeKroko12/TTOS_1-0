/*
 * TTOS 1.0 - libttos <time.h> (spec rev 5 §10.5, owner kernel_core)
 *
 * There are no time zones: the RTC time (syscall 27, ttos_time) counts as UTC.
 * localtime_r == gmtime_r (tm_gmtoff 0, tm_zone "UTC", tm_isdst 0) and
 * mktime == timegm. The calendar is the proleptic Gregorian calendar.
 * clock() returns the system uptime in milliseconds.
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
typedef int     clockid_t;

#define CLOCKS_PER_SEC  1000

#define CLOCK_REALTIME  0
#define CLOCK_MONOTONIC 1

struct tm {
    int         tm_sec;     /* 0..60                         */
    int         tm_min;     /* 0..59                         */
    int         tm_hour;    /* 0..23                         */
    int         tm_mday;    /* 1..31                         */
    int         tm_mon;     /* 0..11                         */
    int         tm_year;    /* years since 1900              */
    int         tm_wday;    /* 0..6, 0 = Sunday              */
    int         tm_yday;    /* 0..365                        */
    int         tm_isdst;   /* always 0                      */
    long        tm_gmtoff;  /* seconds east of UTC, always 0 */
    const char* tm_zone;    /* always "UTC"                  */
};

struct timespec {
    time_t tv_sec;
    long   tv_nsec;
};

time_t     time(time_t* out);   /* (time_t)-1 if the RTC is unavailable */
clock_t    clock(void);
double     difftime(time_t end, time_t start);

struct tm* gmtime_r(const time_t* t, struct tm* out);   /* NULL + ERANGE if tm_year overflows */
struct tm* localtime_r(const time_t* t, struct tm* out);
struct tm* gmtime(const time_t* t);                     /* static buffer */
struct tm* localtime(const time_t* t);                  /* static buffer */
time_t     timegm(struct tm* tm);                       /* normalizes *tm */
time_t     mktime(struct tm* tm);

int        clock_gettime(clockid_t id, struct timespec* ts);   /* 0, or -1 + errno */

#ifdef __cplusplus
}
#endif

#endif /* TTOS_LIBC_TIME_H */
