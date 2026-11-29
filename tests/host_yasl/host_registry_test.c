#include <assert.h>
#include <stdlib.h>

#include "wui_tk/host_yasl.h"
#include "wui_tk/host_yasl_testing.h"

/* The debugger reads the host registry to find a window. The lookup must give
 * the host that owns each window, and one host must leave without a change to
 * the other. */
int main(void)
{
    wui_tk_yasl_config config = { .size = { .x = 320, .y = 200 } };
    wui_tk_yasl_host a = {0};
    wui_tk_yasl_host b = {0};
    wui_tk_yasl_host_init(&a, NULL, &config, NULL);
    wui_tk_yasl_host_init(&b, NULL, &config, NULL);
    assert(wui_tk_yasl_host_registry_count() == 2);
    assert(wui_tk_yasl_host_registry_first() == &a);
    assert(wui_tk_yasl_host_registry_at(1) == &b);

    wui_tk_yasl_window *wa = wui_tk_yasl_window_create(&a, &(wui_tk_yasl_open_spec){0});
    wui_tk_yasl_window *wb = wui_tk_yasl_window_create(&b, &(wui_tk_yasl_open_spec){0});
    assert(wa && wb);
    assert(wui_tk_yasl_window_host(wa) == wui_tk_yasl_host_registry_at(0));
    assert(wui_tk_yasl_window_host(wb) == wui_tk_yasl_host_registry_at(1));

    wui_tk_yasl_host_registry_remove(&b);
    assert(wui_tk_yasl_host_registry_count() == 1);
    assert(wui_tk_yasl_host_registry_first() == &a);
    assert(wui_tk_yasl_window_host(wa) == &a);
    wui_tk_yasl_window_destroy(wb);

    wui_tk_yasl_host_registry_remove(&a);
    assert(wui_tk_yasl_host_registry_count() == 0);
    assert(wui_tk_yasl_host_registry_first() == NULL);
    wui_tk_yasl_window_destroy(wa);
    wui_tk_yasl_host_test_cleanup(&a);
    wui_tk_yasl_host_test_cleanup(&b);
    return 0;
}
