/* Contract tests for the public font API: settings, family lists, attached fonts, and the
 * text epoch.
 *
 * WUI_TK_TEST_UNINSTALLED_TTF can name a font file whose family is not installed on the
 * system; the test then checks that attaching the file adds its family to the family list. */

#include "font/internal/shared.h"
#include "wui_tk/font.h"

#include <assert.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <threads.h>

static atomic_int wake_calls;

static void count_wake(void) {
    atomic_fetch_add(&wake_calls, 1);
}

static const char *system_ttf(void) {
    static const char *const paths[] = {
        "/usr/share/fonts/TTF/DejaVuSans.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
        "/usr/share/fonts/dejavu-sans-fonts/DejaVuSans.ttf",
        "/usr/share/fonts/liberation/LiberationSans-Regular.ttf",
        "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf",
        "/usr/share/fonts/noto/NotoSans-Regular.ttf",
        "/usr/share/fonts/truetype/noto/NotoSans-Regular.ttf",
        "/System/Library/Fonts/Supplemental/Arial.ttf",
        "C:/Windows/Fonts/arial.ttf"
    };
    for (size_t i = 0u; i < sizeof(paths) / sizeof(paths[0]); i++) {
        FILE *fp = fopen(paths[i], "rb");
        if (fp) {
            fclose(fp);
            return paths[i];
        }
    }
    return NULL;
}

static unsigned char *read_file(const char *path, size_t *out_len) {
    FILE *fp = fopen(path, "rb");
    assert(fp);
    assert(fseek(fp, 0, SEEK_END) == 0);
    long len = ftell(fp);
    assert(len > 0);
    assert(fseek(fp, 0, SEEK_SET) == 0);
    unsigned char *bytes = (unsigned char *)malloc((size_t)len);
    assert(bytes);
    assert(fread(bytes, 1u, (size_t)len, fp) == (size_t)len);
    fclose(fp);
    *out_len = (size_t)len;
    return bytes;
}

static uint64_t epoch_now(void) {
    uint64_t epoch = 0u;
    assert(wui_tk_font_get_epoch(&epoch) == WUI_TK_OK);
    return epoch;
}

static void test_settings_round_trip(void) {
    wui_tk_font_settings got;
    assert(wui_tk_font_set_settings(NULL) == WUI_TK_OK);
    assert(wui_tk_font_get_settings(&got) == WUI_TK_OK);
    assert(strcmp(got.family, WUI_TK_FONT_DEFAULT_FAMILY) == 0);
    assert(got.size_pt == WUI_TK_FONT_DEFAULT_SIZE_PT);
    assert(got.hinting == WUI_TK_FONT_HINT_AUTO);
    assert(got.antialias == WUI_TK_FONT_AA_AUTO);
    assert(!got.smoothing);
    assert(wui_tk_font_get_settings(NULL) == WUI_TK_ERR_INVALID_ARG);

    /* The settings copy the family, so the caller can overwrite its buffer right after the
     * call; sharing one buffer between the old and new settings must not hide a change. */
    char family[64];
    snprintf(family, sizeof family, "%s", "DejaVu Sans");
    const wui_tk_font_settings want = {
        .family = family,
        .size_pt = 12,
        .hinting = WUI_TK_FONT_HINT_SLIGHT,
        .antialias = WUI_TK_FONT_AA_GRAYSCALE,
        .smoothing = true,
    };
    uint64_t epoch = epoch_now();
    assert(wui_tk_font_set_settings(&want) == WUI_TK_OK);
    assert(epoch_now() > epoch);
    memset(family, 'x', sizeof family - 1u);
    family[sizeof family - 1u] = '\0';
    assert(wui_tk_font_get_settings(&got) == WUI_TK_OK);
    assert(strcmp(got.family, "DejaVu Sans") == 0);
    assert(got.size_pt == 12);
    assert(got.hinting == WUI_TK_FONT_HINT_SLIGHT);
    assert(got.antialias == WUI_TK_FONT_AA_GRAYSCALE);
    assert(got.smoothing);

    /* Identical settings do not reload the family or invalidate glyphs. */
    snprintf(family, sizeof family, "%s", "DejaVu Sans");
    epoch = epoch_now();
    assert(wui_tk_font_set_settings(&want) == WUI_TK_OK);
    assert(epoch_now() == epoch);

    /* A size change alone still invalidates cached text layout. */
    wui_tk_font_settings bigger = want;
    bigger.size_pt = 14;
    assert(wui_tk_font_set_settings(&bigger) == WUI_TK_OK);
    assert(epoch_now() > epoch);
    assert(wui_tk_font_set_settings(&want) == WUI_TK_OK);

    /* An undeclared enum value fails validation and changes nothing. */
    wui_tk_font_settings bad = want;
    bad.family = "Another Family";
    bad.hinting = (wui_tk_font_hint_style)99;
    assert(wui_tk_font_set_settings(&bad) == WUI_TK_ERR_INVALID_ARG);
    bad.hinting = WUI_TK_FONT_HINT_SLIGHT;
    bad.antialias = (wui_tk_font_aa_mode)99;
    assert(wui_tk_font_set_settings(&bad) == WUI_TK_ERR_INVALID_ARG);
    assert(wui_tk_font_get_settings(&got) == WUI_TK_OK);
    assert(strcmp(got.family, "DejaVu Sans") == 0);

    assert(wui_tk_font_set_settings(NULL) == WUI_TK_OK);
    assert(wui_tk_font_get_settings(&got) == WUI_TK_OK);
    assert(strcmp(got.family, WUI_TK_FONT_DEFAULT_FAMILY) == 0);
    assert(got.hinting == WUI_TK_FONT_HINT_AUTO);
}

