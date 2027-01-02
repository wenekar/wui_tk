/* White-box test hooks of the application runner in src/app/app.c. */

#ifndef WUI_TK_APP_TESTING_H
#define WUI_TK_APP_TESTING_H

#include "wui_tk/host_spi.h"

/* Makes later wui_tk_app_run() calls open their window through ops, as a window host that
 * reports the YASL surface kind, instead of through the built-in window hosts; NULL restores
 * the built-in hosts. The runner borrows ops until the next call. Call it while no
 * wui_tk_app_run() call is active. */
void wui_tk_app_set_test_window_ops(const wui_tk_app_window_ops *ops);

/* Borrows the active window on the run-loop thread until the runner
 * closes it. Returns NULL outside an active run. */
const wui_tk_app_window *wui_tk_app_test_window(void);

/* Returns whether the last frame on this thread reported GPU presentation
 * feedback support. A renderer can draw without a timing extension. */
bool wui_tk_app_test_has_gpu_feedback(void);

#endif /* WUI_TK_APP_TESTING_H */
