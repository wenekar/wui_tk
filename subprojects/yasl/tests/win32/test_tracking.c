#include <yasl/yasl.h>
#include <assert.h>
#include <errno.h>
#include <windows.h>

static struct {
    yasl_loop *loop;
    HANDLE ready;
    WNDPROC previous;
    bool tracking;
    int ticks, signals, posts;
} state;

static void on_event(void *userdata, const yasl_event *event)
{
    (void)userdata;
    (void)event;
}

static void posted(void *userdata)
{
    (void)userdata;
    assert(!state.tracking);
    state.posts++;
}

static void ready(void *userdata, int fd, short events)
{
    (void)userdata;
    assert(state.tracking && events == YASL_WAIT_READY && LongToHandle(fd) == state.ready);
    assert(ResetEvent(state.ready));
    state.signals++;
    assert(yasl_loop_post(state.loop, posted, NULL) == 0);
}

static uint64_t tick(void *userdata, uint64_t id, uint64_t delay_ns)
{
    (void)userdata;
    (void)id;
    assert(state.tracking && yasl_loop_step(state.loop, 0) == -EBUSY);
    if (++state.ticks == 2) assert(SetEvent(state.ready));
    return state.ticks < 3 ? delay_ns : 0;
}

/* Run the nested message pump of a title bar drag without taking over the
 * desktop pointer. No size or scale change can trigger a refresh here. */
static LRESULT CALLBACK track(HWND hwnd, UINT message, WPARAM wp, LPARAM lp)
{
    if (message != WM_APP) return CallWindowProcW(state.previous, hwnd, message, wp, lp);
    state.tracking = true;
    SendMessageW(hwnd, WM_ENTERSIZEMOVE, 0, 0);
    assert(yasl_loop_add_timer(state.loop, 20000000, tick, NULL));
    ULONGLONG start = GetTickCount64();
    while ((state.ticks < 3 || !state.signals) && GetTickCount64() - start < 3000) {
        MsgWaitForMultipleObjects(0, NULL, FALSE, 50, QS_TIMER);
        MSG msg;
        while (PeekMessageW(&msg, hwnd, WM_TIMER, WM_TIMER, PM_REMOVE))
            DispatchMessageW(&msg);
    }
    assert(state.ticks == 3 && state.signals == 1 && !state.posts);
    SendMessageW(hwnd, WM_EXITSIZEMOVE, 0, 0);
    state.tracking = false;
    return 0;
}

int main(void)
{
    state.loop = yasl_loop_create();
    assert(state.loop && yasl_init(&(struct yasl_options){.loop = state.loop, .on_event = on_event}) == 0);
    state.ready = CreateEventW(NULL, TRUE, FALSE, NULL);
    assert(state.ready);
    int watch = yasl_loop_add_fd(state.loop, HandleToLong(state.ready), YASL_WAIT_READY, ready, NULL);
    assert(watch > 0);
    yasl_surface *surface = yasl_surface_create(&(struct yasl_surface_options){
        .type = YASL_SURFACE_CPU, .title = "Event tracking", .width = 320, .height = 200,
    });
    struct yasl_native native;
    assert(surface && yasl_surface_get_native(surface, &native) == 0);
    state.previous = (WNDPROC)SetWindowLongPtrW(native.hwnd, GWLP_WNDPROC, (LONG_PTR)track);
    assert(state.previous && PostMessageW(native.hwnd, WM_APP, 0, 0));
    assert(yasl_loop_step(state.loop, 500) >= 0);
    assert(state.posts == 1 && state.ticks == 3 && state.signals == 1);
    assert(SetWindowLongPtrW(native.hwnd, GWLP_WNDPROC, (LONG_PTR)state.previous));
    assert(yasl_loop_del_fd(state.loop, watch) == 0);
    assert(CloseHandle(state.ready));
    assert(yasl_surface_destroy(surface) == 0);
    assert(yasl_shutdown() == 0);
    assert(yasl_loop_destroy(state.loop) == 0);
    return 0;
}
