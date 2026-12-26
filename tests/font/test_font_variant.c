/* Regression tests for FreeType variant-face selection: weight-named legacy
 * aliases ("JetBrains Mono Thin") must resolve to their own italic face, not
 * to the base family's italic file. */

#include "fc_pin.h"
#include "font/internal/cell_font.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

/* Total alpha coverage of the rendered 'H' glyph, like the manual probes. */
static double glyph_ink(wui_tk_font_session *session, const char *family, unsigned style) {
    wui_tk_font_set_family(session, family);
    wui_tk_font_instance *fi = wui_tk_font_instance_acquire(
        session, &(wui_tk_font_instance_desc){ .size = { .pt = 20 } });
    wui_tk_glyph g = {0};
    double sum = 0.0;
    if (fi && wui_tk_font_instance_render_glyph(fi, (uint32_t)'H', (uint16_t)style, &g) &&
        g.alpha && g.alpha[0]) {
        for (int i = 0; i < g.width * g.height; i++) {
            sum += g.alpha[0][i];
        }
        sum /= 255.0;
    }
    wui_tk_glyph_release(&g);
    if (fi) {
        wui_tk_font_instance_unref(fi);
    }
    return sum;
}

static const char *const k_variant_families[] = {
    "JetBrains Mono",
    "JetBrains Mono Thin"
};

static void run_probe_sequence(wui_tk_font_session *session, double out[2][2]) {
    for (int i = 0; i < 2; i++) {
        out[i][0] = glyph_ink(session, k_variant_families[i], 0u);
        out[i][1] = glyph_ink(session, k_variant_families[i], WUI_TK_FONT_STYLE_ITALIC);
    }
}

static void test_variant_face_selection(void) {
    wui_tk_font_session *session = NULL;
    assert(wui_tk_font_new_session(&session) == WUI_TK_OK);
    assert(wui_tk_cell_font_init(session));
    bool fc_pinned = wui_tk_test_fc_pin(session);

    double ink[2][2];
    run_probe_sequence(session, ink);
    double base_reg = ink[0][0], base_italic = ink[0][1];
    double thin_reg = ink[1][0], thin_italic = ink[1][1];

    /* Skip gracefully when the weight files are not installed: every lookup
     * then falls back to the same face and all four inks come out identical. */
    if (base_reg == thin_reg || base_reg == 0.0 || thin_reg == 0.0) {
        printf("test_font_variant: skipping variant-face test (JetBrains Mono weights not found)\n");
        wui_tk_test_fc_unpin(session, fc_pinned);
        wui_tk_font_done_session(session);
        return;
    }

    /* Each family's italic face must differ from its regular face, and the two
     * families must not share one italic face (the bug rendered 101.1 for the
     * italic 'H' of every weight-named alias). */
    assert(base_italic != base_reg);
    assert(thin_italic != thin_reg);
    assert(base_italic != thin_italic);

    /* Re-running the same sequence must repeat the exact ink values. */
    double again[2][2];
    run_probe_sequence(session, again);
    assert(again[0][0] == base_reg);
    assert(again[0][1] == base_italic);
    assert(again[1][0] == thin_reg);
    assert(again[1][1] == thin_italic);

    wui_tk_test_fc_unpin(session, fc_pinned);
    wui_tk_font_done_session(session);
}

int main(void) {
    test_variant_face_selection();
    printf("test_font_variant: all assertions passed\n");
    return 0;
}
