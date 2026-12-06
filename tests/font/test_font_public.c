/* Contract tests for the public font API: settings, raster mode tables, family lists,
 * attached fonts, directory attachments, teardown, and the text epoch.
 *
 * WUI_TK_TEST_UNINSTALLED_TTF can name a font file whose family is not installed on the
 * system; the tests then check that attaching the file's directory adds the family to
 * the family list and that a configured family resolves to the file after the
 * attachment. The Lucide.ttf fixture declares the family "lucide". */
#include "wui_tk/font.h"
#include "font/internal/shared.h"
#include "font/internal/cell_font.h"
#include "font/internal/font_system.h"
#include "wui_tk/unicode.h"

#include <assert.h>
#include <limits.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <threads.h>
#include <unistd.h>

#define TEST_DIR_NAME "wui_tk_test_font_attach"

static atomic_int wake_calls;
static const char *test_argv0;
/* Family that the fixture directory added, discovered by comparing the family list
 * before and after the first attachment. Empty when the fixture is unavailable. */
static char fixture_family[128];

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

static uint64_t epoch_now(const wui_tk_font_session *session) {
    uint64_t epoch = 0u;
    assert(wui_tk_font_get_epoch(session, &epoch) == WUI_TK_OK);
    return epoch;
}

static bool list_contains(const wui_tk_font_family_list *list, const char *name) {
    for (size_t i = 0u; i < list->count; i++) {
        if (strcmp(list->names[i], name) == 0) {
            return true;
        }
    }
    return false;
}

/* Returns the directory that contains the WUI_TK_TEST_UNINSTALLED_TTF fixture, or NULL
 * when the variable is unset or names a bare file name. */
static const char *fixture_dir(void) {
    static char dir[PATH_MAX];
    const char *ttf = getenv("WUI_TK_TEST_UNINSTALLED_TTF");
    if (!ttf || ttf[0] == '\0') {
        return NULL;
    }
    const char *slash = strrchr(ttf, '/');
    if (!slash || slash == ttf) {
        return NULL;
    }
    size_t len = (size_t)(slash - ttf);
    if (len >= sizeof dir) {
        return NULL;
    }
    memcpy(dir, ttf, len);
    dir[len] = '\0';
    return dir;
}

static void test_done_before_init(void) {
    assert(wui_tk_font_new_session(NULL) == WUI_TK_ERR_INVALID_ARG);
    wui_tk_font_done_session(NULL);

    wui_tk_font_session *s = NULL;
    assert(wui_tk_font_new_session(&s) == WUI_TK_OK);
    assert(s != NULL);
    uint64_t epoch = epoch_now(s);
    assert(epoch >= 1u);
    wui_tk_font_done_session(s);
}

