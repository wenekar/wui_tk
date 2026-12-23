#import <AppKit/AppKit.h>
#include <yasl/yasl.h>
#include <assert.h>
#include <poll.h>
#include <unistd.h>

#define TRACK_SUBTYPE 0x7472

struct tracking {
    yasl_loop *loop;
    int pipe[2];
    bool active;
    int read, fired, posted;
};

static void on_event(void *ud, const yasl_event *event)
{
    (void)ud;
    (void)event;
}

static void on_post(void *ud)
{
    struct tracking *t = ud;
    assert(!t->active);
    t->posted++;
}

static void on_read(void *ud, int fd, short revents)
{
    struct tracking *t = ud;
    char byte;
    assert(t->active && (revents & POLLIN) && read(fd, &byte, 1) == 1);
    t->read++;
    assert(yasl_loop_post(t->loop, on_post, t) == 0);
}

static uint64_t on_timer(void *ud, uint64_t id, uint64_t delay_ns)
{
    (void)id;
    struct tracking *t = ud;
    assert(t->active);
    /* The write wakes the tracking loop through the descriptor source. */
    if (++t->fired == 2)
        assert(write(t->pipe[1], "x", 1) == 1);
    return t->fired < 3 ? delay_ns : 0;
}

/* Runs the run loop in the mode that AppKit uses during a live resize or while a
 * menu is open, from inside the dispatch of an event. */
static void track(struct tracking *t)
{
    t->active = true;
    assert(yasl_loop_add_timer(t->loop, 20000000, on_timer, t));
    NSDate *limit = [NSDate dateWithTimeIntervalSinceNow:5];
    while ((t->fired < 3 || !t->read) && limit.timeIntervalSinceNow > 0)
        [NSRunLoop.currentRunLoop runMode:NSEventTrackingRunLoopMode beforeDate:limit];
    t->active = false;
}

int main(void)
{
    @autoreleasepool {
        struct tracking t = {.loop = yasl_loop_create()};
        assert(t.loop && pipe(t.pipe) == 0);
        struct yasl_options options = {.loop = t.loop, .on_event = on_event, .userdata = &t};
        assert(yasl_init(&options) == 0);
        assert(yasl_loop_add_fd(t.loop, t.pipe[0], POLLIN, on_read, &t) > 0);

        struct tracking *shared = &t;
        id monitor = [NSEvent addLocalMonitorForEventsMatchingMask:NSEventMaskApplicationDefined
            handler:^NSEvent *(NSEvent *event) {
                if (event.subtype != TRACK_SUBTYPE)
                    return event;
                track(shared);
                return nil;
            }];
        [NSApp postEvent:[NSEvent otherEventWithType:NSEventTypeApplicationDefined
            location:NSZeroPoint modifierFlags:0 timestamp:0 windowNumber:0 context:nil
            subtype:TRACK_SUBTYPE data1:0 data2:0] atStart:NO];
        for (int i = 0; i < 100 && !t.posted; i++)
            assert(yasl_loop_step(t.loop, 100) >= 0);
        assert(t.fired == 3 && t.read == 1 && t.posted == 1);

        [NSEvent removeMonitor:monitor];
        assert(yasl_shutdown() == 0);
        assert(yasl_loop_destroy(t.loop) == 0);
        close(t.pipe[0]);
        close(t.pipe[1]);
    }
    return 0;
}
