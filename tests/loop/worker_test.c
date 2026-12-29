#ifndef _POSIX_C_SOURCE
#  define _POSIX_C_SOURCE 200809L
#endif
#ifndef _DEFAULT_SOURCE
#  define _DEFAULT_SOURCE
#endif
#ifdef NDEBUG
#  undef NDEBUG
#endif

#include "wui_tk/host_yasl.h"

#include <yasl/yasl.h>

#include <assert.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

static pthread_t g_loop_thread;

struct gate {
    _Atomic int started;
    _Atomic int release;
    _Atomic int done;
    _Atomic int cancelled;
    _Atomic int released;
    _Atomic int ran;
    bool release_result;
    void *result;
};

struct release_arg {
    struct gate *gate;
    unsigned delay_us;
};

static void *release_thread(void *userdata) {
    struct release_arg *arg = userdata;
    usleep(arg->delay_us);
    atomic_store(&arg->gate->release, 1);
    return NULL;
}

static void *blocking_run(void *userdata) {
    struct gate *gate = userdata;
    atomic_store(&gate->started, 1);
    while (!atomic_load(&gate->release)) {
        usleep(1000);
    }
    return gate->result;
}

static void *quick_run(void *userdata) {
    struct gate *gate = userdata;
    atomic_store(&gate->ran, 1);
    return gate->result;
}

static void on_done(void *userdata, void *result) {
    struct gate *gate = userdata;
    assert(pthread_equal(pthread_self(), g_loop_thread));
    assert(result == gate->result);
    atomic_store(&gate->done, 1);
}

static void on_cancel(void *userdata, void *result) {
    struct gate *gate = userdata;
    assert(pthread_equal(pthread_self(), g_loop_thread));
    if (gate->release_result) {
        assert(result == gate->result);
        free(result);
        atomic_store(&gate->released, 1);
    } else {
        assert(result == NULL);
    }
    atomic_store(&gate->cancelled, 1);
}

static wui_tk_loop_work work_for(struct gate *gate, wui_tk_loop_work_fn run) {
    return (wui_tk_loop_work){
        .run = run,
        .done = on_done,
        .cancel = on_cancel,
        .arg = gate,
    };
}

static void wait_flag(_Atomic int *flag, uint32_t timeout_ms) {
    uint64_t deadline = wui_tk_time_now_ns() + WUI_TK_MS_TO_NS(timeout_ms);
    while (!atomic_load(flag) && wui_tk_time_now_ns() < deadline) {
        usleep(200);
    }
    assert(atomic_load(flag));
}

static void test_submit_does_not_block(void) {
    yasl_loop *loop = yasl_loop_create();
    assert(loop);
    struct wui_tk_loop_worker *worker = wui_tk_loop_worker_create(loop);
    assert(worker);
    struct gate gate = {0};
    gate.result = (void *)(uintptr_t)0x1234;
    wui_tk_loop_work work = work_for(&gate, blocking_run);

    uint64_t start = wui_tk_time_now_ns();
    assert(wui_tk_loop_worker_submit(worker, &work) == 0);
    uint64_t elapsed = wui_tk_time_now_ns() - start;
    assert(elapsed < WUI_TK_MS_TO_NS(300u));

    wait_flag(&gate.started, 2000u);
    assert(!atomic_load(&gate.done));
    atomic_store(&gate.release, 1);

    uint64_t deadline = wui_tk_time_now_ns() + WUI_TK_MS_TO_NS(5000u);
    while (!atomic_load(&gate.done) && wui_tk_time_now_ns() < deadline) {
        yasl_loop_step(loop, 5);
    }
    assert(atomic_load(&gate.done));
    assert(atomic_load(&gate.started));
    wui_tk_loop_worker_destroy(worker);
    yasl_loop_destroy(loop);
}

static void test_cancel_at_shutdown(void) {
    yasl_loop *loop = yasl_loop_create();
    assert(loop);
    struct wui_tk_loop_worker *worker = wui_tk_loop_worker_create(loop);
    assert(worker);
    struct gate running = {0};
    struct gate queued = {0};
    running.result = malloc(1);
    assert(running.result);
    running.release_result = true;
    wui_tk_loop_work first = work_for(&running, blocking_run);
    wui_tk_loop_work second = work_for(&queued, quick_run);
    assert(wui_tk_loop_worker_submit(worker, &first) == 0);
    wait_flag(&running.started, 2000u);
    assert(wui_tk_loop_worker_submit(worker, &second) == 0);

    struct release_arg release = {.gate = &running, .delay_us = 10000};
    pthread_t helper;
    assert(pthread_create(&helper, NULL, release_thread, &release) == 0);
    wui_tk_loop_worker_destroy(worker);
    pthread_join(helper, NULL);

    assert(atomic_load(&running.cancelled));
    assert(atomic_load(&queued.cancelled));
    assert(atomic_load(&running.released));
    assert(!atomic_load(&running.done));
    assert(!atomic_load(&queued.done));
    assert(!atomic_load(&queued.ran));
    yasl_loop_destroy(loop);
}

static void test_destroy_does_not_double_close_fd(void) {
    int sentinel[2] = {-1, -1};
    assert(pipe(sentinel) == 0);
    yasl_loop *loop = yasl_loop_create();
    assert(loop);
    for (int i = 0; i < 16; i++) {
        struct wui_tk_loop_worker *worker = wui_tk_loop_worker_create(loop);
        assert(worker);
        wui_tk_loop_worker_destroy(worker);
        assert(fcntl(sentinel[0], F_GETFD) >= 0);
        assert(fcntl(sentinel[1], F_GETFD) >= 0);
    }
    yasl_loop_destroy(loop);
    close(sentinel[0]);
    close(sentinel[1]);
}

int main(void) {
    g_loop_thread = pthread_self();
    test_submit_does_not_block();
    test_cancel_at_shutdown();
    test_destroy_does_not_double_close_fd();
    puts("worker-test: ok");
    return 0;
}
