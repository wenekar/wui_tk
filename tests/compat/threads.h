/* C11 thread functions used by the tests, backed by pthreads on macOS. */
#ifndef WUI_TK_COMPAT_THREADS_H
#define WUI_TK_COMPAT_THREADS_H

#include <errno.h>
#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <time.h>

typedef pthread_t thrd_t;
typedef int (*thrd_start_t)(void *);

enum {
    thrd_success,
    thrd_error,
    thrd_nomem,
};

typedef struct {
    thrd_start_t func;
    void *arg;
} thrd_entry;

static inline void *thrd_trampoline(void *p)
{
    thrd_entry e = *(thrd_entry *)p;
    free(p);
    return (void *)(intptr_t)e.func(e.arg);
}

static inline int thrd_create(thrd_t *thr, thrd_start_t func, void *arg)
{
    thrd_entry *e = malloc(sizeof(*e));
    if (!e)
        return thrd_nomem;
    e->func = func;
    e->arg = arg;
    if (pthread_create(thr, NULL, thrd_trampoline, e) != 0) {
        free(e);
        return thrd_error;
    }
    return thrd_success;
}

static inline int thrd_join(thrd_t thr, int *res)
{
    void *rv = NULL;
    if (pthread_join(thr, &rv) != 0)
        return thrd_error;
    if (res)
        *res = (int)(intptr_t)rv;
    return thrd_success;
}

/* 0 on success, -1 if interrupted, -2 on failure. */
static inline int thrd_sleep(const struct timespec *duration,
                             struct timespec *remaining)
{
    int r = nanosleep(duration, remaining);
    if (r == 0)
        return 0;
    return errno == EINTR ? -1 : -2;
}

#endif /* WUI_TK_COMPAT_THREADS_H */
