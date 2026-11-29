#define _GNU_SOURCE

#include "wui_tk/host_yasl.h"

#include <stdio.h>

/* Images and other binary payloads stay in memory. A dropped image reaches
 * the widget as a DROP event of its own type, and the widget keeps or shows
 * the bytes. */
const char *wui_tk_yasl_drop_save_image(
    const char *mime,
    const char *data,
    size_t len)
{
    (void)data;
    fprintf(stderr, "drop: type %s of %zu bytes stays in memory, not in a file\n",
            mime && mime[0] ? mime : "(none)", len);
    return NULL;
}

void wui_tk_yasl_drop_cleanup(void)
{
    /* A drop writes no file, so there is nothing to remove. */
}
