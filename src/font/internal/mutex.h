/* Portable mutex primitive shared across internal wui_tk font structures. */

#ifndef WUI_TK_FONT_INTERNAL_MUTEX_H
#define WUI_TK_FONT_INTERNAL_MUTEX_H

#ifdef _WIN32
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
typedef CRITICAL_SECTION wui_tk_font_mutex;
static inline void wui_tk_font_mutex_init(wui_tk_font_mutex *m) { InitializeCriticalSection(m); }
static inline void wui_tk_font_mutex_destroy(wui_tk_font_mutex *m) { DeleteCriticalSection(m); }
static inline void wui_tk_font_mutex_lock(wui_tk_font_mutex *m) { EnterCriticalSection(m); }
static inline void wui_tk_font_mutex_unlock(wui_tk_font_mutex *m) { LeaveCriticalSection(m); }
#else
#  include <pthread.h>
typedef pthread_mutex_t wui_tk_font_mutex;
static inline void wui_tk_font_mutex_init(wui_tk_font_mutex *m) { pthread_mutex_init(m, NULL); }
static inline void wui_tk_font_mutex_destroy(wui_tk_font_mutex *m) { pthread_mutex_destroy(m); }
static inline void wui_tk_font_mutex_lock(wui_tk_font_mutex *m) { pthread_mutex_lock(m); }
static inline void wui_tk_font_mutex_unlock(wui_tk_font_mutex *m) { pthread_mutex_unlock(m); }
#endif

#endif /* WUI_TK_FONT_INTERNAL_MUTEX_H */
