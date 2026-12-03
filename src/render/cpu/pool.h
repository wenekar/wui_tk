/* Internal CPU worker thread pool for parallel cell-grid rasterization. */

#ifndef WUI_TK_RENDER_CPU_POOL_H
#define WUI_TK_RENDER_CPU_POOL_H

#define WUI_TK_POOL_WORKERS_MAX 15
#define WUI_TK_POOL_SERIAL_CELLS 1024

#include "wui_tk/font.h"

struct wui_tk_pool;

typedef void (*wui_tk_pool_fn)(void *ctx, int worker, int begin, int end);
typedef void (*wui_tk_pool_each_fn)(void *ctx, int worker);

struct wui_tk_pool *wui_tk_pool_create(int workers, wui_tk_font_session *fonts);
void wui_tk_pool_destroy(struct wui_tk_pool *p);
int wui_tk_pool_workers(const struct wui_tk_pool *p);
int wui_tk_pool_default_workers(void);
void wui_tk_pool_run(struct wui_tk_pool *p, int n, int grain, wui_tk_pool_fn fn, void *ctx);
void wui_tk_pool_each(struct wui_tk_pool *p, wui_tk_pool_each_fn fn, void *ctx);

#endif /* WUI_TK_RENDER_CPU_POOL_H */
