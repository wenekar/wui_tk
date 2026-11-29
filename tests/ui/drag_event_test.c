#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <string.h>

#include "wui_tk/view.h"

struct text_source {
    const char *text;
    size_t len;
};

static bool read_text(
    void *userdata,
    const char *mime,
    const char **data,
    size_t *len) {
    struct text_source *src = (struct text_source *)userdata;
    if (strcmp(mime, "text/plain;charset=utf-8") != 0) {
        return false;
    }
    *data = src->text;
    *len = src->len;
    return true;
}

static void refused_type_test(void) {
    static const char text[] = "hello";
    struct text_source src = { .text = text, .len = sizeof(text) - 1u };
    static const char *const offers[] = { "text/plain;charset=utf-8" };
    wui_tk_drop_source source = { .read = read_text, .userdata = &src };
    wui_tk_drag_event drag = {
        .mimes = offers,
        .mime_count = 1u,
        .source = &source,
    };
    const char *data = NULL;
    size_t len = 0u;
    assert(!wui_tk_drag_event_read(&drag, "text/uri-list", &data, &len));
    assert(!data && !len);
    assert(wui_tk_drag_event_read(&drag, "text/plain;charset=utf-8", &data, &len));
    assert(len == sizeof(text) - 1u && memcmp(data, text, len) == 0);
    drag.source = NULL;
    assert(!wui_tk_drag_event_read(&drag, "text/plain;charset=utf-8", &data, &len));
}

static void drop_event_payload_test(void) {
    static const char *const offers[] = { "text/uri-list", "text/plain" };
    wui_tk_drag_event drag = {
        .pos = { .x = 12, .y = 34 },
        .mimes = offers,
        .mime_count = 2u,
        .mime = "text/uri-list",
    };
    wui_tk_ui_event event = wui_tk_ui_event_drag(WUI_TK_EVENT_DROP, &drag, 7u);
    assert(event.kind == WUI_TK_EVENT_DROP);
    assert(event.time_ms == 7u);
    assert(event.data.drag.pos.x == 12 && event.data.drag.pos.y == 34);
    assert(event.data.drag.mime_count == 2u);
    assert(strcmp(event.data.drag.mimes[0], "text/uri-list") == 0);
    assert(strcmp(event.data.drag.mime, "text/uri-list") == 0);
    assert(wui_tk_drag_offers(&event.data.drag, "text/plain"));
    assert(!wui_tk_drag_offers(&event.data.drag, "image/png"));

    wui_tk_ui_event enter = wui_tk_ui_event_drag(WUI_TK_EVENT_DRAG_ENTER, &drag, 8u);
    assert(enter.kind == WUI_TK_EVENT_DRAG_ENTER);
    wui_tk_ui_event over = wui_tk_ui_event_drag(WUI_TK_EVENT_DRAG_OVER, &drag, 9u);
    assert(over.kind == WUI_TK_EVENT_DRAG_OVER);
    wui_tk_ui_event leave = wui_tk_ui_event_drag(WUI_TK_EVENT_DRAG_LEAVE, &drag, 10u);
    assert(leave.kind == WUI_TK_EVENT_DRAG_LEAVE);
}

static void drag_offers_star_test(void) {
    static const char *const offers[] = { "image/*" };
    wui_tk_drag_event drag = { .mimes = offers, .mime_count = 1u };
    assert(wui_tk_drag_offers(&drag, "image/png"));
    assert(wui_tk_drag_offers(&drag, "image/svg+xml"));
    assert(!wui_tk_drag_offers(&drag, "image/"));
    assert(!wui_tk_drag_offers(&drag, "image"));
    assert(!wui_tk_drag_offers(&drag, "text/plain"));

    static const char *const any[] = { "*" };
    drag.mimes = any;
    assert(wui_tk_drag_offers(&drag, "text/plain"));

    static const char *const exact[] = { "text/plain" };
    drag.mimes = exact;
    assert(wui_tk_drag_offers(&drag, "text/plain"));
    assert(!wui_tk_drag_offers(&drag, "text/uri-list"));
}

static void drag_offers_star_star_test(void) {
    static const char *const any[] = { "*/*" };
    wui_tk_drag_event drag = { .mimes = any, .mime_count = 1u };
    assert(wui_tk_drag_offers(&drag, "text/plain"));
    assert(wui_tk_drag_offers(&drag, "image/png"));
    assert(wui_tk_drag_offers(&drag, "text/plain;charset=utf-8"));

    static const char *const images[] = { "IMAGE/*" };
    drag.mimes = images;
    assert(wui_tk_drag_offers(&drag, "image/png"));
    assert(wui_tk_drag_offers(&drag, "image/svg+xml"));
    assert(!wui_tk_drag_offers(&drag, "text/plain"));

    static const char *const text[] = { "text/plain" };
    drag.mimes = text;
    assert(wui_tk_drag_offers(&drag, "text/plain;charset=utf-8"));
    assert(wui_tk_drag_offers(&drag, "TEXT/PLAIN"));
    assert(!wui_tk_drag_offers(&drag, "text/html"));
    static const char *const text_params[] = { "text/plain; charset=utf-8" };
    drag.mimes = text_params;
    assert(wui_tk_drag_offers(&drag, "text/plain"));
    assert(wui_tk_drag_offers(&drag, "Text/Plain"));
}

static void drag_offers_foreign_types_test(void) {
    static const char *const offers[] = { "*/*" };
    static const char *const accepted[] = {
        "text/uri-list", "image/png", "text/plain;charset=utf-8"
    };
    wui_tk_drag_event drag = { .mimes = offers, .mime_count = 1u };
    for (size_t i = 0u; i < sizeof(accepted) / sizeof(accepted[0]); i++) {
        assert(wui_tk_drag_offers(&drag, accepted[i]));
    }
}

int main(void) {
    refused_type_test();
    drop_event_payload_test();
    drag_offers_star_test();
    drag_offers_star_star_test();
    drag_offers_foreign_types_test();
    return 0;
}
