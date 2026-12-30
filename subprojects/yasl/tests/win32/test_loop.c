#include <yasl/yasl.h>
#include <assert.h>
#include <windows.h>

struct state {
    yasl_loop *loop;
    HANDLE ready;
    DWORD owner;
    int watch;
    unsigned posts, signals, timers;
};

static void signaled(void *userdata, int fd, short events)
{
    struct state *s = userdata;
    assert(events == YASL_WAIT_READY && LongToHandle(fd) == s->ready);
    assert(ResetEvent(s->ready));
    assert(yasl_loop_set_fd_events(s->loop, s->watch, 0) == 0);
    s->signals++;
}

static void posted(void *userdata)
{
    struct state *s = userdata;
    assert(GetCurrentThreadId() == s->owner);
    s->posts++;
}

static DWORD WINAPI worker(void *userdata)
{
    struct state *s = userdata;
    assert(yasl_loop_step(s->loop, 0) == -EPERM);
    assert(yasl_loop_post(s->loop, posted, s) == 0);
    assert(SetEvent(s->ready));
    return 0;
}

static uint64_t timer(void *userdata, uint64_t id, uint64_t delay)
{
    struct state *s = userdata;
    assert(id && delay);
    assert(yasl_loop_step(s->loop, 0) == -EBUSY);
    s->timers++;
    return 0;
}

int main(void)
{
    struct state s = {.loop = yasl_loop_create(), .owner = GetCurrentThreadId(),
                      .ready = CreateEventW(NULL, TRUE, FALSE, NULL)};
    assert(s.ready && s.loop);
    s.watch = yasl_loop_add_fd(s.loop, HandleToLong(s.ready), YASL_WAIT_READY, signaled, &s);
    assert(s.watch > 0);
    assert(yasl_loop_add_timer(s.loop, 1000000, timer, &s));
    HANDLE thread = CreateThread(NULL, 0, worker, &s, 0, NULL);
    assert(thread);
    uint64_t start = yasl_time_ns();
    while (!s.posts || !s.signals || !s.timers) {
        assert(yasl_time_ns() - start < 5000000000ull);
        assert(yasl_loop_step(s.loop, 100) >= 0);
    }
    assert(WaitForSingleObject(thread, 5000) == WAIT_OBJECT_0);
    CloseHandle(thread);
    assert(SetEvent(s.ready));
    assert(yasl_loop_step(s.loop, 0) == 0);
    assert(yasl_loop_set_fd_events(s.loop, s.watch, YASL_WAIT_READY) == 0);
    assert(yasl_loop_step(s.loop, 0) == 1);
    assert(s.signals == 2 && s.posts == 1 && s.timers == 1);
    assert(yasl_loop_del_fd(s.loop, s.watch) == 0);
    CloseHandle(s.ready);
    assert(yasl_loop_destroy(s.loop) == 0);
    return 0;
}
