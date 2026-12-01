#include "common/private_desktop.h"
#include "common/backend.h"
#include "common/desktop.h"
#include "public_internal.h"

uint32_t yasl_private_display_appearance(struct yasl_private_display *d)
{
    return d ? desktop_appearance() : 0;
}

unsigned yasl_get_appearance(void)
{
    return yasl_public_owner() ? yasl_private_display_appearance(yasl_public_display()) : 0;
}

int yasl_get_double_click_ms(void)
{
    return yasl_public_display() && yasl_public_owner()
               ? yasl_private_display_double_click_ms(yasl_public_display())
               : YASL_PRIVATE_DOUBLE_CLICK_MS_DEFAULT;
}
