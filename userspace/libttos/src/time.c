/* TTOS 1.0 - libttos <time.h> and <sys/time.h> (spec rev 5 §10.5)
 *
 * No time zones: the RTC time of syscall 27 counts as UTC, localtime ==
 * gmtime, mktime == timegm. Calendar: proleptic Gregorian over the whole
 * range in which tm_year (int) can represent the year. The civil date
 * conversions follow H. Hinnant's days_from_civil / civil_from_days.
 */

#include "ttos.h"
#include <errno.h>
#include <limits.h>
#include <sys/time.h>
#include <time.h>
#include "libc_internal.h"

#define SECS_PER_DAY 86400

static const char k_utc[] = "UTC";

/* Floor division / modulo for a positive divisor. */
static int64_t floor_div(int64_t a, int64_t b) {
    int64_t q = a / b;
    if ((a % b) != 0 && a < 0) {
        --q;
    }
    return q;
}

static int64_t floor_mod(int64_t a, int64_t b) {
    return a - floor_div(a, b) * b;
}

/* Days since 1970-01-01 for year y, month m (1..12), day d (1..31). */
static int64_t days_from_civil(int64_t y, int64_t m, int64_t d) {
    y -= (m <= 2) ? 1 : 0;
    int64_t era = floor_div(y, 400);
    int64_t yoe = y - era * 400;                                   /* [0, 399]   */
    int64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;  /* [0, 365]   */
    int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;           /* [0, 146096] */
    return era * 146097 + doe - 719468;
}

/* Inverse of days_from_civil. */
static void civil_from_days(int64_t z, int64_t* y, int* m, int* d) {
    z += 719468;
    int64_t era = floor_div(z, 146097);
    int64_t doe = z - era * 146097;                                     /* [0, 146096] */
    int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365; /* [0, 399]   */
    int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);              /* [0, 365]    */
    int64_t mp = (5 * doy + 2) / 153;                                   /* [0, 11]     */
    *d = (int)(doy - (153 * mp + 2) / 5 + 1);
    *m = (int)(mp < 10 ? mp + 3 : mp - 9);
    *y = yoe + era * 400 + (*m <= 2 ? 1 : 0);
}

/* ---- conversions ------------------------------------------------------------ */

struct tm* gmtime_r(const time_t* t, struct tm* out) {
    if (!t || !out) {
        errno = EINVAL;
        return NULL;
    }
    int64_t secs = (int64_t)*t;
    int64_t days = floor_div(secs, SECS_PER_DAY);
    int64_t rem = secs - days * SECS_PER_DAY;   /* [0, 86399] */

    int64_t year;
    int mon;
    int mday;
    civil_from_days(days, &year, &mon, &mday);
    if (year - 1900 > (int64_t)INT_MAX || year - 1900 < (int64_t)INT_MIN) {
        errno = ERANGE;
        return NULL;
    }

    out->tm_sec = (int)(rem % 60);
    out->tm_min = (int)((rem / 60) % 60);
    out->tm_hour = (int)(rem / 3600);
    out->tm_mday = mday;
    out->tm_mon = mon - 1;
    out->tm_year = (int)(year - 1900);
    out->tm_wday = (int)floor_mod(days + 4, 7);   /* 1970-01-01 was a Thursday */
    out->tm_yday = (int)(days - days_from_civil(year, 1, 1));
    out->tm_isdst = 0;
    out->tm_gmtoff = 0;
    out->tm_zone = k_utc;
    return out;
}

struct tm* localtime_r(const time_t* t, struct tm* out) {
    return gmtime_r(t, out);
}

static struct tm g_tm_buf;

struct tm* gmtime(const time_t* t) {
    return gmtime_r(t, &g_tm_buf);
}

struct tm* localtime(const time_t* t) {
    return gmtime_r(t, &g_tm_buf);
}

time_t timegm(struct tm* tm) {
    if (!tm) {
        errno = EINVAL;
        return (time_t)-1;
    }
    /* All intermediate values fit easily: |year| < 2^32, |days| < 2^41. */
    int64_t mon = (int64_t)tm->tm_mon;
    int64_t year = (int64_t)tm->tm_year + 1900 + floor_div(mon, 12);
    mon = floor_mod(mon, 12);
    int64_t days = days_from_civil(year, mon + 1, 1) + (int64_t)tm->tm_mday - 1;
    int64_t secs = days * SECS_PER_DAY
                 + (int64_t)tm->tm_hour * 3600
                 + (int64_t)tm->tm_min * 60
                 + (int64_t)tm->tm_sec;

    time_t result = (time_t)secs;
    struct tm norm;
    if (!gmtime_r(&result, &norm)) {
        return (time_t)-1;   /* errno = ERANGE */
    }
    *tm = norm;
    return result;
}

time_t mktime(struct tm* tm) {
    return timegm(tm);
}

double difftime(time_t end, time_t start) {
    int64_t diff;
    if (__builtin_sub_overflow((int64_t)end, (int64_t)start, &diff)) {
        return (double)end - (double)start;
    }
    return (double)diff;
}

/* ---- clocks ----------------------------------------------------------------- */

time_t time(time_t* out) {
    int64_t r = ttos_time();
    if (r < 0) {
        __ttos_set_errno(r);
        return (time_t)-1;
    }
    time_t t = (time_t)r;
    if (out) {
        *out = t;
    }
    return t;
}

clock_t clock(void) {
    return (clock_t)ttos_uptime_ms();
}

static int      g_tod_init = 0;
static int64_t  g_tod_base_s = 0;
static uint64_t g_tod_base_ms = 0;

/* Milliseconds since 1970 (UTC): RTC base sampled once + uptime delta. */
static int64_t realtime_ms(void) {
    if (!g_tod_init) {
        int64_t s = ttos_time();
        g_tod_base_s = s < 0 ? 0 : s;
        g_tod_base_ms = ttos_uptime_ms();
        g_tod_init = 1;
    }
    uint64_t now = ttos_uptime_ms();
    return g_tod_base_s * 1000 + (int64_t)(now - g_tod_base_ms);
}

int gettimeofday(struct timeval* tv, void* tz) {
    int64_t ms = realtime_ms();
    if (tv) {
        tv->tv_sec = (time_t)floor_div(ms, 1000);
        tv->tv_usec = (long)(floor_mod(ms, 1000) * 1000);
    }
    if (tz) {
        struct timezone* z = (struct timezone*)tz;
        z->tz_minuteswest = 0;
        z->tz_dsttime = 0;
    }
    return 0;
}

int clock_gettime(clockid_t id, struct timespec* ts) {
    if (!ts) {
        errno = EFAULT;
        return -1;
    }
    int64_t ms;
    switch (id) {
        case CLOCK_REALTIME:
            ms = realtime_ms();
            break;
        case CLOCK_MONOTONIC:
            ms = (int64_t)ttos_uptime_ms();
            break;
        default:
            errno = EINVAL;
            return -1;
    }
    ts->tv_sec = (time_t)floor_div(ms, 1000);
    ts->tv_nsec = (long)(floor_mod(ms, 1000) * 1000000);
    return 0;
}

_Static_assert(SECS_PER_DAY == 24 * 60 * 60, "seconds per day");
