/* Presented-frame synchronization primitive for render-thread completion waits. */

#ifndef _WIN32
#  ifndef _POSIX_C_SOURCE
#    define _POSIX_C_SOURCE 200809L
#  endif
#endif

#include "wui_tk/render.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>

typedef struct wui_tk_frame_wait_impl {
    SRWLOCK lock;
    CONDITION_VARIABLE cond;
    uint64_t completed;
    bool stopped;
} wui_tk_frame_wait_impl;

static SRWLOCK g_fw_init_lock = SRWLOCK_INIT;
static void fw_global_lock(void) { AcquireSRWLockExclusive(&g_fw_init_lock); }
static void fw_global_unlock(void) { ReleaseSRWLockExclusive(&g_fw_init_lock); }

static bool fw_impl_init(wui_tk_frame_wait_impl *p) {
    InitializeSRWLock(&p->lock);
    InitializeConditionVariable(&p->cond);
    return true;
}

static void fw_impl_destroy(wui_tk_frame_wait_impl *p) {
    (void)p;
}

static void fw_impl_lock(wui_tk_frame_wait_impl *p) {
    AcquireSRWLockExclusive(&p->lock);
}

static void fw_impl_unlock(wui_tk_frame_wait_impl *p) {
    ReleaseSRWLockExclusive(&p->lock);
}

static void fw_impl_broadcast(wui_tk_frame_wait_impl *p) {
    WakeAllConditionVariable(&p->cond);
}

static bool fw_impl_timed_wait_ns(wui_tk_frame_wait_impl *p, uint64_t deadline_ms) {
    ULONGLONG now_ms = GetTickCount64();
    if (now_ms >= deadline_ms) {
        return false;
    }
    ULONGLONG rem = deadline_ms - now_ms;
    DWORD ms = rem > (ULONGLONG)INFINITE - 1u ? (DWORD)(INFINITE - 1u) : (DWORD)rem;
    return SleepConditionVariableSRW(&p->cond, &p->lock, ms, 0u) != 0;
}
#else
#  include <pthread.h>
#  include <time.h>

typedef struct wui_tk_frame_wait_impl {
    pthread_mutex_t lock;
    pthread_cond_t cond;
#  if defined(__APPLE__)
    bool use_monotonic;
#  endif
    uint64_t completed;
    bool stopped;
} wui_tk_frame_wait_impl;

static pthread_mutex_t g_fw_init_lock = PTHREAD_MUTEX_INITIALIZER;
static void fw_global_lock(void) { pthread_mutex_lock(&g_fw_init_lock); }
static void fw_global_unlock(void) { pthread_mutex_unlock(&g_fw_init_lock); }

static bool fw_impl_init(wui_tk_frame_wait_impl *p) {
    if (pthread_mutex_init(&p->lock, NULL) != 0) {
        return false;
    }
    pthread_condattr_t attr;
    if (pthread_condattr_init(&attr) != 0) {
        pthread_mutex_destroy(&p->lock);
        return false;
    }
#  if !defined(__APPLE__)
    (void)pthread_condattr_setclock(&attr, CLOCK_MONOTONIC);
#  endif
    int rc = pthread_cond_init(&p->cond, &attr);
    pthread_condattr_destroy(&attr);
    if (rc != 0) {
        pthread_mutex_destroy(&p->lock);
        return false;
    }
    return true;
}

static void fw_impl_destroy(wui_tk_frame_wait_impl *p) {
    pthread_cond_destroy(&p->cond);
    pthread_mutex_destroy(&p->lock);
}

static void fw_impl_lock(wui_tk_frame_wait_impl *p) {
    pthread_mutex_lock(&p->lock);
}

static void fw_impl_unlock(wui_tk_frame_wait_impl *p) {
    pthread_mutex_unlock(&p->lock);
}

static void fw_impl_broadcast(wui_tk_frame_wait_impl *p) {
    pthread_cond_broadcast(&p->cond);
}
#endif

