#ifndef WUI_TK_TESTS_APP_SESSION_TRACE_H
#define WUI_TK_TESTS_APP_SESSION_TRACE_H

#include "../common/temp_path.h"
#include "wui_tk/session.h"

#include <assert.h>

/* Stop the runner's recording and return the saved trace. The caller frees the text. */
static char *read_session_trace(wui_tk_session *session) {
    wui_tk_session_stop(session);
    assert(!wui_tk_session_get_stats(session).dropped);
    char dir[PATH_MAX], path[PATH_MAX + 32];
    assert(wui_tk_test_temp_dir(dir, sizeof(dir), "wui-app-XXXXXX"));
    int n = snprintf(path, sizeof(path), "%s/session.json", dir);
    assert(n > 0 && (size_t)n < sizeof(path));
    assert(wui_tk_session_save(session, path) == WUI_TK_OK);
    char *trace = wui_tk_file_read(path, "app session");
    assert(trace);
    assert(remove(path) == 0);
#ifdef _WIN32
    assert(_rmdir(dir) == 0);
#else
    assert(rmdir(dir) == 0);
#endif
    return trace;
}

#endif
