/* Shared glibc allocation counter interposer for steady-state zero-allocation tests.
 * On glibc builds without a sanitizer, replaces malloc, calloc, realloc, and free to count
 * heap allocations while armed. Other builds keep the counting helpers as no-ops. */

#ifndef WUI_TK_TESTS_COMMON_ALLOC_COUNT_H
#define WUI_TK_TESTS_COMMON_ALLOC_COUNT_H

#include <stdatomic.h>
#include <stddef.h>
#include <stdlib.h>

#ifndef __has_feature
#  define __has_feature(x) 0
#endif

#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#  define WUI_TK_TEST_ALLOC_COUNT_SANITIZED 1
#elif __has_feature(address_sanitizer) || __has_feature(thread_sanitizer) || \
    __has_feature(memory_sanitizer)
#  define WUI_TK_TEST_ALLOC_COUNT_SANITIZED 1
#endif

#if defined(__GLIBC__) && !defined(WUI_TK_TEST_ALLOC_COUNT_SANITIZED)
#  define WUI_TK_TEST_ALLOC_COUNTING 1

extern void *__libc_malloc(size_t size);
extern void *__libc_calloc(size_t count, size_t size);
extern void *__libc_realloc(void *ptr, size_t size);
extern void __libc_free(void *ptr);

static _Atomic int g_wui_tk_test_alloc_counting = 0;
static _Atomic unsigned long g_wui_tk_test_alloc_count = 0u;

static inline void wui_tk_test_alloc_record(void) {
    if (atomic_load_explicit(&g_wui_tk_test_alloc_counting, memory_order_relaxed)) {
        atomic_fetch_add_explicit(&g_wui_tk_test_alloc_count, 1u, memory_order_relaxed);
    }
}

void *malloc(size_t size) {
    wui_tk_test_alloc_record();
    return __libc_malloc(size);
}

void *calloc(size_t count, size_t size) {
    wui_tk_test_alloc_record();
    return __libc_calloc(count, size);
}

void *realloc(void *ptr, size_t size) {
    wui_tk_test_alloc_record();
    return __libc_realloc(ptr, size);
}

void free(void *ptr) {
    __libc_free(ptr);
}

static inline void wui_tk_test_alloc_count_start(void) {
    atomic_store_explicit(&g_wui_tk_test_alloc_count, 0u, memory_order_relaxed);
    atomic_store_explicit(&g_wui_tk_test_alloc_counting, 1, memory_order_relaxed);
}

static inline unsigned long wui_tk_test_alloc_count_stop(void) {
    atomic_store_explicit(&g_wui_tk_test_alloc_counting, 0, memory_order_relaxed);
    return atomic_load_explicit(&g_wui_tk_test_alloc_count, memory_order_relaxed);
}

#else

static inline void wui_tk_test_alloc_count_start(void) {}

static inline unsigned long wui_tk_test_alloc_count_stop(void) {
    return 0u;
}

#endif

#endif /* WUI_TK_TESTS_COMMON_ALLOC_COUNT_H */
