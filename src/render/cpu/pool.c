/* Internal CPU worker thread pool adapted from wsap-framework. */

#define _GNU_SOURCE
#include "render/cpu/pool.h"

#ifdef WUI_TK_ENABLE_CELL_GRID

#include "font/spi/cell.h"
#include "wui_tk/grid.h"

#include <errno.h>
#include <limits.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32

struct wui_tk_pool {
    int workers;
};

struct wui_tk_pool *wui_tk_pool_create(int workers, wui_tk_font_session *fonts) {
    (void)workers;
    (void)fonts;
    return (struct wui_tk_pool *)calloc(1, sizeof(struct wui_tk_pool));
}

void wui_tk_pool_destroy(struct wui_tk_pool *p) {
    free(p);
}

int wui_tk_pool_workers(const struct wui_tk_pool *p) {
    (void)p;
    return 0;
}

int wui_tk_pool_default_workers(void) {
    return 0;
}

void wui_tk_pool_run(struct wui_tk_pool *p, int n, int grain, wui_tk_pool_fn fn, void *ctx) {
    (void)p;
    if (n <= 0 || !fn) {
        return;
    }
    if (grain < 1) {
        grain = 1;
    }
    for (int begin = 0; begin < n;) {
        int end = n - begin > grain ? begin + grain : n;
        fn(ctx, 0, begin, end);
        begin = end;
    }
}

void wui_tk_pool_each(struct wui_tk_pool *p, wui_tk_pool_each_fn fn, void *ctx) {
    (void)p;
    if (fn) {
        fn(ctx, 0);
    }
}

#else

#include <pthread.h>
#ifdef __linux__
#include <sched.h>
#endif
#include <signal.h>
#include <time.h>
#include <unistd.h>

#if defined(__linux__) && !defined(WUI_TK_POOL_FORCE_CONDVAR)
#define WUI_TK_POOL_FUTEX 1
#include <linux/futex.h>
#include <sys/syscall.h>
#endif

#if defined(__aarch64__)
#define WUI_TK_POOL_ALIGN 128
#define WUI_TK_POOL_JOIN_SPINS 4096
#else
#define WUI_TK_POOL_ALIGN 64
#define WUI_TK_POOL_JOIN_SPINS 2048
#endif
#define WUI_TK_POOL_IDLE_NS 25000

struct wui_tk_pool_thread {
    struct wui_tk_pool *pool;
    pthread_t tid;
    int id;
};

struct wui_tk_pool {
    _Alignas(WUI_TK_POOL_ALIGN) _Atomic int64_t left;
    _Alignas(WUI_TK_POOL_ALIGN) _Atomic int done;
    _Alignas(WUI_TK_POOL_ALIGN) _Atomic uint32_t wake;
    _Atomic int sleepers;
    _Atomic bool stop;
    _Atomic int ready;
    _Atomic uint64_t each;
    _Alignas(WUI_TK_POOL_ALIGN) _Atomic bool main_sleeps;
    /* Read-mostly job dispatch fields sit on their own cache line so workers
     * reading them do not share a line with wake, sleepers, or main_sleeps. */
    _Alignas(WUI_TK_POOL_ALIGN) wui_tk_pool_fn fn;
    void *ctx;
    int n;
    int job_grain;
    _Atomic int grain;
    uint64_t job;
    int workers;
    wui_tk_font_session *fonts;
    wui_tk_pool_each_fn each_fn;
    void *each_ctx;
#ifndef WUI_TK_POOL_FUTEX
    pthread_mutex_t mu;
    pthread_cond_t wake_cv;
    pthread_cond_t done_cv;
#endif
    struct wui_tk_pool_thread threads[WUI_TK_POOL_WORKERS_MAX];
};

static _Thread_local int tls_worker;

static inline void cpu_relax(void) {
#if defined(__x86_64__) || defined(__i386__)
    __builtin_ia32_pause();
#elif defined(__aarch64__)
    __asm__ __volatile__("isb" ::: "memory");
#endif
}

#ifdef WUI_TK_POOL_FUTEX
static void futex_wait(void *addr, uint32_t val) {
    syscall(SYS_futex, addr, FUTEX_WAIT_PRIVATE, val, NULL, NULL, 0);
}

static void futex_wake(void *addr, int count) {
    syscall(SYS_futex, addr, FUTEX_WAKE_PRIVATE, count, NULL, NULL, 0);
}
#endif

static void wake_workers(struct wui_tk_pool *p, int count) {
    atomic_fetch_add_explicit(&p->wake, 1u, memory_order_seq_cst);
    if (atomic_load_explicit(&p->sleepers, memory_order_seq_cst) > 0) {
#ifdef WUI_TK_POOL_FUTEX
        futex_wake(&p->wake, count);
#else
        (void)count;
        pthread_mutex_lock(&p->mu);
        pthread_cond_broadcast(&p->wake_cv);
        pthread_mutex_unlock(&p->mu);
#endif
    }
}