static void test_family_list(void) {
    assert(wui_tk_font_new_family_list(NULL) == WUI_TK_ERR_INVALID_ARG);
    wui_tk_font_family_list *list = NULL;
    assert(wui_tk_font_new_family_list(&list) == WUI_TK_OK);
    assert(list);
    if (list->count == 0u) {
        printf("test_font_public: no installed families enumerated; skipping order checks\n");
    }
    for (size_t i = 0u; i < list->count; i++) {
        assert(list->names[i] && list->names[i][0] != '\0');
        if (i > 0u) {
            assert(strcasecmp(list->names[i - 1u], list->names[i]) <= 0);
        }
        for (size_t j = i + 1u; j < list->count; j++) {
            assert(strcmp(list->names[i], list->names[j]) != 0);
        }
    }
    wui_tk_font_done_family_list(list);
    wui_tk_font_done_family_list(NULL);
}

static void test_attach_validation(void) {
    static const unsigned char junk[64] = { 0 };
    const wui_tk_codepoint_range *no_ranges = NULL;
    assert(wui_tk_font_attach_file(NULL, NULL) == WUI_TK_ERR_INVALID_ARG);
    assert(wui_tk_font_attach_file("", NULL) == WUI_TK_ERR_INVALID_ARG);
    assert(wui_tk_font_attach_file("/nonexistent/wui_tk/missing.ttf", NULL) == WUI_TK_ERR_IO);
    assert(wui_tk_font_attach_file("/nonexistent/wui_tk/missing.ttf",
                                   &(wui_tk_font_attach_args){ .role = (wui_tk_font_role)99 }) ==
           WUI_TK_ERR_INVALID_ARG);
    assert(wui_tk_font_attach_file("/nonexistent/wui_tk/missing.ttf",
                                   &(wui_tk_font_attach_args){ .face_index = -1 }) ==
           WUI_TK_ERR_INVALID_ARG);
    assert(wui_tk_font_attach_file("/nonexistent/wui_tk/missing.ttf",
                                   &(wui_tk_font_attach_args){ .flags = 1u << 5 }) ==
           WUI_TK_ERR_INVALID_ARG);
    assert(wui_tk_font_attach_file("/nonexistent/wui_tk/missing.ttf",
                                   &(wui_tk_font_attach_args){
                                       .exclude_ranges = no_ranges,
                                       .exclude_range_count = 1u,
                                   }) == WUI_TK_ERR_INVALID_ARG);
    assert(wui_tk_font_attach_memory(NULL, sizeof junk, NULL) == WUI_TK_ERR_INVALID_ARG);
    assert(wui_tk_font_attach_memory(junk, 0u, NULL) == WUI_TK_ERR_INVALID_ARG);
    assert(wui_tk_font_attach_memory(junk, sizeof junk, NULL) == WUI_TK_ERR_VALIDATION);
    assert(wui_tk_font_get_epoch(NULL) == WUI_TK_ERR_INVALID_ARG);
}