static wui_tk_frame_wait_impl *fw_ensure_impl(wui_tk_frame_wait *fw) {
    if (!fw) {
        return NULL;
    }
    if (fw->impl) {
        return (wui_tk_frame_wait_impl *)fw->impl;
    }
    fw_global_lock();
    wui_tk_frame_wait_impl *p = (wui_tk_frame_wait_impl *)fw->impl;
    if (!p) {
        p = (wui_tk_frame_wait_impl *)calloc(1u, sizeof(*p));
        if (p && !fw_impl_init(p)) {
            free(p);
            p = NULL;
        }
        fw->impl = p;
    }
    fw_global_unlock();
    return p;
}

bool wui_tk_frame_wait_init(wui_tk_frame_wait *fw) {
    if (!fw) {
        return false;
    }
    memset(fw, 0, sizeof(*fw));
    return fw_ensure_impl(fw) != NULL;
}

void wui_tk_frame_wait_destroy(wui_tk_frame_wait *fw) {
    if (!fw) {
        return;
    }
    fw_global_lock();
    wui_tk_frame_wait_impl *p = (wui_tk_frame_wait_impl *)fw->impl;
    fw->impl = NULL;
    fw_global_unlock();
    if (p) {
        fw_impl_destroy(p);
        free(p);
    }
}

void wui_tk_frame_wait_complete(wui_tk_frame_wait *fw, uint64_t serial) {
    wui_tk_frame_wait_impl *p = fw_ensure_impl(fw);
    if (!p) {
        return;
    }
    fw_impl_lock(p);
    if (serial > p->completed) {
        p->completed = serial;
    }
    fw_impl_broadcast(p);
    fw_impl_unlock(p);
}

bool wui_tk_frame_wait_for_ns(wui_tk_frame_wait *fw, uint64_t serial, uint64_t timeout_ns) {
    wui_tk_frame_wait_impl *p = fw_ensure_impl(fw);
    if (!p) {
        return false;
    }
    fw_impl_lock(p);
    if (p->stopped || p->completed >= serial) {
        fw_impl_unlock(p);
        return true;
    }
    if (timeout_ns == 0u) {
        fw_impl_unlock(p);
        return false;
    }

#ifdef _WIN32
    ULONGLONG timeout_ms = (ULONGLONG)(timeout_ns / UINT64_C(1000000));
    if (timeout_ms == 0u && timeout_ns > 0u) {
        timeout_ms = 1u;
    }
    ULONGLONG deadline_ms = GetTickCount64() + timeout_ms;
    while (!p->stopped && p->completed < serial) {
        if (!fw_impl_timed_wait_ns(p, deadline_ms)) {
            break;
        }
    }
#else
    struct timespec ts;
#  if defined(__APPLE__)
    (void)clock_gettime(CLOCK_REALTIME, &ts);
#  else
    (void)clock_gettime(CLOCK_MONOTONIC, &ts);
#  endif
    uint64_t add_sec = timeout_ns / UINT64_C(1000000000);
    uint64_t add_nsec = timeout_ns % UINT64_C(1000000000);
    uint64_t total_nsec = (uint64_t)ts.tv_nsec + add_nsec;
    add_sec += total_nsec / UINT64_C(1000000000);
    ts.tv_nsec = (long)(total_nsec % UINT64_C(1000000000));
    if (add_sec > (uint64_t)(INT64_MAX - ts.tv_sec)) {
        ts.tv_sec = (time_t)INT64_MAX;
    } else {
        ts.tv_sec += (time_t)add_sec;
    }
    while (!p->stopped && p->completed < serial) {
        int rc = pthread_cond_timedwait(&p->cond, &p->lock, &ts);
        if (rc == ETIMEDOUT) {
            break;
        }
    }
#endif
    bool done = p->stopped || p->completed >= serial;
    fw_impl_unlock(p);
    return done;
}

bool wui_tk_frame_wait_for(wui_tk_frame_wait *fw, uint64_t serial, uint64_t timeout_ms) {
    uint64_t ns = (timeout_ms > UINT64_MAX / UINT64_C(1000000))
        ? UINT64_MAX
        : timeout_ms * UINT64_C(1000000);
    return wui_tk_frame_wait_for_ns(fw, serial, ns);
}

void wui_tk_frame_wait_stop(wui_tk_frame_wait *fw) {
    wui_tk_frame_wait_impl *p = fw_ensure_impl(fw);
    if (!p) {
        return;
    }
    fw_impl_lock(p);
    p->stopped = true;
    fw_impl_broadcast(p);
    fw_impl_unlock(p);
}
