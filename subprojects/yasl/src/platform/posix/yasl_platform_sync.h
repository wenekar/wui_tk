#ifndef YASL_PRIVATE_POSIX_SYNC_H
#define YASL_PRIVATE_POSIX_SYNC_H

#include <pthread.h>
#include <stdbool.h>

typedef pthread_t yasl_private_thread;

static inline yasl_private_thread yasl_private_thread_current(void)
{
    return pthread_self();
}

static inline bool yasl_private_thread_is_current(yasl_private_thread thread)
{
    return pthread_equal(thread, pthread_self()) != 0;
}

typedef pthread_mutex_t yasl_private_mutex;

static inline int yasl_private_mutex_init(yasl_private_mutex *mutex)
{
    return pthread_mutex_init(mutex, NULL);
}

static inline void yasl_private_mutex_destroy(yasl_private_mutex *mutex)
{
    pthread_mutex_destroy(mutex);
}

static inline void yasl_private_mutex_lock(yasl_private_mutex *mutex)
{
    pthread_mutex_lock(mutex);
}

static inline void yasl_private_mutex_unlock(yasl_private_mutex *mutex)
{
    pthread_mutex_unlock(mutex);
}

#endif