static void test_settings_round_trip(wui_tk_font_session *session) {
    wui_tk_font_settings got;
    assert(wui_tk_font_set_settings(NULL, NULL) == WUI_TK_ERR_INVALID_ARG);
    assert(wui_tk_font_get_settings(NULL, &got) == WUI_TK_ERR_INVALID_ARG);
    assert(wui_tk_font_set_settings(session, NULL) == WUI_TK_OK);
    assert(wui_tk_font_get_settings(session, &got) == WUI_TK_OK);
    assert(strcmp(got.cell_family, WUI_TK_FONT_DEFAULT_FAMILY) == 0);
    assert(got.cell_size_pt == WUI_TK_FONT_DEFAULT_SIZE_PT);
    assert(got.hinting == WUI_TK_FONT_HINT_AUTO);
    assert(got.antialias == WUI_TK_FONT_AA_AUTO);
    assert(!got.smoothing);
    assert(wui_tk_font_get_settings(session, NULL) == WUI_TK_ERR_INVALID_ARG);

    /* The settings copy the family, so the caller can overwrite its buffer right after the
     * call; sharing one buffer between the old and new settings must not hide a change. */
    char family[64];
    snprintf(family, sizeof family, "%s", "DejaVu Sans");
    const wui_tk_font_settings want = {
        .cell_family = family,
        .cell_size_pt = 12,
        .hinting = WUI_TK_FONT_HINT_SLIGHT,
        .antialias = WUI_TK_FONT_AA_GRAYSCALE,
        .smoothing = true,
    };
    uint64_t epoch = epoch_now(session);
    assert(wui_tk_font_set_settings(session, &want) == WUI_TK_OK);
    assert(epoch_now(session) > epoch);
    memset(family, 'x', sizeof family - 1u);
    family[sizeof family - 1u] = '\0';
    assert(wui_tk_font_get_settings(session, &got) == WUI_TK_OK);
    assert(strcmp(got.cell_family, "DejaVu Sans") == 0);
    assert(got.cell_size_pt == 12);
    assert(got.hinting == WUI_TK_FONT_HINT_SLIGHT);
    assert(got.antialias == WUI_TK_FONT_AA_GRAYSCALE);
    assert(got.smoothing);

    /* Identical settings do not reload the family or invalidate glyphs. */
    snprintf(family, sizeof family, "%s", "DejaVu Sans");
    epoch = epoch_now(session);
    assert(wui_tk_font_set_settings(session, &want) == WUI_TK_OK);
    assert(epoch_now(session) == epoch);

    /* A size change alone still invalidates cached text layout. */
    wui_tk_font_settings bigger = want;
    bigger.cell_size_pt = 14;
    assert(wui_tk_font_set_settings(session, &bigger) == WUI_TK_OK);
    assert(epoch_now(session) > epoch);
    assert(wui_tk_font_set_settings(session, &want) == WUI_TK_OK);

    /* An undeclared enum value fails validation and changes nothing. */
    wui_tk_font_settings bad = want;
    bad.cell_family = "Another Family";
    bad.hinting = (wui_tk_font_hint_style)99;
    assert(wui_tk_font_set_settings(session, &bad) == WUI_TK_ERR_INVALID_ARG);
    bad.hinting = WUI_TK_FONT_HINT_SLIGHT;
    bad.antialias = (wui_tk_font_aa_mode)99;
    assert(wui_tk_font_set_settings(session, &bad) == WUI_TK_ERR_INVALID_ARG);
    assert(wui_tk_font_get_settings(session, &got) == WUI_TK_OK);
    assert(strcmp(got.cell_family, "DejaVu Sans") == 0);

    assert(wui_tk_font_set_settings(session, NULL) == WUI_TK_OK);
    assert(wui_tk_font_get_settings(session, &got) == WUI_TK_OK);
    assert(strcmp(got.cell_family, WUI_TK_FONT_DEFAULT_FAMILY) == 0);
    assert(got.hinting == WUI_TK_FONT_HINT_AUTO);
}

#ifndef WUI_TK_USE_CORETEXT
/* Asserts that canonical appears in the table and that alias appears later with the
 * same enum value, so one-choice-per-value iteration reports the canonical name. */
static void expect_alias_after(const wui_tk_enum_name *table, const char *canonical,
                               const char *alias) {
    long canonical_at = -1, alias_at = -1;
    long i = 0;
    for (; table[i].name; i++) {
        if (strcmp(table[i].name, canonical) == 0) {
            canonical_at = i;
        }
        if (strcmp(table[i].name, alias) == 0) {
            alias_at = i;
        }
    }
    assert(canonical_at >= 0);
    assert(alias_at > canonical_at);
    assert(table[canonical_at].value == table[alias_at].value);
}
#endif