#if defined(__aarch64__)
static inline uint64_t pool_ticks(void) {
    uint64_t v;
    __asm__ __volatile__("mrs %0, cntvct_el0" : "=r"(v));
    return v;
}

static uint64_t pool_idle_ticks(void) {
    static _Atomic uint64_t cached;
    uint64_t t = atomic_load_explicit(&cached, memory_order_relaxed);
    if (!t) {
        uint64_t freq = 0u;
        __asm__ __volatile__("mrs %0, cntfrq_el0" : "=r"(freq));
        t = freq
            ? ((uint64_t)WUI_TK_POOL_IDLE_NS * freq + 999999999ULL) / 1000000000ULL
            : 1u;
        if (!t) {
            t = 1u;
        }
        atomic_store_explicit(&cached, t, memory_order_relaxed);
    }
    return t;
}
#else
static int64_t clock_ns(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000000000 + t.tv_nsec;
}
#endif

static bool poll_wake(struct wui_tk_pool *p, uint32_t seen, uint32_t *now) {
#if defined(__aarch64__)
    uint64_t end = 0u;
    uint64_t idle = 0u;
    for (int i = 0;; i++) {
        *now = atomic_load_explicit(&p->wake, memory_order_relaxed);
        if (*now != seen) {
            atomic_thread_fence(memory_order_acquire);
            return true;
        }
        cpu_relax();
        if ((i & 63) != 63) {
            continue;
        }
        uint64_t t = pool_ticks();
        if (!end) {
            idle = pool_idle_ticks();
            end = t + idle;
        } else if (t >= end) {
            return false;
        }
    }
#else
    int64_t end = 0;
    for (int i = 0;; i++) {
        *now = atomic_load_explicit(&p->wake, memory_order_relaxed);
        if (*now != seen) {
            atomic_thread_fence(memory_order_acquire);
            return true;
        }
        cpu_relax();
        if ((i & 63) != 63) {
            continue;
        }
        int64_t t = clock_ns();
        if (!end) {
            end = t + WUI_TK_POOL_IDLE_NS;
        } else if (t >= end) {
            return false;
        }
    }
#endif
}

static uint32_t wait_wake(struct wui_tk_pool *p, uint32_t seen) {
    uint32_t now;
    if (poll_wake(p, seen, &now)) {
        return now;
    }
#ifdef WUI_TK_POOL_FUTEX
    atomic_fetch_add_explicit(&p->sleepers, 1, memory_order_seq_cst);
    while ((now = atomic_load_explicit(&p->wake, memory_order_seq_cst)) == seen) {
        futex_wait(&p->wake, seen);
    }
    atomic_fetch_sub_explicit(&p->sleepers, 1, memory_order_relaxed);
#else
    pthread_mutex_lock(&p->mu);
    atomic_fetch_add_explicit(&p->sleepers, 1, memory_order_seq_cst);
    while ((now = atomic_load_explicit(&p->wake, memory_order_seq_cst)) == seen) {
        pthread_cond_wait(&p->wake_cv, &p->mu);
    }
    atomic_fetch_sub_explicit(&p->sleepers, 1, memory_order_relaxed);
    pthread_mutex_unlock(&p->mu);
#endif
    return now;
}

static void wake_main(struct wui_tk_pool *p) {
    if (atomic_load_explicit(&p->main_sleeps, memory_order_seq_cst)) {
#ifdef WUI_TK_POOL_FUTEX
        futex_wake(&p->done, 1);
#else
        pthread_mutex_lock(&p->mu);
        pthread_cond_signal(&p->done_cv);
        pthread_mutex_unlock(&p->mu);
#endif
    }
}

static void wait_done(struct wui_tk_pool *p, int n) {
    for (int i = 0; i < WUI_TK_POOL_JOIN_SPINS; i++) {
        if (atomic_load_explicit(&p->done, memory_order_relaxed) == n) {
            atomic_thread_fence(memory_order_acquire);
            return;
        }
        cpu_relax();
    }
#ifdef WUI_TK_POOL_FUTEX
    atomic_store_explicit(&p->main_sleeps, true, memory_order_seq_cst);
    int d;
    while ((d = atomic_load_explicit(&p->done, memory_order_seq_cst)) != n) {
        futex_wait(&p->done, (uint32_t)d);
    }
    atomic_store_explicit(&p->main_sleeps, false, memory_order_relaxed);
#else
    pthread_mutex_lock(&p->mu);
    atomic_store_explicit(&p->main_sleeps, true, memory_order_seq_cst);
    while (atomic_load_explicit(&p->done, memory_order_seq_cst) != n) {
        pthread_cond_wait(&p->done_cv, &p->mu);
    }
    atomic_store_explicit(&p->main_sleeps, false, memory_order_relaxed);
    pthread_mutex_unlock(&p->mu);
#endif
}

