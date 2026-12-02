#ifndef WUI_TK_HOST_YASL_EVENTS_H
#define WUI_TK_HOST_YASL_EVENTS_H

#include <yasl/keycodes.h>
#include <stdint.h>

int wui_tk_yasl_translate_button(unsigned button);
uint32_t wui_tk_yasl_translate_mods(unsigned mods);
uint32_t wui_tk_yasl_translate_keycode(enum yasl_key key);

#endif