static void test_raster_modes(void) {
    assert(wui_tk_font_get_raster_modes(NULL) == WUI_TK_ERR_INVALID_ARG);
    wui_tk_font_raster_modes modes;
    assert(wui_tk_font_get_raster_modes(&modes) == WUI_TK_OK);
    assert(modes.hinting && modes.antialias);
    assert(modes.hinting[0].value == WUI_TK_FONT_HINT_AUTO);
    assert(modes.antialias[0].value == WUI_TK_FONT_AA_AUTO);
    assert(strcmp(modes.hinting[0].name, "auto") == 0);
    assert(strcmp(modes.antialias[0].name, "auto") == 0);

#ifdef WUI_TK_USE_CORETEXT
    /* Core Text only distinguishes quantized from unquantized outline placement and
     * grayscale from 1-bit coverage, so the other styles and modes are not offered. */
    assert(strcmp(modes.hinting[1].name, "none") == 0);
    assert(strcmp(modes.hinting[2].name, "off") == 0);
    assert(modes.hinting[3].name == NULL);
    assert(strcmp(modes.antialias[1].name, "grayscale") == 0);
    assert(strcmp(modes.antialias[2].name, "mono") == 0);
    assert(modes.antialias[3].name == NULL);
#else
    expect_alias_after(modes.hinting, "none", "off");
    expect_alias_after(modes.hinting, "slight", "light");
    expect_alias_after(modes.hinting, "medium", "medium hinting");
    expect_alias_after(modes.hinting, "full", "normal");
    expect_alias_after(modes.antialias, "grayscale", "gray");
    expect_alias_after(modes.antialias, "rgb", "subpixel");
    expect_alias_after(modes.antialias, "rgb", "lcd");
    expect_alias_after(modes.antialias, "vrgb", "vertical-rgb");
    expect_alias_after(modes.antialias, "vbgr", "vertical-bgr");
    expect_alias_after(modes.antialias, "mono", "monochrome");
    expect_alias_after(modes.antialias, "mono", "aliased");
#endif

    /* Every entry names a declared enum value, and no name repeats in a table even with
     * different letter case, so a case-insensitive lookup has one answer. */
    for (const wui_tk_enum_name *n = modes.hinting; n->name; n++) {
        assert(n->value >= WUI_TK_FONT_HINT_AUTO && n->value <= WUI_TK_FONT_HINT_FULL);
        for (const wui_tk_enum_name *m = n + 1; m->name; m++) {
            assert(strcasecmp(n->name, m->name) != 0);
        }
    }
    for (const wui_tk_enum_name *n = modes.antialias; n->name; n++) {
        assert(n->value >= WUI_TK_FONT_AA_AUTO && n->value <= WUI_TK_FONT_AA_MONO);
        for (const wui_tk_enum_name *m = n + 1; m->name; m++) {
            assert(strcasecmp(n->name, m->name) != 0);
        }
    }
}

/* Creates an empty directory beside the test executable for the attachment that
 * registers no font files, and returns false when no writable directory is available. */
static bool test_scratch_dir(char *out, size_t cap) {
    char base[PATH_MAX];
    const char *argv0 = test_argv0;
    if (argv0 && strchr(argv0, '/')) {
        size_t len = (size_t)((strrchr(argv0, '/') + 1) - argv0);
        if (len >= sizeof base) {
            return false;
        }
        memcpy(base, argv0, len);
        base[len] = '\0';
    } else {
        snprintf(base, sizeof base, "%s", "./");
    }
    int n = snprintf(out, cap, "%s" TEST_DIR_NAME, base);
    if (n < 0 || (size_t)n >= cap) {
        return false;
    }
    if (mkdir(out, 0700) != 0) {
        struct stat st;
        /* A leftover empty directory from an interrupted run still works. */
        if (stat(out, &st) != 0 || !S_ISDIR(st.st_mode)) {
            return false;
        }
    }
    return true;
}

