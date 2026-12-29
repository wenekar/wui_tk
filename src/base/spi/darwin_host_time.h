#ifndef WUI_TK_DARWIN_HOST_TIME_H
#define WUI_TK_DARWIN_HOST_TIME_H

#import <QuartzCore/CABase.h>
#include <math.h>
#include <stdint.h>

/* Metal host time excludes sleep. Map it to the monotonic nanosecond clock
 * using the two clocks at the time the callback is received. */
static inline double wui_tk_darwin_host_time_offset_ns(uint64_t now_ns) {
    return (double)now_ns - CACurrentMediaTime() * 1e9;
}

static inline uint64_t wui_tk_darwin_host_time_ns(double seconds, double offset_ns) {
    double ns = seconds * 1e9 + offset_ns;
    if (!(seconds > 0.0) || !isfinite(ns) || ns <= 0.0 || ns >= 18446744073709551616.0) {
        return 0u;
    }
    return (uint64_t)(ns + 0.5);
}

#endif
