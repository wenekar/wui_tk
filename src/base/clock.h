/* Internal monotonic clock helpers for wui_tk. */

#ifndef WUI_TK_BASE_TIME_H
#define WUI_TK_BASE_TIME_H

#include <stdint.h>

#define WUI_TK_MS_TO_NS(ms) ((uint64_t)(ms) * UINT64_C(1000000))
#define WUI_TK_US_TO_NS(us) ((uint64_t)(us) * UINT64_C(1000))

/* Returns monotonic clock time in nanoseconds. */
uint64_t wui_tk_time_now_ns(void);

/* Returns monotonic clock time in milliseconds. */
uint32_t wui_tk_time_now_ms(void);

#endif /* WUI_TK_BASE_TIME_H */
