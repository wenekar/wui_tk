#ifndef WUI_TK_HOST_YASL_NATIVE_INPUT_INTERNAL_H
#define WUI_TK_HOST_YASL_NATIVE_INPUT_INTERNAL_H

#include <stdbool.h>
#include <stdint.h>

#include <yasl/yasl.h>
#include "wui_tk/host_yasl.h"
#include "wui_tk/host_yasl_testing.h"

bool wui_tk_yasl_scroll_input(
    const struct yasl_event *in,
    double scale,
    wui_tk_input_mouse_event *out);

#endif /* WUI_TK_HOST_YASL_NATIVE_INPUT_INTERNAL_H */