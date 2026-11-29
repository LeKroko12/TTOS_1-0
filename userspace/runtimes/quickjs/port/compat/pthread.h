/* TTOS 1.0 - single-thread pthread shims for QuickJS (spec rev 5 §7.9.4).
 *
 * TTOS processes have exactly one thread (spec §4.3 E3). QuickJS only uses
 * pthreads for CONFIG_ATOMICS (class id mutex, Atomics.wait/notify):
 *   - administration (init/destroy/lock/unlock/signal/broadcast/attr) -> 0,
 *     there is no contention;
 *   - blocking (pthread_cond_wait/timedwait) -> EINVAL. Never reached: the
 *     port never calls JS_SetCanBlock(rt, true), so Atomics.wait throws first;
 *   - creating threads -> ENOSYS.
 * Header-only shims (static inline), no library symbols.
 */
#ifndef TTOS_QJS_COMPAT_PTHREAD_H
#define TTOS_QJS_COMPAT_PTHREAD_H

#include <errno.h>
#include <time.h>

typedef unsigned long pthread_t;
typedef struct { int locked; } pthread_mutex_t;
typedef struct { int type; } pthread_mutexattr_t;
typedef struct { int waiters; } pthread_cond_t;
typedef struct { int clock; } pthread_condattr_t;
typedef struct { int detach; } pthread_attr_t;
typedef int pthread_once_t;

#define PTHREAD_MUTEX_INITIALIZER { 0 }
#define PTHREAD_COND_INITIALIZER  { 0 }
#define PTHREAD_ONCE_INIT         0

#define PTHREAD_MUTEX_NORMAL     0
#define PTHREAD_MUTEX_RECURSIVE  1
#define PTHREAD_MUTEX_ERRORCHECK 2
#define PTHREAD_MUTEX_DEFAULT    PTHREAD_MUTEX_NORMAL

/* ---- mutexes ------------------------------------------------------------- */

static inline int pthread_mutexattr_init(pthread_mutexattr_t* a) {
    if (a) a->type = PTHREAD_MUTEX_DEFAULT;
    return 0;
}
static inline int pthread_mutexattr_destroy(pthread_mutexattr_t* a) {
    (void)a;
    return 0;
}
static inline int pthread_mutexattr_settype(pthread_mutexattr_t* a, int type) {
    if (!a || type < PTHREAD_MUTEX_NORMAL || type > PTHREAD_MUTEX_ERRORCHECK) return EINVAL;
    a->type = type;
    return 0;
}
static inline int pthread_mutex_init(pthread_mutex_t* m, const pthread_mutexattr_t* a) {
    (void)a;
    if (m) m->locked = 0;
    return 0;
}
static inline int pthread_mutex_destroy(pthread_mutex_t* m) {
    (void)m;
    return 0;
}
static inline int pthread_mutex_lock(pthread_mutex_t* m) {
    (void)m;
    return 0;
}
static inline int pthread_mutex_trylock(pthread_mutex_t* m) {
    (void)m;
    return 0;
}
static inline int pthread_mutex_unlock(pthread_mutex_t* m) {
    (void)m;
    return 0;
}

/* ---- condition variables --------------------------------------------------- */

static inline int pthread_condattr_init(pthread_condattr_t* a) {
    if (a) a->clock = CLOCK_REALTIME;
    return 0;
}
static inline int pthread_condattr_destroy(pthread_condattr_t* a) {
    (void)a;
    return 0;
}
static inline int pthread_condattr_setclock(pthread_condattr_t* a, clockid_t clock) {
    if (a) a->clock = (int)clock;
    return 0;
}
static inline int pthread_cond_init(pthread_cond_t* c, const pthread_condattr_t* a) {
    (void)a;
    if (c) c->waiters = 0;
    return 0;
}
static inline int pthread_cond_destroy(pthread_cond_t* c) {
    (void)c;
    return 0;
}
static inline int pthread_cond_signal(pthread_cond_t* c) {
    (void)c;
    return 0;
}
static inline int pthread_cond_broadcast(pthread_cond_t* c) {
    (void)c;
    return 0;
}
static inline int pthread_cond_wait(pthread_cond_t* c, pthread_mutex_t* m) {
    (void)c;
    (void)m;
    return EINVAL;   /* blocking is impossible with one thread */
}
static inline int pthread_cond_timedwait(pthread_cond_t* c, pthread_mutex_t* m,
                                         const struct timespec* abstime) {
    (void)c;
    (void)m;
    (void)abstime;
    return EINVAL;
}

/* ---- threads ----------------------------------------------------------------- */

static inline pthread_t pthread_self(void) {
    return 1;
}
static inline int pthread_equal(pthread_t a, pthread_t b) {
    return a == b;
}
static inline int pthread_attr_init(pthread_attr_t* a) {
    if (a) a->detach = 0;
    return 0;
}
static inline int pthread_attr_destroy(pthread_attr_t* a) {
    (void)a;
    return 0;
}
static inline int pthread_create(pthread_t* t, const pthread_attr_t* a,
                                 void* (*start)(void*), void* arg) {
    (void)t;
    (void)a;
    (void)start;
    (void)arg;
    return ENOSYS;
}
static inline int pthread_join(pthread_t t, void** ret) {
    (void)t;
    (void)ret;
    return ENOSYS;
}
static inline int pthread_detach(pthread_t t) {
    (void)t;
    return ENOSYS;
}
static inline int pthread_once(pthread_once_t* once, void (*fn)(void)) {
    if (!once || !fn) return EINVAL;
    if (*once == PTHREAD_ONCE_INIT) {
        *once = 1;
        fn();
    }
    return 0;
}

#endif /* TTOS_QJS_COMPAT_PTHREAD_H */