static void test_attach_dir(wui_tk_font_session *session) {
    assert(wui_tk_font_attach_dir(NULL, "/tmp") == WUI_TK_ERR_INVALID_ARG);
    assert(wui_tk_font_attach_dir(session, NULL) == WUI_TK_ERR_INVALID_ARG);
    assert(wui_tk_font_attach_dir(session, "") == WUI_TK_ERR_INVALID_ARG);
    assert(wui_tk_font_attach_dir(session, "/nonexistent/wui_tk/missing-dir") == WUI_TK_ERR_IO);
    assert(wui_tk_font_shared_system_peek(session) == NULL);

    const char *dir = fixture_dir();
    if (!dir) {
        printf("test_font_public: WUI_TK_TEST_UNINSTALLED_TTF unset; skipping directory attachment\n");
        return;
    }

    /* The configured family is unavailable until the fixture directory is attached,
     * so the stack measures a fallback family first. The size is applied before the
     * family, so the metrics difference isolates the family change. */
    assert(wui_tk_font_set_settings(session, &(wui_tk_font_settings){
               .cell_size_pt = 12,
               .hinting = WUI_TK_FONT_HINT_SLIGHT,
               .antialias = WUI_TK_FONT_AA_GRAYSCALE,
           }) == WUI_TK_OK);
    assert(wui_tk_font_set_settings(session, &(wui_tk_font_settings){
               .cell_family = "lucide",
               .cell_size_pt = 12,
               .hinting = WUI_TK_FONT_HINT_SLIGHT,
               .antialias = WUI_TK_FONT_AA_GRAYSCALE,
           }) == WUI_TK_OK);
    wui_tk_cell_metrics before = wui_tk_font_thread_cell_metrics();
    wui_tk_font_family_list *families_before = NULL;
    assert(wui_tk_font_new_family_list(session, &families_before) == WUI_TK_OK);

    uint64_t epoch = epoch_now(session);
    assert(wui_tk_font_attach_dir(session, dir) == WUI_TK_OK);
    assert(wui_tk_font_shared_system_peek(session) == NULL);
    assert(epoch_now(session) > epoch);

    /* Enumeration sees the attached families before any metrics query. */
    wui_tk_font_family_list *families_after = NULL;
    assert(wui_tk_font_new_family_list(session, &families_after) == WUI_TK_OK);
    const char *added = NULL;
    for (size_t i = 0u; i < families_after->count && !added; i++) {
        if (!list_contains(families_before, families_after->names[i])) {
            added = families_after->names[i];
        }
    }
    assert(added != NULL);
    snprintf(fixture_family, sizeof fixture_family, "%s", added);
    printf("test_font_public: attaching %s added family \"%s\"\n", dir, added);
    wui_tk_font_done_family_list(families_before);
    wui_tk_font_done_family_list(families_after);

    /* The same configured family now resolves to the attached file; no settings
     * change intervenes. */
    wui_tk_cell_metrics after = wui_tk_font_thread_cell_metrics();
    printf("test_font_public: cell metrics before attach %dx%d, after attach %dx%d\n",
           before.cell_w, before.cell_h, after.cell_w, after.cell_h);
    assert(after.cell_w != before.cell_w || after.cell_h != before.cell_h ||
           after.baseline != before.baseline);
    wui_tk_font_instance *fi = wui_tk_font_instance_acquire(session, &(wui_tk_font_instance_desc){0});
    assert(fi);
    const wui_tk_cell_metrics *m = wui_tk_font_instance_metrics(fi);
    assert(m->cell_w == after.cell_w && m->cell_h == after.cell_h);
    wui_tk_font_instance_unref(fi);

    /* A second attachment of a directory without supported font files succeeds
     * and changes nothing. */
    char empty[PATH_MAX];
    if (test_scratch_dir(empty, sizeof empty)) {
        epoch = epoch_now(session);
        assert(wui_tk_font_attach_dir(session, empty) == WUI_TK_OK);
        assert(wui_tk_font_shared_system_peek(session) == NULL);
        assert(epoch_now(session) == epoch);
        assert(rmdir(empty) == 0);
    } else {
        printf("test_font_public: no writable directory for the empty attachment check; skipping\n");
    }

    /* Repeating an attachment registers no duplicate faces and changes nothing. */
    epoch = epoch_now(session);
    assert(wui_tk_font_attach_dir(session, dir) == WUI_TK_OK);
    assert(wui_tk_font_shared_system_peek(session) == NULL);
    assert(epoch_now(session) == epoch);

    assert(wui_tk_font_set_settings(session, NULL) == WUI_TK_OK);
}

