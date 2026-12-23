#include <Carbon/Carbon.h>

/* keycodes.h defines the virtual keys that Carbon also defines, so no file can
 * include both. */
#include "keymap.h"

bool yasl_private_cocoa_keyboard_is_iso(void)
{
    return KBGetLayoutType(LMGetKbdType()) == kKeyboardISO;
}
