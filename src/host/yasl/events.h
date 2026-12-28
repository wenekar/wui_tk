#ifndef WUI_TK_HOST_YASL_EVENTS_H
#define WUI_TK_HOST_YASL_EVENTS_H

#include "wui_tk/view.h"

#include <yasl/keycodes.h>
#include <stdint.h>

struct yasl_event;

bool wui_tk_yasl_translate_scroll(
    const struct yasl_event *event, double scale, uint64_t time_ms, wui_tk_ui_event *out_event);
int wui_tk_yasl_translate_button(unsigned button);
uint32_t wui_tk_yasl_translate_mods(unsigned mods);
wui_tk_ui_key wui_tk_yasl_translate_key(enum yasl_key key, uint32_t *out_text);

#endif