static void test_settings_alloc_failure(wui_tk_font_session *session) {
    const wui_tk_font_settings base = {
        .cell_family = "DejaVu Sans",
        .cell_size_pt = 12,
        .hinting = WUI_TK_FONT_HINT_SLIGHT,
        .antialias = WUI_TK_FONT_AA_GRAYSCALE,
        .smoothing = true,
    };
    assert(wui_tk_font_set_settings(session, &base) == WUI_TK_OK);

    /* The staged family copy fails, so the combined family and size update fails
     * before any configuration or cache invalidation happens. */
    const wui_tk_font_settings want = {
        .cell_family = "Another Family",
        .cell_size_pt = 14,
        .hinting = WUI_TK_FONT_HINT_FULL,
        .antialias = WUI_TK_FONT_AA_RGB,
    };
    uint64_t epoch = epoch_now(session);
    wui_tk_font_test_stage_family_fail(session, 1);
    assert(wui_tk_font_set_settings(session, &want) == WUI_TK_ERR_OUT_OF_MEMORY);
    wui_tk_font_test_stage_family_fail(session, -1);
    assert(epoch_now(session) == epoch);
    wui_tk_font_settings got;
    assert(wui_tk_font_get_settings(session, &got) == WUI_TK_OK);
    assert(strcmp(got.cell_family, "DejaVu Sans") == 0);
    assert(got.cell_size_pt == 12);
    assert(got.hinting == WUI_TK_FONT_HINT_SLIGHT);
    assert(got.antialias == WUI_TK_FONT_AA_GRAYSCALE);
    assert(got.smoothing);

    assert(wui_tk_font_set_settings(session, &want) == WUI_TK_OK);
    assert(epoch_now(session) > epoch);
    assert(wui_tk_font_get_settings(session, &got) == WUI_TK_OK);
    assert(strcmp(got.cell_family, "Another Family") == 0);
    assert(got.cell_size_pt == 14);
    assert(wui_tk_font_set_settings(session, NULL) == WUI_TK_OK);
}

