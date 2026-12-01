#ifndef YASL_PRIVATE_LINUX_XKB_COMPOSE_H
#define YASL_PRIVATE_LINUX_XKB_COMPOSE_H

#include <stdbool.h>
#include <stddef.h>
#include <xkbcommon/xkbcommon.h>
#include <xkbcommon/xkbcommon-compose.h>

struct yasl_linux_xkb_compose {
    struct xkb_compose_table *table;
    struct xkb_compose_state *state;
};

enum yasl_linux_compose_status {
    YASL_LINUX_COMPOSE_NOTHING = 0,
    YASL_LINUX_COMPOSE_COMPOSING,
    YASL_LINUX_COMPOSE_COMPOSED,
    YASL_LINUX_COMPOSE_CANCELLED,
};

struct xkb_context *yasl_linux_xkb_context_new(void);
bool yasl_linux_xkb_compose_init(struct yasl_linux_xkb_compose *c, struct xkb_context *ctx);
void yasl_linux_xkb_compose_destroy(struct yasl_linux_xkb_compose *c);
void yasl_linux_xkb_compose_reset(struct yasl_linux_xkb_compose *c);
enum yasl_linux_compose_status yasl_linux_xkb_compose_status(
    const struct yasl_linux_xkb_compose *c);
size_t yasl_linux_xkb_compose_utf8(const struct yasl_linux_xkb_compose *c,
                                   char *out, size_t cap);
/* Feeds one pressed keysym into the compose state without auto-resetting it.
 * When YASL_LINUX_COMPOSE_COMPOSED is returned and *out_len >= out_cap, call
 * yasl_linux_xkb_compose_utf8 with a larger buffer before resetting. */
enum yasl_linux_compose_status yasl_linux_xkb_compose_feed(
    struct yasl_linux_xkb_compose *c, xkb_keysym_t sym,
    char *out_utf8, size_t out_cap, size_t *out_len, xkb_keysym_t *out_sym);
const char *yasl_linux_dead_key_mark(xkb_keysym_t sym);
size_t yasl_linux_keysym_to_utf8(xkb_keysym_t sym, char *out, size_t cap);

#endif
