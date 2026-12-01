/**
 * @file
 * Desktop appearance preferences alongside windowing.
 *
 * Calls use the display's opening thread (the main thread on Cocoa). On Linux,
 * appearance queries use the D-Bus session bus when YASL is built with
 * libdbus-1; without it, queries fall back to GTK_THEME or return 0.
 */
#ifndef YASL_PRIVATE_DESKTOP_H
#define YASL_PRIVATE_DESKTOP_H

#include "common/types.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Appearance preference flags returned by yasl_private_display_appearance(). */
enum yasl_private_appearance : uint32_t {
    YASL_PRIVATE_APPEARANCE_DARK          = 1 << 0, /**< The user prefers dark colors. */
    YASL_PRIVATE_APPEARANCE_LIGHT         = 1 << 1, /**< The user prefers light colors. */
    YASL_PRIVATE_APPEARANCE_HIGH_CONTRAST = 1 << 2, /**< The user asks for higher contrast. */
};

/**
 * Returns the user's appearance preferences as a yasl_private_appearance
 * bitmask, or 0 for NULL, no preference, or no available source.
 *
 * Linux reads color-scheme and contrast from the XDG Settings portal, which
 * waits briefly for a reply, then falls back to the GTK_THEME variable. Cocoa
 * reads the effective appearance and the increase-contrast setting. Results are
 * not cached and no change notification is sent; query again when the window
 * gains focus.
 */
uint32_t yasl_private_display_appearance(struct yasl_private_display *d);

#ifdef __cplusplus
}
#endif

#endif /* YASL_PRIVATE_DESKTOP_H */