static void test_family_list(wui_tk_font_session *session) {
    assert(wui_tk_font_new_family_list(NULL, NULL) == WUI_TK_ERR_INVALID_ARG);
    assert(wui_tk_font_new_family_list(session, NULL) == WUI_TK_ERR_INVALID_ARG);
    wui_tk_font_family_list *list = NULL;
    assert(wui_tk_font_new_family_list(NULL, &list) == WUI_TK_ERR_INVALID_ARG);
    assert(wui_tk_font_new_family_list(session, &list) == WUI_TK_OK);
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

static void test_attach_validation(wui_tk_font_session *session) {
    static const unsigned char junk[64] = { 0 };
    const wui_tk_codepoint_range *no_ranges = NULL;
    uint64_t epoch = 0u;
    assert(wui_tk_font_attach_file(NULL, "/nonexistent/wui_tk/missing.ttf", NULL) == WUI_TK_ERR_INVALID_ARG);
    assert(wui_tk_font_attach_file(session, NULL, NULL) == WUI_TK_ERR_INVALID_ARG);
    assert(wui_tk_font_attach_file(session, "", NULL) == WUI_TK_ERR_INVALID_ARG);
    assert(wui_tk_font_attach_file(session, "/nonexistent/wui_tk/missing.ttf", NULL) == WUI_TK_ERR_IO);
    assert(wui_tk_font_attach_file(session, "/nonexistent/wui_tk/missing.ttf",
                                   &(wui_tk_font_attach_args){ .role = (wui_tk_font_role)99 }) ==
           WUI_TK_ERR_INVALID_ARG);
    assert(wui_tk_font_attach_file(session, "/nonexistent/wui_tk/missing.ttf",
                                   &(wui_tk_font_attach_args){ .face_index = -1 }) ==
           WUI_TK_ERR_INVALID_ARG);
    assert(wui_tk_font_attach_file(session, "/nonexistent/wui_tk/missing.ttf",
                                   &(wui_tk_font_attach_args){ .flags = 1u << 5 }) ==
           WUI_TK_ERR_INVALID_ARG);
    assert(wui_tk_font_attach_file(session, "/nonexistent/wui_tk/missing.ttf",
                                   &(wui_tk_font_attach_args){
                                       .exclude_ranges = no_ranges,
                                       .exclude_range_count = 1u,
                                   }) == WUI_TK_ERR_INVALID_ARG);
    assert(wui_tk_font_attach_memory(NULL, junk, sizeof junk, NULL) == WUI_TK_ERR_INVALID_ARG);
    assert(wui_tk_font_attach_memory(session, NULL, sizeof junk, NULL) == WUI_TK_ERR_INVALID_ARG);
    assert(wui_tk_font_attach_memory(session, junk, 0u, NULL) == WUI_TK_ERR_INVALID_ARG);
    assert(wui_tk_font_attach_memory(session, junk, sizeof junk, NULL) == WUI_TK_ERR_VALIDATION);
    assert(wui_tk_font_get_epoch(NULL, &epoch) == WUI_TK_ERR_INVALID_ARG);
    assert(wui_tk_font_get_epoch(session, NULL) == WUI_TK_ERR_INVALID_ARG);
}

/* Returns the memory font buffer, which must outlive wui_tk_font_done_session(). */
static unsigned char *test_attach_file_and_memory(wui_tk_font_session *session) {
    const char *ttf = system_ttf();
    if (!ttf) {
        printf("test_font_public: no system TrueType file found; skipping attach checks\n");
        return NULL;
    }
    uint64_t epoch = epoch_now(session);
    assert(wui_tk_font_attach_file(session, ttf, NULL) == WUI_TK_OK);
    assert(wui_tk_font_has_face(wui_tk_font_shared_system(session), WUI_TK_FONT_REGULAR));
    assert(epoch_now(session) > epoch);

    size_t len = 0u;
    unsigned char *bytes = read_file(ttf, &len);
    epoch = epoch_now(session);
    const wui_tk_font_attach_args bold = {
        .role = WUI_TK_FONT_BOLD,
        .flags = WUI_TK_FONT_ATTACH_MERGE,
    };
    assert(wui_tk_font_attach_memory(session, bytes, len, &bold) == WUI_TK_OK);
    assert(wui_tk_font_has_face(wui_tk_font_shared_system(session), WUI_TK_FONT_BOLD));
    assert(epoch_now(session) > epoch);
    return bytes;
}

static void test_attach_registers_family(wui_tk_font_session *session) {
    const char *path = getenv("WUI_TK_TEST_UNINSTALLED_TTF");
    if (!path || path[0] == '\0') {
        printf("test_font_public: WUI_TK_TEST_UNINSTALLED_TTF unset; skipping family registration\n");
        return;
    }
    /* The directory test registers the fixture family first, so the file attachment
     * only has to keep the family enumerable. */
    const wui_tk_font_attach_args merge = { .flags = WUI_TK_FONT_ATTACH_MERGE };
    assert(wui_tk_font_attach_file(session, path, &merge) == WUI_TK_OK);
    if (!fixture_family[0]) {
        printf("test_font_public: fixture family unknown; skipping enumeration check\n");
        return;
    }
    wui_tk_font_family_list *after = NULL;
    assert(wui_tk_font_new_family_list(session, &after) == WUI_TK_OK);
    assert(list_contains(after, fixture_family));
    wui_tk_font_done_family_list(after);
}

static void test_shared_begin_frame(wui_tk_font_session *session) {
    wui_tk_font_begin_frame(NULL, 2.0f);
    wui_tk_font_begin_frame(session, 2.0f);
    wui_tk_font_system *sys = wui_tk_font_shared_system(session);
    assert(sys);
    assert(wui_tk_font_system_get_dpr(sys) == 2.0f);
    wui_tk_font_begin_frame(session, 0.0f);
    assert(wui_tk_font_system_get_dpr(sys) == 2.0f);

    /* Creation does not start a background system-font scan automatically. */
    assert(!wui_tk_font_system_scan_is_started(sys));
    assert(!wui_tk_font_system_scan_is_ready(sys));
    assert(atomic_load(&wake_calls) == 0);

    /* Explicit opt-in scan invokes the registered session wake function once complete. */
    wui_tk_font_start_system_scan(sys, NULL, NULL);
    for (int i = 0; i < 1000 && atomic_load(&wake_calls) == 0; i++) {
        thrd_sleep(&(struct timespec){ .tv_nsec = 10 * 1000 * 1000 }, NULL);
    }
    assert(atomic_load(&wake_calls) == 1);
    assert(wui_tk_font_system_scan_is_ready(sys));
    wui_tk_font_begin_frame(session, 1.0f);
    assert(wui_tk_font_system_get_dpr(sys) == 1.0f);
}

/* Ends one session that attached a directory and configured settings, then checks
 * that a newly created session starts with default settings, an empty grapheme table,
 * and no attached families. */
static void test_repeated_sessions(wui_tk_font_session **session_slot) {
    wui_tk_font_session *first = *session_slot;
    const char *dir = fixture_dir();
    const wui_tk_font_settings keep = {
        .cell_family = "DejaVu Sans",
        .cell_size_pt = 11,
        .hinting = WUI_TK_FONT_HINT_SLIGHT,
        .antialias = WUI_TK_FONT_AA_GRAYSCALE,
    };
    assert(wui_tk_font_set_settings(first, &keep) == WUI_TK_OK);
    uint32_t seq[2] = { 'a', 0x0301u };
    uint32_t id = wui_tk_glyph_intern(first, seq, 2);
    assert(wui_tk_grapheme_is_handle(id));

    wui_tk_font_done_session(first);
    *session_slot = NULL;

    wui_tk_font_session *next = NULL;
    assert(wui_tk_font_new_session(&next) == WUI_TK_OK);

    /* A fresh session starts with default settings and an empty grapheme table. */
    wui_tk_font_settings got;
    assert(wui_tk_font_get_settings(next, &got) == WUI_TK_OK);
    assert(strcmp(got.cell_family, WUI_TK_FONT_DEFAULT_FAMILY) == 0);
    assert(got.cell_size_pt == WUI_TK_FONT_DEFAULT_SIZE_PT);
    uint32_t out[8] = { 0 };
    assert(wui_tk_glyph_intern_expand(next, id, out, 8) == 1);
    assert(out[0] == 0xFFFDu);

    if (dir && fixture_family[0]) {
        /* The next session starts without the attached families. */
        assert(wui_tk_cell_font_init(next));
        wui_tk_font_family_list *list = NULL;
        assert(wui_tk_font_new_family_list(next, &list) == WUI_TK_OK);
        assert(!list_contains(list, fixture_family));
        wui_tk_font_done_family_list(list);

        /* Attaching again works, and teardown stays clean. */
        assert(wui_tk_font_attach_dir(next, dir) == WUI_TK_OK);
        list = NULL;
        assert(wui_tk_font_new_family_list(next, &list) == WUI_TK_OK);
        assert(list_contains(list, fixture_family));
        wui_tk_font_done_family_list(list);
    } else {
        assert(wui_tk_cell_font_init(next));
        printf("test_font_public: no fixture directory attached; skipping re-attachment\n");
    }

    wui_tk_font_done_session(next);
}

#if defined(__linux__) && !defined(WUI_TK_USE_CORETEXT) && !defined(WUI_TK_USE_DIRECTWRITE) && \
    !defined(__SANITIZE_ADDRESS__)
static bool proc_maps_contains(const char *needle) {
    FILE *fp = fopen("/proc/self/maps", "r");
    if (!fp) {
        return false;
    }
    char line[1024];
    bool found = false;
    while (fgets(line, sizeof(line), fp)) {
        if (strstr(line, needle) != NULL) {
            found = true;
            break;
        }
    }
    fclose(fp);
    return found;
}
#endif

static void assert_fc_unmapped(void) {
#if defined(__linux__) && !defined(WUI_TK_USE_CORETEXT) && !defined(WUI_TK_USE_DIRECTWRITE) && \
    !defined(__SANITIZE_ADDRESS__)
#  if defined(__has_feature)
#    if !__has_feature(address_sanitizer)
    assert(!proc_maps_contains("libfontconfig.so"));
#    endif
#  else
    assert(!proc_maps_contains("libfontconfig.so"));
#  endif
#endif
}

/* Verifies two full Fontconfig sessions reopen cleanly after wui_tk_font_done_session()
 * and unmap libfontconfig.so on Linux once all Fontconfig references drop to zero. */
static void test_fc_dlclose_and_reopen(void) {
    size_t first_count = 0u;
    for (int cycle = 0; cycle < 2; cycle++) {
        wui_tk_font_session *s = NULL;
        assert(wui_tk_font_new_session(&s) == WUI_TK_OK);
        assert(wui_tk_cell_font_init(s));
        wui_tk_font_family_list *list = NULL;
        assert(wui_tk_font_new_family_list(s, &list) == WUI_TK_OK);
        assert(list != NULL);
        if (cycle == 0) {
            first_count = list->count;
        } else {
            assert(list->count == first_count);
        }
        wui_tk_font_done_family_list(list);

        wui_tk_font_done_session(s);
        assert_fc_unmapped();
    }
}

/* Verifies role-based family, fallback, and OS preference queries release Fontconfig
 * immediately while the session and standalone font system remain live, and reopen on
 * demand for subsequent uncached queries. */
static void test_fc_unpins_after_stack_a_queries(void) {
    assert_fc_unmapped();

    wui_tk_font_session *s = NULL;
    assert(wui_tk_font_new_session(&s) == WUI_TK_OK);
    wui_tk_font_begin_frame(s, 1.0f);
    assert_fc_unmapped();

    wui_tk_font_text_style mono = {
        .family = "Wui Tk Missing Family, monospace",
        .size_px = 14.0f,
        .device_pixel_ratio = 1.0f,
    };
    wui_tk_font_text_metrics m = {0};
    assert(wui_tk_font_get_text_metrics(s, &mono, &m) == WUI_TK_OK);
    assert(m.line_height_px > 0.0f);

    wui_tk_font_text_extent ext = {0};
    assert(wui_tk_font_measure_text_px(
               s, &mono, wui_tk_cstr("Hello \xCD\xB8"), 0.0f, &ext) == WUI_TK_OK);
    assert(ext.width_px > 0.0f);
    assert_fc_unmapped();

    /* A subsequent uncached family lookup reopens Fontconfig cleanly and unmaps again. */
    wui_tk_font_text_style serif = {
        .family = "serif",
        .weight = 700u,
        .italic = true,
        .size_px = 16.0f,
        .device_pixel_ratio = 1.0f,
    };
    wui_tk_font_text_metrics m2 = {0};
    assert(wui_tk_font_get_text_metrics(s, &serif, &m2) == WUI_TK_OK);
    assert(m2.line_height_px > 0.0f);
    assert_fc_unmapped();

    wui_tk_font_done_session(s);
    assert_fc_unmapped();

    /* Standalone font systems (session == NULL) also unpin Fontconfig after queries. */
    wui_tk_font_system *sys = wui_tk_font_system_create(NULL);
    assert(sys != NULL);
    wui_tk_font_desc desc = {
        .size_px = 14.0f,
        .device_pixel_ratio = 1.0f,
        .family_list = wui_tk_cstr("sans-serif"),
    };
    wui_tk_font_metrics dm = {0};
    assert(wui_tk_font_get_metrics_desc(sys, &desc, &dm) == WUI_TK_OK);
    assert(dm.line_height_px > 0.0f);
    assert(wui_tk_font_enable_system_fallback(sys, WUI_TK_FONT_REGULAR, 400u) == WUI_TK_OK);
    wui_tk_shaped_glyph g = {0};
    assert(wui_tk_font_find_glyph(sys, WUI_TK_FONT_REGULAR, 14.0f, 'A', true, &g) == WUI_TK_OK);
    assert_fc_unmapped();

    wui_tk_font_system_destroy(sys);
    assert_fc_unmapped();
}

int main(int argc, char **argv) {
    (void)argc;
    test_argv0 = argv && argv[0] ? argv[0] : NULL;
    test_done_before_init();

    wui_tk_font_session *session = NULL;
    assert(wui_tk_font_new_session(&session) == WUI_TK_OK);
    /* Registered before creating the role font system so an opt-in scan invokes count_wake. */
    wui_tk_font_shared_set_wake(session, count_wake);
    assert(wui_tk_cell_font_init(session));
    test_settings_round_trip(session);
    test_raster_modes();
    test_attach_dir(session);
    test_settings_alloc_failure(session);
    test_family_list(session);
    test_attach_validation(session);
    unsigned char *memory_font = test_attach_file_and_memory(session);
    test_attach_registers_family(session);
    test_shared_begin_frame(session);
    test_repeated_sessions(&session);
    test_fc_dlclose_and_reopen();
    test_fc_unpins_after_stack_a_queries();

    free(memory_font);
    printf("test_font_public: all assertions passed\n");
    return 0;
}