static int drain(struct wui_tk_pool *p, int id, uint64_t *job, int *n) {
    int grain = atomic_load_explicit(&p->grain, memory_order_relaxed);
    if (grain < 1) {
        grain = 1;
    }
    int64_t left = atomic_fetch_sub_explicit(&p->left, grain, memory_order_acquire);
    if (left <= 0) {
        return 0;
    }
    if (job && *job != p->job) {
        *job = p->job;
        wui_tk_glyph_cache_flush_deferred();
        (void)wui_tk_font_thread_attach(p->fonts);
    }
    const int total = p->n;
    const int job_grain = p->job_grain;
    const wui_tk_pool_fn fn = p->fn;
    void *const ctx = p->ctx;
    *n = total;
    int ran = 0;
    tls_worker = id + 1;
    for (;;) {
        int begin = total - (int)left;
        int end = begin + (left < grain ? (int)left : grain);
        ran += end - begin;
        while (begin < end) {
            int stop = end - begin > job_grain ? begin + job_grain : end;
            fn(ctx, id, begin, stop);
            begin = stop;
        }
        grain = job_grain;
        left = atomic_fetch_sub_explicit(&p->left, grain, memory_order_relaxed);
        if (left <= 0) {
            break;
        }
    }
    tls_worker = 0;
    return ran;
}

static void worker_ready(struct wui_tk_pool *p) {
#ifdef WUI_TK_POOL_FUTEX
    atomic_fetch_add_explicit(&p->ready, 1, memory_order_release);
    futex_wake(&p->ready, 1);
#else
    pthread_mutex_lock(&p->mu);
    atomic_fetch_add_explicit(&p->ready, 1, memory_order_release);
    pthread_cond_signal(&p->done_cv);
    pthread_mutex_unlock(&p->mu);
#endif
}

static void wait_ready(struct wui_tk_pool *p, int n) {
#ifdef WUI_TK_POOL_FUTEX
    int r;
    while ((r = atomic_load_explicit(&p->ready, memory_order_acquire)) < n) {
        futex_wait(&p->ready, (uint32_t)r);
    }
#else
    pthread_mutex_lock(&p->mu);
    while (atomic_load_explicit(&p->ready, memory_order_acquire) < n) {
        pthread_cond_wait(&p->done_cv, &p->mu);
    }
    pthread_mutex_unlock(&p->mu);
#endif
}

static void *worker_main(void *arg) {
    struct wui_tk_pool_thread *t = (struct wui_tk_pool_thread *)arg;
    struct wui_tk_pool *p = t->pool;
    (void)wui_tk_font_thread_attach(p->fonts);
    worker_ready(p);
    uint32_t seen = 0;
    uint64_t job = 0, each = 0;
    for (;;) {
        seen = wait_wake(p, seen);
        if (atomic_load_explicit(&p->stop, memory_order_acquire)) {
            break;
        }
        uint64_t e = atomic_load_explicit(&p->each, memory_order_acquire);
        if (e != each) {
            each = e;
            p->each_fn(p->each_ctx, t->id);
            if (atomic_fetch_add_explicit(&p->done, 1, memory_order_seq_cst) + 1 == p->workers) {
                wake_main(p);
            }
        }
        int n = 0;
        int ran = drain(p, t->id, &job, &n);
        if (ran && atomic_fetch_add_explicit(&p->done, ran, memory_order_seq_cst) + ran == n) {
            wake_main(p);
        }
    }
    wui_tk_grid_thread_scratch_release();
    wui_tk_glyph_cache_thread_detach();
    wui_tk_font_thread_detach();
    return NULL;
}

static void run_serial(int worker, int n, int grain, wui_tk_pool_fn fn, void *ctx) {
    for (int begin = 0; begin < n;) {
        int end = n - begin > grain ? begin + grain : n;
        fn(ctx, worker, begin, end);
        begin = end;
    }
}

void wui_tk_pool_run(struct wui_tk_pool *p, int n, int grain, wui_tk_pool_fn fn, void *ctx) {
    if (n <= 0 || !fn) {
        return;
    }
    if (grain < 1) {
        grain = 1;
    }
    if (tls_worker) {
        run_serial(tls_worker - 1, n, grain, fn, ctx);
        return;
    }
    if (!p || !p->workers || n <= grain) {
        tls_worker = 1;
        run_serial(0, n, grain, fn, ctx);
        tls_worker = 0;
        return;
    }

    p->fn = fn;
    p->ctx = ctx;
    p->n = n;
    p->job_grain = grain;
    p->job++;
    atomic_store_explicit(&p->grain, grain, memory_order_relaxed);
    atomic_store_explicit(&p->done, 0, memory_order_relaxed);
    atomic_store_explicit(&p->left, n, memory_order_release);

    int chunks = (n - 1) / grain + 1;
    wake_workers(p, chunks - 1 < p->workers ? chunks - 1 : p->workers);

    int unused = 0;
    int mine = drain(p, 0, NULL, &unused);
    if (atomic_fetch_add_explicit(&p->done, mine, memory_order_acq_rel) + mine != n) {
        wait_done(p, n);
    }
}

