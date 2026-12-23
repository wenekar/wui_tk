#include "common/keyboard.h"
#include "platform/wayland/keymap.h"
#include "platform/x11/keymap.h"
#include "platform/cocoa/keymap.h"
#include "platform/cocoa/keycodes.h"
#include <assert.h>

int main(void)
{
    /* Same physical positions across native encodings, including keypad and
     * left/right modifiers. macOS A is code zero, which is not UNKNOWN. */
    assert(yasl_private_key_from_evdev(30) == YASL_KEY_A);
    assert(yasl_private_key_from_cocoa(kVK_ANSI_A, false) == YASL_KEY_A);
    assert(yasl_private_key_from_xkb_name("AC01") == YASL_KEY_A);
    assert(yasl_private_key_from_evdev(1) == YASL_KEY_ESCAPE);
    assert(yasl_private_key_from_cocoa(kVK_Escape, false) == YASL_KEY_ESCAPE);
    assert(yasl_private_key_from_xkb_name("ESC\0") == YASL_KEY_ESCAPE);
    assert(yasl_private_key_from_evdev(96) == YASL_KEY_KP_ENTER);
    assert(yasl_private_key_from_cocoa(kVK_ANSI_KeypadEnter, false) == YASL_KEY_KP_ENTER);
    assert(yasl_private_key_from_cocoa(kVK_Return, false) == YASL_KEY_ENTER);
    assert(yasl_private_key_from_evdev(100) == YASL_KEY_RIGHT_ALT);
    assert(yasl_private_key_from_cocoa(kVK_RightOption, false) == YASL_KEY_RIGHT_ALT);
    assert(yasl_private_key_from_evdev(42) == YASL_KEY_LEFT_SHIFT);
    assert(yasl_private_key_from_cocoa(kVK_Shift, false) == YASL_KEY_LEFT_SHIFT);
    assert(yasl_private_key_from_evdev(86) == YASL_KEY_ISO_BACKSLASH);
    assert(yasl_private_key_from_cocoa(kVK_ISO_Section, false) == YASL_KEY_ISO_BACKSLASH);
    /* The key under Escape and the key beside the left Shift key exchange their
     * virtual keys on an ISO keyboard. Every other key keeps its own. */
    assert(yasl_private_key_from_cocoa(kVK_ANSI_Grave, false) == YASL_KEY_GRAVE);
    assert(yasl_private_key_from_cocoa(kVK_ISO_Section, true) == YASL_KEY_GRAVE);
    assert(yasl_private_key_from_cocoa(kVK_ANSI_Grave, true) == YASL_KEY_ISO_BACKSLASH);
    assert(yasl_private_key_from_evdev(41) == YASL_KEY_GRAVE);
    for (uint32_t code = 0; code < 128; code++)
        if (code != kVK_ISO_Section && code != kVK_ANSI_Grave)
            assert(yasl_private_key_from_cocoa(code, true) ==
                   yasl_private_key_from_cocoa(code, false));
    assert(yasl_private_key_from_evdev(0) == YASL_KEY_UNKNOWN);
    assert(yasl_private_key_from_evdev(UINT32_MAX) == YASL_KEY_UNKNOWN);
    /* Function keys above F24 and the transport media keys exist on each
     * table that can name them. */
    assert(yasl_private_key_from_evdev(195) == YASL_KEY_F25);
    assert(yasl_private_key_from_evdev(196) == YASL_KEY_F26);
    assert(yasl_private_key_from_evdev(205) == YASL_KEY_F35);
    assert(yasl_private_key_from_evdev(164) == YASL_KEY_MEDIA_PLAY_PAUSE);
    assert(yasl_private_key_from_evdev(208) == YASL_KEY_MEDIA_FAST_FORWARD);
    assert(yasl_private_key_from_evdev(206) == YASL_KEY_UNKNOWN);
    assert(yasl_private_key_from_xkb_name("FK25") == YASL_KEY_F25);
    assert(yasl_private_key_from_xkb_name("FK26") == YASL_KEY_F26);
    assert(yasl_private_key_from_xkb_name("FK35") == YASL_KEY_F35);
    assert(yasl_private_key_from_xkb_name("I164") == YASL_KEY_MEDIA_PLAY_PAUSE);
    assert(yasl_private_key_from_cocoa(UINT32_MAX, false) == YASL_KEY_UNKNOWN);
    assert(yasl_private_key_from_xkb_name("ZZZZ") == YASL_KEY_UNKNOWN);
    assert(yasl_private_key_label(0x1f600) == 0x1f600);
    assert(yasl_private_key_label(0xd800) == 0 && yasl_private_key_label(0x110000) == 0);
    assert(yasl_private_key_label(0xf700) == 0 && yasl_private_key_label('\t') == 0);
    return 0;
}
