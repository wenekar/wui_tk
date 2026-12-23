#ifndef YASL_PRIVATE_COCOA_KEYMAP_H
#define YASL_PRIVATE_COCOA_KEYMAP_H

#include <stdbool.h>
#include <stdint.h>
#include "yasl/keycodes.h"

/* Returns the physical key of the macOS virtual key `code`, or YASL_KEY_UNKNOWN.
 * Set `iso` for a keyboard with the ISO layout. The key under Escape and the key
 * beside the left Shift key exchange their virtual keys on such a keyboard. */
enum yasl_key yasl_private_key_from_cocoa(uint32_t code, bool iso);
/* Returns true if the keyboard that sent the last key event has the ISO layout.
 * Call it on the main thread. */
bool yasl_private_cocoa_keyboard_is_iso(void);

#endif
