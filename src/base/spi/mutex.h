/* Exclusive, nonrecursive lock for toolkit state shared with worker threads. */

#ifndef WUI_TK_BASE_SPI_MUTEX_H
#define WUI_TK_BASE_SPI_MUTEX_H

#include <stdbool.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
typedef SRWLOCK wui_tk_mutex;
static inline bool wui_tk_mutex_init(wui_tk_mutex *m) { InitializeSRWLock(m); return true; }
static inline void wui_tk_mutex_destroy(wui_tk_mutex *m) { (void)m; }
static inline void wui_tk_mutex_lock(wui_tk_mutex *m) { AcquireSRWLockExclusive(m); }
static inline bool wui_tk_mutex_trylock(wui_tk_mutex *m) { return TryAcquireSRWLockExclusive(m) != 0; }
static inline void wui_tk_mutex_unlock(wui_tk_mutex *m) { ReleaseSRWLockExclusive(m); }
#else
#include <pthread.h>
typedef pthread_mutex_t wui_tk_mutex;
static inline bool wui_tk_mutex_init(wui_tk_mutex *m) { return pthread_mutex_init(m, NULL) == 0; }
static inline void wui_tk_mutex_destroy(wui_tk_mutex *m) { pthread_mutex_destroy(m); }
static inline void wui_tk_mutex_lock(wui_tk_mutex *m) { pthread_mutex_lock(m); }
static inline bool wui_tk_mutex_trylock(wui_tk_mutex *m) { return pthread_mutex_trylock(m) == 0; }
static inline void wui_tk_mutex_unlock(wui_tk_mutex *m) { pthread_mutex_unlock(m); }
#endif

#endif /* WUI_TK_BASE_SPI_MUTEX_H */
