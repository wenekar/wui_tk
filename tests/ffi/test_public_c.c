/* Compiles the public C headers without any internal header directory on the include
 * path, and links the public font API. font.h comes first so that it must compile on its
 * own; the build gives this test only include/ (wui_tk_dep), never src/. */
#include "wui_tk/font.h"

#include "wui_tk/file_dialog.h"
#include "wui_tk/grid.h"
#include "wui_tk/host_yasl.h"
#include "wui_tk/wui_tk.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>

int main(void) {
    wui_tk_font_raster_modes modes = {0};
    assert(wui_tk_font_get_raster_modes(&modes) == WUI_TK_OK);
    assert(modes.hinting != NULL && modes.antialias != NULL);

    wui_tk_font_settings settings = {0};
    assert(wui_tk_font_get_settings(&settings) == WUI_TK_OK);
    assert(wui_tk_font_set_settings(&settings) == WUI_TK_OK);

    uint64_t epoch = 0u;
    assert(wui_tk_font_get_epoch(&epoch) == WUI_TK_OK);

    /* The remaining public functions only need to link here; test_font_public covers them. */
    wui_tk_status (*new_family_list)(wui_tk_font_family_list **) = wui_tk_font_new_family_list;
    void (*done_family_list)(wui_tk_font_family_list *) = wui_tk_font_done_family_list;
    wui_tk_status (*attach_file)(const char *, const wui_tk_font_attach_args *) =
        wui_tk_font_attach_file;
    wui_tk_status (*attach_memory)(const void *, size_t, const wui_tk_font_attach_args *) =
        wui_tk_font_attach_memory;
    wui_tk_status (*attach_dir)(const char *) = wui_tk_font_attach_dir;
    assert(new_family_list && done_family_list && attach_file && attach_memory && attach_dir);

    assert(wui_tk_file_dialog_show(NULL) == WUI_TK_ERR_INVALID_ARG);

    wui_tk_font_done();
    printf("test_public_c: ok\n");
    return 0;
}
