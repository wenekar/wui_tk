#ifndef WUI_TK_HOST_YASL_EVENTS_H
#define WUI_TK_HOST_YASL_EVENTS_H

#include "wui_tk/view.h"

#include <yasl/keycodes.h>
#include <yasl/yasl.h>
#include <stdint.h>

static inline bool wui_tk_yasl_try_copy_text(void *userdata, const char *text)
{
    (void)userdata;
    return yasl_clipboard_set(YASL_CLIPBOARD, text) == 0;
}

static inline void wui_tk_yasl_request_paste(
    wui_tk_surface *ui, yasl_surface *native, enum yasl_selection selection)
{
    /* Rejected requests have no corresponding transfer event. */
    if ((!native || yasl_clipboard_request(native, selection) != 0) && ui && ui->impl.paste_count) {
        ui->impl.paste_count--;
    }
}

bool wui_tk_yasl_translate_scroll(
    const struct yasl_event *event, double scale, uint64_t time_ms, wui_tk_ui_event *out_event);
int wui_tk_yasl_translate_button(unsigned button);
uint32_t wui_tk_yasl_translate_mods(unsigned mods);
wui_tk_ui_key wui_tk_yasl_translate_key(enum yasl_key key, uint32_t *out_text);

#endif
