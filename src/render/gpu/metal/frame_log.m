#import "render/gpu/metal/frame_log.h"
#import <dispatch/dispatch.h>

#include "base/clock.h"
#include "base/platform/darwin/host_time.h"

#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <string.h>

enum log_record_kind { LOG_FRAME, LOG_GPU, LOG_PRESENT };

struct log_record {
    enum log_record_kind kind;
    uint64_t frame;
    union {
        struct {
            wui_tk_metal_frame_timing timing;
            const char *result;
            wui_tk_status status;
        } app;
        struct {
            uint64_t start_ns;
            uint64_t end_ns;
            uint64_t callback_ns;
            unsigned status;
        } gpu;
        struct {
            uint64_t time_ns;
            uint64_t callback_ns;
        } present;
    };
};

static uint64_t duration_ns(uint64_t start, uint64_t end) {
    return start && end > start ? end - start : 0u;
}

static int write_record(FILE *file, const struct log_record *record) {
    switch (record->kind) {
    case LOG_FRAME: {
        const wui_tk_metal_frame_timing *t = &record->app.timing;
        return fprintf(file,
            "{\"type\":\"frame\",\"frame\":%" PRIu64 ",\"result\":\"%s\",\"status\":%u"
            ",\"display_sync\":%s,\"left_down\":%s,\"pointer_moves\":%" PRIu32
            ",\"pointer_queued_ns\":%" PRIu64 ",\"pointer_delivered_ns\":%" PRIu64
            ",\"input_sample_ns\":%" PRIu64 ",\"refresh_hint_ns\":%" PRIu64
            ",\"acquire_start_ns\":%" PRIu64 ",\"acquire_end_ns\":%" PRIu64
            ",\"drawable_wait_ns\":%" PRIu64 ",\"build_ns\":%" PRIu64
            ",\"submit_start_ns\":%" PRIu64 ",\"slot_wait_ns\":%" PRIu64
            ",\"commit_ns\":%" PRIu64 ",\"end_ns\":%" PRIu64 "}\n",
            record->frame, record->app.result, (unsigned)record->app.status,
            t->display_sync ? "true" : "false", t->left_down ? "true" : "false", t->pointer_moves,
            t->pointer_queued_ns, t->pointer_delivered_ns, t->input_sample_ns, t->refresh_hint_ns,
            t->acquire_start_ns, t->acquire_end_ns, duration_ns(t->acquire_start_ns, t->acquire_end_ns),
            duration_ns(t->input_sample_ns, t->submit_start_ns), t->submit_start_ns, t->slot_wait_ns,
            t->commit_ns, t->end_ns);
    }
    case LOG_GPU:
        return fprintf(file,
            "{\"type\":\"gpu\",\"frame\":%" PRIu64 ",\"status\":%u"
            ",\"gpu_start_ns\":%" PRIu64 ",\"gpu_end_ns\":%" PRIu64
            ",\"gpu_ns\":%" PRIu64 ",\"callback_ns\":%" PRIu64 "}\n",
            record->frame, record->gpu.status, record->gpu.start_ns, record->gpu.end_ns,
            duration_ns(record->gpu.start_ns, record->gpu.end_ns), record->gpu.callback_ns);
    case LOG_PRESENT:
        return fprintf(file,
            "{\"type\":\"present\",\"frame\":%" PRIu64 ",\"presented_ns\":%" PRIu64
            ",\"callback_ns\":%" PRIu64 "}\n",
            record->frame, record->present.time_ns, record->present.callback_ns);
    }
    return 0;
}

@implementation WuiTkMetalFrameLog {
    dispatch_queue_t _writer;
    FILE *_file;
}

- (instancetype)initWithPath:(const char *)path {
    self = [super init];
    if (self) {
        _file = fopen(path, "w");
        if (!_file) {
            fprintf(stderr, "wui_tk_app: cannot open frame log %s: %s\n", path, strerror(errno));
            [self release];
            return nil;
        }
        _writer = dispatch_queue_create("org.wui_tk.metal.frame-log", DISPATCH_QUEUE_SERIAL);
    }
    return self;
}

- (void)appendRecord:(struct log_record)record {
    dispatch_async(_writer, ^{
        if (_file && write_record(_file, &record) < 0) {
            fprintf(stderr, "wui_tk_app: cannot write frame log: %s\n", strerror(errno));
            fclose(_file);
            _file = NULL;
        }
    });
}

- (void)recordFrame:(wui_tk_metal_frame_timing)timing
             result:(const char *)result
             status:(wui_tk_status)status {
    [self appendRecord:(struct log_record){
        .kind = LOG_FRAME,
        .frame = timing.frame,
        .app = { timing, result, status },
    }];
}

- (void)watchFrame:(uint64_t)frame
           command:(id<MTLCommandBuffer>)command
          drawable:(id<MTLDrawable>)drawable {
    /* The copied handlers retain the logger and frame number. They can run after
     * the window and its target have been destroyed. */
    if (@available(macOS 10.15, *)) {
        [command addCompletedHandler:^(id<MTLCommandBuffer> done) {
            uint64_t now = wui_tk_time_now_ns();
            double offset = wui_tk_darwin_host_time_offset_ns(now);
            [self appendRecord:(struct log_record){
                .kind = LOG_GPU,
                .frame = frame,
                .gpu = {
                    .start_ns = wui_tk_darwin_host_time_ns(done.GPUStartTime, offset),
                    .end_ns = wui_tk_darwin_host_time_ns(done.GPUEndTime, offset),
                    .callback_ns = now,
                    .status = (unsigned)done.status,
                },
            }];
        }];
    }
    if (@available(macOS 10.15.4, *)) {
        [drawable addPresentedHandler:^(id<MTLDrawable> shown) {
            uint64_t now = wui_tk_time_now_ns();
            [self appendRecord:(struct log_record){
                .kind = LOG_PRESENT,
                .frame = frame,
                .present = {
                    .time_ns = wui_tk_darwin_host_time_ns(
                        shown.presentedTime, wui_tk_darwin_host_time_offset_ns(now)),
                    .callback_ns = now,
                },
            }];
        }];
    }
}

- (void)close {
    dispatch_sync(_writer, ^{
        if (_file) {
            if (fclose(_file) != 0) {
                fprintf(stderr, "wui_tk_app: cannot flush frame log: %s\n", strerror(errno));
            }
            _file = NULL;
        }
    });
}

- (void)dealloc {
    if (_writer) {
        dispatch_release(_writer);
    }
    [super dealloc];
}
@end