void wui_tk_pool_each(struct wui_tk_pool *p, wui_tk_pool_each_fn fn, void *ctx) {
    if (!fn) {
        return;
    }
    if (!p || !p->workers) {
        fn(ctx, 0);
        return;
    }
    p->each_fn = fn;
    p->each_ctx = ctx;
    atomic_store_explicit(&p->done, 0, memory_order_relaxed);
    atomic_fetch_add_explicit(&p->each, 1u, memory_order_release);
    wake_workers(p, p->workers);
    fn(ctx, 0);
    wait_done(p, p->workers);
}

struct wui_tk_pool *wui_tk_pool_create(int workers, wui_tk_font_session *fonts) {
    if (workers < 0) {
        workers = 0;
    }
    if (workers > WUI_TK_POOL_WORKERS_MAX) {
        workers = WUI_TK_POOL_WORKERS_MAX;
    }
    size_t size = (sizeof(struct wui_tk_pool) + (size_t)(WUI_TK_POOL_ALIGN - 1)) &
                  ~(size_t)(WUI_TK_POOL_ALIGN - 1);
    struct wui_tk_pool *p = (struct wui_tk_pool *)aligned_alloc(WUI_TK_POOL_ALIGN, size);
    if (!p) {
        return NULL;
    }
    memset(p, 0, size);
    p->fonts = fonts;
#ifndef WUI_TK_POOL_FUTEX
    if (pthread_mutex_init(&p->mu, NULL) != 0) {
        free(p);
        return NULL;
    }
    if (pthread_cond_init(&p->wake_cv, NULL) != 0) {
        pthread_mutex_destroy(&p->mu);
        free(p);
        return NULL;
    }
    if (pthread_cond_init(&p->done_cv, NULL) != 0) {
        pthread_cond_destroy(&p->wake_cv);
        pthread_mutex_destroy(&p->mu);
        free(p);
        return NULL;
    }
#endif
    sigset_t all, old;
    sigfillset(&all);
    pthread_sigmask(SIG_BLOCK, &all, &old);
    for (int i = 0; i < workers; i++) {
        struct wui_tk_pool_thread *t = &p->threads[p->workers];
        t->pool = p;
        t->id = p->workers + 1;
        if (pthread_create(&t->tid, NULL, worker_main, t) == 0) {
            p->workers++;
        }
    }
    pthread_sigmask(SIG_SETMASK, &old, NULL);
    wait_ready(p, p->workers);
    return p;
}

void wui_tk_pool_destroy(struct wui_tk_pool *p) {
    if (!p) {
        return;
    }
    atomic_store_explicit(&p->stop, true, memory_order_release);
    wake_workers(p, INT_MAX);
    for (int i = 0; i < p->workers; i++) {
        pthread_join(p->threads[i].tid, NULL);
    }
#ifndef WUI_TK_POOL_FUTEX
    pthread_cond_destroy(&p->done_cv);
    pthread_cond_destroy(&p->wake_cv);
    pthread_mutex_destroy(&p->mu);
#endif
    free(p);
}

int wui_tk_pool_workers(const struct wui_tk_pool *p) {
    return p ? p->workers : 0;
}

int wui_tk_pool_default_workers(void) {
    static _Atomic bool warned;
    const char *env = getenv("WUI_TK_RENDER_THREADS");
    if (env) {
        char *end = NULL;
        errno = 0;
        long v = strtol(env, &end, 10);
        if (!errno && end != env && !*end && v >= 0) {
            return v > WUI_TK_POOL_WORKERS_MAX ? WUI_TK_POOL_WORKERS_MAX : (int)v;
        }
        if (!atomic_exchange_explicit(&warned, true, memory_order_relaxed)) {
            fprintf(stderr, "ignoring invalid WUI_TK_RENDER_THREADS value: %s\n", env);
        }
    }
    long cpus = 0;
#ifdef __linux__
    cpu_set_t set;
    CPU_ZERO(&set);
    if (sched_getaffinity(0, sizeof(set), &set) == 0) {
        cpus = CPU_COUNT(&set);
    }
#endif
    if (cpus <= 0) {
        cpus = sysconf(_SC_NPROCESSORS_ONLN);
    }
    long n = cpus - 1;
    if (n > 3) {
        n = 3;
    }
    return n > 0 ? (int)n : 0;
}

#endif /* !_WIN32 */

#endif /* WUI_TK_ENABLE_CELL_GRID */
