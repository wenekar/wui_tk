#include "platform/linux/xkb_compose.h"

#include <locale.h>
#include <stdlib.h>
#include <string.h>
#include <xkbcommon/xkbcommon-keysyms.h>

/* libxkbcommon 1.6 and earlier do not name these keysyms. */
#ifndef XKB_KEY_dead_lowline
#define XKB_KEY_dead_lowline 0xfe90
#endif
#ifndef XKB_KEY_dead_aboveverticalline
#define XKB_KEY_dead_aboveverticalline 0xfe91
#endif
#ifndef XKB_KEY_dead_belowverticalline
#define XKB_KEY_dead_belowverticalline 0xfe92
#endif
#ifndef XKB_KEY_dead_longsolidusoverlay
#define XKB_KEY_dead_longsolidusoverlay 0xfe93
#endif

static const char *resolve_compose_locale(void)
{
    const char *locale = getenv("LC_ALL");
    if (!locale || !*locale)
        locale = getenv("LC_CTYPE");
    if (!locale || !*locale)
        locale = getenv("LANG");
    if (!locale || !*locale)
        locale = setlocale(LC_CTYPE, NULL);
    return (locale && *locale) ? locale : "C";
}

struct xkb_context *yasl_linux_xkb_context_new(void)
{
    return xkb_context_new(XKB_CONTEXT_NO_FLAGS);
}

bool yasl_linux_xkb_compose_init(struct yasl_linux_xkb_compose *c, struct xkb_context *ctx)
{
    if (!c)
        return false;
    *c = (struct yasl_linux_xkb_compose){0};
    if (!ctx)
        return false;

    const char *locale = resolve_compose_locale();
    struct xkb_compose_table *table = xkb_compose_table_new_from_locale(
        ctx, locale, XKB_COMPOSE_COMPILE_NO_FLAGS);
    if (!table && strcmp(locale, "C.UTF-8") != 0)
        table = xkb_compose_table_new_from_locale(ctx, "C.UTF-8", XKB_COMPOSE_COMPILE_NO_FLAGS);
    if (!table && strcmp(locale, "C") != 0)
        table = xkb_compose_table_new_from_locale(ctx, "C", XKB_COMPOSE_COMPILE_NO_FLAGS);
    if (!table)
        return false;

    struct xkb_compose_state *state = xkb_compose_state_new(table, XKB_COMPOSE_STATE_NO_FLAGS);
    if (!state) {
        xkb_compose_table_unref(table);
        return false;
    }
    c->table = table;
    c->state = state;
    return true;
}

void yasl_linux_xkb_compose_destroy(struct yasl_linux_xkb_compose *c)
{
    if (!c)
        return;
    if (c->state)
        xkb_compose_state_unref(c->state);
    if (c->table)
        xkb_compose_table_unref(c->table);
    *c = (struct yasl_linux_xkb_compose){0};
}

void yasl_linux_xkb_compose_reset(struct yasl_linux_xkb_compose *c)
{
    if (c && c->state)
        xkb_compose_state_reset(c->state);
}

static enum yasl_linux_compose_status map_compose_status(enum xkb_compose_status status)
{
    switch (status) {
    case XKB_COMPOSE_COMPOSING:
        return YASL_LINUX_COMPOSE_COMPOSING;
    case XKB_COMPOSE_COMPOSED:
        return YASL_LINUX_COMPOSE_COMPOSED;
    case XKB_COMPOSE_CANCELLED:
        return YASL_LINUX_COMPOSE_CANCELLED;
    case XKB_COMPOSE_NOTHING:
    default:
        return YASL_LINUX_COMPOSE_NOTHING;
    }
}

enum yasl_linux_compose_status yasl_linux_xkb_compose_status(
    const struct yasl_linux_xkb_compose *c)
{
    if (!c || !c->state)
        return YASL_LINUX_COMPOSE_NOTHING;
    return map_compose_status(xkb_compose_state_get_status(c->state));
}

size_t yasl_linux_xkb_compose_utf8(const struct yasl_linux_xkb_compose *c,
                                   char *out, size_t cap)
{
    if (out && cap > 0)
        out[0] = '\0';
    if (!c || !c->state)
        return 0;
    int len = xkb_compose_state_get_utf8(c->state, NULL, 0);
    if (len <= 0)
        return 0;
    if (out && cap > (size_t)len) {
        if (xkb_compose_state_get_utf8(c->state, out, cap) < 0) {
            out[0] = '\0';
            return 0;
        }
    }
    return (size_t)len;
}

