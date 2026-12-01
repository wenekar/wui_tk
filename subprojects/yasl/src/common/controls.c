#include "public_internal.h"

#include <errno.h>

int yasl_get_monitor_count(void)
{
    struct yasl_private_display *d = yasl_public_display();
    if (!d || !d->ops->display_monitors)
        return 0;
    int count = d->ops->display_monitors(d, NULL, 0);
    return count > 0 ? count : 0;
}

/* One query fills a bounded table, because a display has few monitors. */
#define MONITOR_MAX 16
int yasl_get_monitor(int index, struct yasl_monitor_info *out)
{
    struct yasl_private_display *d = yasl_public_display();
    if (!d || !d->ops->display_monitors)
        return yasl_public_error(ENOTSUP);
    if (!out || index < 0 || index >= MONITOR_MAX)
        return yasl_public_error(EINVAL);
    struct yasl_monitor_info all[MONITOR_MAX];
    int count = d->ops->display_monitors(d, all, MONITOR_MAX);
    if (index >= count)
        return yasl_public_error(EINVAL);
    *out = all[index];
    return 0;
}

int yasl_get_primary_monitor(struct yasl_monitor_info *out)
{
    if (!out)
        return yasl_public_error(EINVAL);
    int count = yasl_get_monitor_count();
    struct yasl_private_display *d = yasl_public_display();
    if (!d || !d->ops->display_monitors)
        return yasl_public_error(ENOTSUP);
    for (int i = 0; i < count && i < MONITOR_MAX; i++) {
        struct yasl_monitor_info info;
        if (yasl_get_monitor(i, &info) == 0 && info.primary) {
            *out = info;
            return 0;
        }
    }
    /* A platform that lists no flag still has one monitor that owns the origin. */
    if (count == 1 && yasl_get_monitor(0, out) == 0)
        return 0;
    return yasl_public_error(ENOENT);
}

int yasl_surface_get_position(const yasl_surface *s, int *x, int *y)
{
    if (!yasl_public_surface((yasl_surface *)s, false))
        return -errno;
    if (!x || !y)
        return yasl_public_error(EINVAL);
    if (!s->display->ops->surface_get_position)
        return yasl_public_error(ENOTSUP);
    struct yasl_private_vector2i pos;
    if (!s->display->ops->surface_get_position(s, &pos))
        return yasl_public_error(errno ? errno : ENOTSUP);
    *x = pos.x;
    *y = pos.y;
    return 0;
}

int yasl_surface_client_to_screen(const yasl_surface *s, double x, double y,
                                  double *screen_x, double *screen_y)
{
    if (!yasl_public_surface((yasl_surface *)s, false))
        return -errno;
    if (!screen_x || !screen_y)
        return yasl_public_error(EINVAL);
    int left, top;
    int result = yasl_surface_get_position(s, &left, &top);
    if (result < 0)
        return result;
    *screen_x = (double)left + x;
    *screen_y = (double)top + y;
    return 0;
}
