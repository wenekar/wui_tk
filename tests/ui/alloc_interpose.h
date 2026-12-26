/* Shared glibc/RTLD_NEXT allocator interposer for single-TU allocation and OOM UI tests.
 * Include only from targets compiled with -fno-builtin-malloc so calloc does not fold into
 * malloc and memset before the real allocator is resolved. */

#ifndef WUI_TK_TEST_ALLOC_INTERPOSE_H
#define WUI_TK_TEST_ALLOC_INTERPOSE_H

#ifndef _GNU_SOURCE
#  define _GNU_SOURCE
#endif

#include <dlfcn.h>
#include <errno.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#ifndef __has_feature
#  define __has_feature(x) 0
#endif

#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#  define WUI_TK_TEST_ALLOC_SANITIZED 1
#elif __has_feature(address_sanitizer) || __has_feature(memory_sanitizer) || \
    __has_feature(thread_sanitizer)
#  define WUI_TK_TEST_ALLOC_SANITIZED 1
#endif

static _Atomic unsigned long g_alloc_count;
static _Atomic unsigned long g_alloc_fail_on;
static _Atomic int g_alloc_armed;

#ifndef WUI_TK_TEST_ALLOC_SANITIZED

static void *(*g_real_malloc)(size_t);
static void *(*g_real_realloc)(void *, size_t);

static bool alloc_interpose_record(void) {
    if (!atomic_load_explicit(&g_alloc_armed, memory_order_relaxed)) {
        return false;
    }
    unsigned long n =
        atomic_fetch_add_explicit(&g_alloc_count, 1u, memory_order_relaxed) + 1u;
    return atomic_load_explicit(&g_alloc_fail_on, memory_order_relaxed) == n;
}

void *malloc(size_t n) {
    if (!g_real_malloc) {
        void *sym = dlsym(RTLD_NEXT, "malloc");
        memcpy(&g_real_malloc, &sym, sizeof(g_real_malloc));
    }
    if (alloc_interpose_record()) {
        errno = ENOMEM;
        return NULL;
    }
    return g_real_malloc(n);
}

#ifndef WUI_TK_TEST_ALLOC_INTERPOSE_NO_CALLOC
/* Route calloc through malloc because dlsym() can call calloc before the real one resolves. */
void *calloc(size_t count, size_t size) {
    if (size && count > SIZE_MAX / size) {
        errno = ENOMEM;
        return NULL;
    }
    void *p = malloc(count * size);
    if (p) {
        memset(p, 0, count * size);
    }
    return p;
}
#endif

void *realloc(void *p, size_t n) {
    if (!g_real_realloc) {
        void *sym = dlsym(RTLD_NEXT, "realloc");
        memcpy(&g_real_realloc, &sym, sizeof(g_real_realloc));
    }
    if (alloc_interpose_record()) {
        errno = ENOMEM;
        return NULL;
    }
    return g_real_realloc(p, n);
}

#endif

static inline void alloc_interpose_arm(unsigned long fail_on) {
    atomic_store_explicit(&g_alloc_count, 0u, memory_order_relaxed);
    atomic_store_explicit(&g_alloc_fail_on, fail_on, memory_order_relaxed);
    atomic_store_explicit(&g_alloc_armed, 1, memory_order_relaxed);
}

static inline void alloc_interpose_start(void) {
    alloc_interpose_arm(0u);
}

static inline unsigned long alloc_interpose_stop(void) {
    atomic_store_explicit(&g_alloc_armed, 0, memory_order_relaxed);
    atomic_store_explicit(&g_alloc_fail_on, 0u, memory_order_relaxed);
    return atomic_load_explicit(&g_alloc_count, memory_order_relaxed);
}

#endif