enum yasl_linux_compose_status yasl_linux_xkb_compose_feed(
    struct yasl_linux_xkb_compose *c, xkb_keysym_t sym,
    char *out_utf8, size_t out_cap, size_t *out_len, xkb_keysym_t *out_sym)
{
    if (out_utf8 && out_cap > 0)
        out_utf8[0] = '\0';
    if (out_len)
        *out_len = 0;
    if (out_sym)
        *out_sym = XKB_KEY_NoSymbol;
    if (!c || !c->state || sym == XKB_KEY_NoSymbol)
        return YASL_LINUX_COMPOSE_NOTHING;

    /* Modifier presses return IGNORED while keeping any active compose sequence. */
    if (xkb_compose_state_feed(c->state, sym) != XKB_COMPOSE_FEED_ACCEPTED)
        return YASL_LINUX_COMPOSE_NOTHING;

    enum yasl_linux_compose_status status =
        map_compose_status(xkb_compose_state_get_status(c->state));
    if (status == YASL_LINUX_COMPOSE_COMPOSED) {
        if (out_sym)
            *out_sym = xkb_compose_state_get_one_sym(c->state);
        size_t len = yasl_linux_xkb_compose_utf8(c, out_utf8, out_cap);
        if (out_len)
            *out_len = len;
    }
    return status;
}

const char *yasl_linux_dead_key_mark(xkb_keysym_t sym)
{
    /* Table lookup avoids duplicate switch labels for aliased XKB keysyms. */
    static const struct {
        xkb_keysym_t keysym;
        const char *mark;
    } marks[] = {
        {XKB_KEY_dead_grave, "`"}, {XKB_KEY_dead_acute, "\xc2\xb4"},
        {XKB_KEY_dead_circumflex, "^"}, {XKB_KEY_dead_tilde, "~"},
        {XKB_KEY_dead_perispomeni, "~"}, {XKB_KEY_dead_macron, "\xc2\xaf"},
        {XKB_KEY_dead_breve, "\xcb\x98"}, {XKB_KEY_dead_abovedot, "\xcb\x99"},
        {XKB_KEY_dead_diaeresis, "\xc2\xa8"}, {XKB_KEY_dead_abovering, "\xcb\x9a"},
        {XKB_KEY_dead_doubleacute, "\xcb\x9d"}, {XKB_KEY_dead_caron, "\xcb\x87"},
        {XKB_KEY_dead_cedilla, "\xc2\xb8"}, {XKB_KEY_dead_ogonek, "\xcb\x9b"},
        {XKB_KEY_dead_iota, "\xcd\x85"}, {XKB_KEY_dead_belowdot, "\xcc\xa3"},
        {XKB_KEY_dead_hook, "\xcc\x89"}, {XKB_KEY_dead_horn, "\xcc\x9b"},
        {XKB_KEY_dead_stroke, "/"}, {XKB_KEY_dead_abovecomma, "\xcc\x93"},
        {XKB_KEY_dead_abovereversedcomma, "\xcc\x94"}, {XKB_KEY_dead_doublegrave, "\xcc\x8f"},
        {XKB_KEY_dead_belowring, "\xcc\xa5"}, {XKB_KEY_dead_belowmacron, "\xcc\xb1"},
        {XKB_KEY_dead_belowcircumflex, "\xcc\xad"}, {XKB_KEY_dead_belowtilde, "\xcc\xb0"},
        {XKB_KEY_dead_belowbreve, "\xcc\xae"}, {XKB_KEY_dead_belowdiaeresis, "\xcc\xa4"},
        {XKB_KEY_dead_invertedbreve, "\xcc\xaf"}, {XKB_KEY_dead_belowcomma, "\xcc\xa6"},
        {XKB_KEY_dead_currency, "\xc2\xa4"}, {XKB_KEY_dead_lowline, "_"},
        {XKB_KEY_dead_aboveverticalline, "\xcc\x8d"}, {XKB_KEY_dead_belowverticalline, "\xcc\xa9"},
        {XKB_KEY_dead_longsolidusoverlay, "\xcc\xb8"}, {XKB_KEY_dead_psili, "\xcc\x93"},
        {XKB_KEY_dead_dasia, "\xcc\x94"}, {XKB_KEY_dead_voiced_sound, "\xe3\x82\x9b"},
        {XKB_KEY_dead_semivoiced_sound, "\xe3\x82\x9c"},
    };
    for (size_t i = 0; i < sizeof(marks) / sizeof(marks[0]); i++) {
        if (marks[i].keysym == sym)
            return marks[i].mark;
    }
    return NULL;
}

size_t yasl_linux_keysym_to_utf8(xkb_keysym_t sym, char *out, size_t cap)
{
    if (out && cap > 0)
        out[0] = '\0';
    if (sym == XKB_KEY_NoSymbol || !out || cap < 2)
        return 0;

    char buf[8];
    int written = xkb_keysym_to_utf8(sym, buf, sizeof(buf));
    if (written <= 1)
        return 0;
    size_t len = (size_t)(written - 1);
    /* Control characters belong to key events rather than text insertion. */
    if ((unsigned char)buf[0] < 0x20 || (unsigned char)buf[0] == 0x7f)
        return 0;
    if (len >= cap)
        return 0;
    memcpy(out, buf, len + 1);
    return len;
}
