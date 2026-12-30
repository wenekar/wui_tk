#ifndef YASL_PRIVATE_WIN32_SYNC_H
#define YASL_PRIVATE_WIN32_SYNC_H

#include <stdbool.h>
#include <windows.h>

typedef DWORD yasl_private_thread;
typedef SRWLOCK yasl_private_mutex;

static inline yasl_private_thread yasl_private_thread_current(void)
{
    return GetCurrentThreadId();
}

static inline bool yasl_private_thread_is_current(yasl_private_thread thread)
{
    return thread == GetCurrentThreadId();
}

static inline int yasl_private_mutex_init(yasl_private_mutex *mutex)
{
    InitializeSRWLock(mutex);
    return 0;
}

static inline void yasl_private_mutex_destroy(yasl_private_mutex *mutex)
{
    (void)mutex;
}

static inline void yasl_private_mutex_lock(yasl_private_mutex *mutex)
{
    AcquireSRWLockExclusive(mutex);
}

static inline void yasl_private_mutex_unlock(yasl_private_mutex *mutex)
{
    ReleaseSRWLockExclusive(mutex);
}

#endif