/* Returns the memory font buffer, which must outlive wui_tk_cell_font_shutdown(). */
static unsigned char *test_attach_file_and_memory(void) {
    const char *ttf = system_ttf();
    if (!ttf) {
        printf("test_font_public: no system TrueType file found; skipping attach checks\n");
        return NULL;
    }
    uint64_t epoch = epoch_now();
    assert(wui_tk_font_attach_file(ttf, NULL) == WUI_TK_OK);
    assert(wui_tk_font_has_face(wui_tk_font_shared_system(), WUI_TK_FONT_REGULAR));
    assert(epoch_now() > epoch);

    size_t len = 0u;
    unsigned char *bytes = read_file(ttf, &len);
    epoch = epoch_now();
    const wui_tk_font_attach_args bold = {
        .role = WUI_TK_FONT_BOLD,
        .flags = WUI_TK_FONT_ATTACH_MERGE,
    };
    assert(wui_tk_font_attach_memory(bytes, len, &bold) == WUI_TK_OK);
    assert(wui_tk_font_has_face(wui_tk_font_shared_system(), WUI_TK_FONT_BOLD));
    assert(epoch_now() > epoch);
    return bytes;
}

static bool list_contains(const wui_tk_font_family_list *list, const char *name) {
    for (size_t i = 0u; i < list->count; i++) {
        if (strcmp(list->names[i], name) == 0) {
            return true;
        }
    }
    return false;
}

static void test_attach_registers_family(void) {
    const char *path = getenv("WUI_TK_TEST_UNINSTALLED_TTF");
    if (!path || path[0] == '\0') {
        printf("test_font_public: WUI_TK_TEST_UNINSTALLED_TTF unset; skipping family registration\n");
        return;
    }
    wui_tk_font_family_list *before = NULL;
    wui_tk_font_family_list *after = NULL;
    assert(wui_tk_font_new_family_list(&before) == WUI_TK_OK);
    const wui_tk_font_attach_args merge = { .flags = WUI_TK_FONT_ATTACH_MERGE };
    assert(wui_tk_font_attach_file(path, &merge) == WUI_TK_OK);
    assert(wui_tk_font_new_family_list(&after) == WUI_TK_OK);
    const char *added = NULL;
    for (size_t i = 0u; i < after->count && !added; i++) {
        if (!list_contains(before, after->names[i])) {
            added = after->names[i];
        }
    }
    assert(added != NULL);
    printf("test_font_public: attaching %s added family \"%s\"\n", path, added);
    wui_tk_font_done_family_list(before);
    wui_tk_font_done_family_list(after);
}

static void test_shared_begin_frame(void) {
    wui_tk_font_shared_begin_frame(2.0f);
    wui_tk_font_system *sys = wui_tk_font_shared_system();
    assert(sys);
    assert(wui_tk_font_system_get_dpr(sys) == 2.0f);
    wui_tk_font_shared_begin_frame(0.0f);
    assert(wui_tk_font_system_get_dpr(sys) == 2.0f);

    /* The scan worker calls the registered wake function once the scan finishes. */
    for (int i = 0; i < 1000 && atomic_load(&wake_calls) == 0; i++) {
        thrd_sleep(&(struct timespec){ .tv_nsec = 10 * 1000 * 1000 }, NULL);
    }
    assert(atomic_load(&wake_calls) == 1);
    assert(wui_tk_font_system_scan_is_ready(sys));
    wui_tk_font_shared_begin_frame(1.0f);
    assert(wui_tk_font_system_get_dpr(sys) == 1.0f);
}

int main(void) {
    /* Registered before anything creates the shared font system, whose creation starts the
     * system-font scan. */
    wui_tk_font_shared_set_wake(count_wake);
    assert(wui_tk_cell_font_init());
    test_settings_round_trip();
    test_family_list();
    test_attach_validation();
    unsigned char *memory_font = test_attach_file_and_memory();
    test_attach_registers_family();
    test_shared_begin_frame();

    /* The epoch never decreases, even though shutdown destroys the shared font system. */
    uint64_t before_shutdown = epoch_now();
    wui_tk_cell_font_shutdown();
    assert(epoch_now() >= before_shutdown);
    free(memory_font);
    printf("test_font_public: all assertions passed\n");
    return 0;
}
