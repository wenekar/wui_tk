/* FreeType face table management, mmap font blob sharing, and dlopen Fontconfig resolution. */

#define _GNU_SOURCE
#include "font/internal/freetype.h"

#include <wui_tk/platform.h>

#include <hb-ft.h>

#include <fcntl.h>
#include <limits.h>
#ifdef __GLIBC__
#  include <malloc.h>
#endif
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#define INITIAL_FACE_CAP 16

_Thread_local FT_Library wui_tk_ft_lib = NULL;

_Thread_local wui_tk_ft_face_slot *wui_tk_ft_faces = NULL;
static _Thread_local int faces_cap = 0;
_Thread_local int wui_tk_ft_num_faces = 0;
_Atomic int wui_tk_ft_configured_faces;
_Thread_local uint64_t wui_tk_ft_face_stamp;
_Thread_local wui_tk_ft_ascii_gid_entry
    wui_tk_ft_ascii_gid_cache[WUI_TK_FT_ASCII_GID_ENTRIES];

void wui_tk_ft_ascii_gid_fill(wui_tk_ft_ascii_gid_entry *e, int slot,
                              unsigned slot_reuse, FT_Face ft) {
    for (unsigned cp = 0u; cp < 128u; cp++) {
        e->gid[cp] = (uint32_t)FT_Get_Char_Index(ft, cp);
    }
    e->face = ft;
    e->slot = slot;
    e->slot_reuse = slot_reuse;
}

static pthread_key_t faces_tls_key;
static pthread_once_t faces_tls_once = PTHREAD_ONCE_INIT;
static bool faces_tls_ready;

static void faces_tls_key_init(void) {
    faces_tls_ready = (pthread_key_create(&faces_tls_key, free) == 0);
}

static bool faces_ensure(int need) {
    if (need <= faces_cap) {
        return true;
    }
    int cap = faces_cap ? faces_cap : INITIAL_FACE_CAP;
    while (cap < need) {
        cap *= 2;
    }
    if (cap > WUI_TK_MAX_FACES) {
        cap = WUI_TK_MAX_FACES;
    }
    if (need > cap) {
        return false;
    }
    wui_tk_ft_face_slot *next = (wui_tk_ft_face_slot *)realloc(
        wui_tk_ft_faces, (size_t)cap * sizeof(*next));
    if (!next) {
        return false;
    }
    memset(next + faces_cap, 0, (size_t)(cap - faces_cap) * sizeof(*next));
    wui_tk_ft_faces = next;
    faces_cap = cap;
    pthread_once(&faces_tls_once, faces_tls_key_init);
    if (faces_tls_ready) {
        pthread_setspecific(faces_tls_key, wui_tk_ft_faces);
    }
    return true;
}

void wui_tk_ft_faces_release_table(void) {
    memset(wui_tk_ft_ascii_gid_cache, 0, sizeof(wui_tk_ft_ascii_gid_cache));
    free(wui_tk_ft_faces);
    wui_tk_ft_faces = NULL;
    faces_cap = 0;
    wui_tk_ft_num_faces = 0;
    if (faces_tls_ready) {
        pthread_setspecific(faces_tls_key, NULL);
    }
}

const char wui_tk_embedded_cards_path[] = "embedded:playing-cards";

const wui_tk_font_variant wui_tk_font_style_order[3] = {
    WUI_TK_FONT_VARIANT_BOLD_ITALIC,
    WUI_TK_FONT_VARIANT_BOLD,
    WUI_TK_FONT_VARIANT_ITALIC
};

enum cfg_style_state { CFG_STYLE_UNPROBED = 0, CFG_STYLE_FOUND = 1, CFG_STYLE_NONE = 2 };

struct cfg_style_spec {
    char *path;
    int index;
    uint8_t state;
};

static struct cfg_face_spec {
    char *path;
    int index;
    bool is_emoji;
    bool deferred;
    struct cfg_style_spec styles[WUI_TK_FONT_VARIANT_COUNT];
} cfg_specs[WUI_TK_MAX_FACES];

_Atomic unsigned wui_tk_ft_sync_epoch;

static pthread_mutex_t fc_mu = PTHREAD_MUTEX_INITIALIZER;
static int fc_pins;

/* Font files and directories attached by the application. fontconfig drops
 * application fonts when its last reference is released, so fc_ensure_locked()
 * re-adds these files and directories every time it initializes fontconfig
 * again. Guarded by fc_mu. */
static char **app_font_files;
static size_t app_font_count;
static size_t app_font_cap;
static char **app_font_dirs;
static size_t app_font_dir_count;
static size_t app_font_dir_cap;

#ifdef WUI_TK_HAVE_FC_DLOPEN
/* Adds path to fontconfig's application font set unless the set already contains it. The set
 * survives an unpin while another fontconfig reference, such as a role-based font system,
 * keeps fontconfig initialized, and adding the file again would duplicate its patterns.
 * Requires the fontconfig query lock. */
static bool app_font_add_once(const wui_tk_fc_api *fc, const char *path) {
    FcFontSet *set = fc->FcConfigGetFonts(NULL, WUI_TK_FC_SET_APPLICATION);
    for (int i = 0; set && i < set->nfont; i++) {
        FcChar8 *file = NULL;
        if (fc->FcPatternGetString(set->fonts[i], "file", 0, &file) == WUI_TK_FC_RESULT_MATCH &&
            file && strcmp((const char *)file, path) == 0) {
            return true;
        }
    }
    return fc->FcConfigAppFontAddFile(NULL, (const FcChar8 *)path) != WUI_TK_FC_FALSE;
}

/* Returns how many application font patterns come from files under dir. Requires
 * the fontconfig query lock. */
static int app_font_count_under(const wui_tk_fc_api *fc, const char *dir) {
    FcFontSet *set = fc->FcConfigGetFonts(NULL, WUI_TK_FC_SET_APPLICATION);
    size_t len = strlen(dir);
    int count = 0;
    for (int i = 0; set && i < set->nfont; i++) {
        FcChar8 *file = NULL;
        if (fc->FcPatternGetString(set->fonts[i], "file", 0, &file) == WUI_TK_FC_RESULT_MATCH &&
            file && strncmp((const char *)file, dir, len) == 0 &&
            ((const char *)file)[len] == '/') {
            count++;
        }
    }
    return count;
}

/* Adds dir to fontconfig's application font set unless the set already contains a
 * font file from that directory. The set survives an unpin while another fontconfig
 * reference, such as a role-based font system, keeps fontconfig initialized, and
 * scanning the directory again would duplicate its patterns. Returns false when
 * fontconfig rejects the directory. Requires the fontconfig query lock. */
static bool app_font_add_dir_once(const wui_tk_fc_api *fc, const char *dir) {
    FcFontSet *set = fc->FcConfigGetFonts(NULL, WUI_TK_FC_SET_APPLICATION);
    size_t len = strlen(dir);
    for (int i = 0; set && i < set->nfont; i++) {
        FcChar8 *file = NULL;
        if (fc->FcPatternGetString(set->fonts[i], "file", 0, &file) == WUI_TK_FC_RESULT_MATCH &&
            file && strncmp((const char *)file, dir, len) == 0 &&
            ((const char *)file)[len] == '/') {
            return true;
        }
    }
    return fc->FcConfigAppFontAddDir(NULL, (const FcChar8 *)dir) != WUI_TK_FC_FALSE;
}
#endif

static pthread_mutex_t cfg_style_mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_mutex_t style_probe_mu = PTHREAD_MUTEX_INITIALIZER;

struct wui_tk_ft_font_blob {
    struct wui_tk_ft_font_blob *next;
    char *path;
    const FT_Byte *data;
    size_t size;
    dev_t dev;
    ino_t ino;
    struct timespec mtime;
    unsigned refcount;
    bool active;
};

static pthread_mutex_t blob_mu = PTHREAD_MUTEX_INITIALIZER;
static struct wui_tk_ft_font_blob *blob_head;

static struct timespec stat_mtime(const struct stat *st) {
#ifdef __APPLE__
    return st->st_mtimespec;
#else
    return st->st_mtim;
#endif
}

static bool ft_blob_matches(const struct wui_tk_ft_font_blob *b, const char *path,
                            const struct stat *st) {
    struct timespec mt = stat_mtime(st);
    return b->size == (size_t)st->st_size && b->dev == st->st_dev &&
           b->ino == st->st_ino && b->mtime.tv_sec == mt.tv_sec &&
           b->mtime.tv_nsec == mt.tv_nsec && strcmp(b->path, path) == 0;
}

static bool valid_font_stat(const struct stat *st) {
    return S_ISREG(st->st_mode) && st->st_size > 0 &&
           (uintmax_t)st->st_size <= (uintmax_t)LONG_MAX;
}

static void blob_unlink_locked(struct wui_tk_ft_font_blob *b) {
    if (!b->active) {
        return;
    }
    struct wui_tk_ft_font_blob **pp = &blob_head;
    while (*pp && *pp != b) {
        pp = &(*pp)->next;
    }
    if (*pp == b) {
        *pp = b->next;
    }
    b->active = false;
}

static struct wui_tk_ft_font_blob *ft_blob_acquire(const char *path) {
    struct stat st;
    if (!path || stat(path, &st) != 0 || !valid_font_stat(&st)) {
        return NULL;
    }

    pthread_mutex_lock(&blob_mu);
    for (struct wui_tk_ft_font_blob *b = blob_head; b; b = b->next) {
        if (ft_blob_matches(b, path, &st)) {
            b->refcount++;
            pthread_mutex_unlock(&blob_mu);
            return b;
        }
    }
    pthread_mutex_unlock(&blob_mu);

    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        return NULL;
    }
    if (fstat(fd, &st) != 0 || !valid_font_stat(&st)) {
        close(fd);
        return NULL;
    }
    void *map = mmap(NULL, (size_t)st.st_size, PROT_READ, MAP_SHARED, fd, 0);
    close(fd);
    if (map == MAP_FAILED) {
        return NULL;
    }

    struct wui_tk_ft_font_blob *b = (struct wui_tk_ft_font_blob *)calloc(1u, sizeof(*b));
    char *copy = b ? strdup(path) : NULL;
    if (!b || !copy) {
        free(b);
        free(copy);
        munmap(map, (size_t)st.st_size);
        return NULL;
    }
    *b = (struct wui_tk_ft_font_blob){
        .path = copy,
        .data = (const FT_Byte *)map,
        .size = (size_t)st.st_size,
        .dev = st.st_dev,
        .ino = st.st_ino,
        .mtime = stat_mtime(&st),
        .refcount = 1u,
        .active = true
    };

    pthread_mutex_lock(&blob_mu);
    for (struct wui_tk_ft_font_blob *cur = blob_head; cur; cur = cur->next) {
        if (ft_blob_matches(cur, path, &st)) {
            cur->refcount++;
            pthread_mutex_unlock(&blob_mu);
            munmap(map, b->size);
            free(copy);
            free(b);
            return cur;
        }
    }
    for (struct wui_tk_ft_font_blob *cur = blob_head; cur; cur = cur->next) {
        if (strcmp(cur->path, path) == 0) {
            blob_unlink_locked(cur);
            break;
        }
    }
    b->next = blob_head;
    blob_head = b;
    pthread_mutex_unlock(&blob_mu);
    return b;
}

static void ft_blob_release(struct wui_tk_ft_font_blob *b) {
    if (!b) {
        return;
    }
    pthread_mutex_lock(&blob_mu);
    unsigned left = --b->refcount;
    if (left == 0u) {
        blob_unlink_locked(b);
    }
    pthread_mutex_unlock(&blob_mu);
    if (left == 0u) {
        munmap((void *)b->data, b->size);
        free(b->path);
        free(b);
    }
}

static bool ft_new_face_cached(const char *path, int index, FT_Face *out_face,
                               struct wui_tk_ft_font_blob **out_blob) {
    *out_face = NULL;
    *out_blob = NULL;
    struct wui_tk_ft_font_blob *blob = ft_blob_acquire(path);
    if (!blob) {
        return false;
    }
    FT_Face face = NULL;
    if (FT_New_Memory_Face(wui_tk_ft_lib, blob->data, (FT_Long)blob->size, index, &face) != 0) {
        ft_blob_release(blob);
        return false;
    }
    *out_face = face;
    *out_blob = blob;
    return true;
}

static void fc_trim_heap(void) {
#ifdef __GLIBC__
    malloc_trim(0);
#endif
}

static bool fc_ensure_locked(void) {
#ifdef WUI_TK_HAVE_FC_DLOPEN
    if (atomic_load_explicit(&wui_tk_ft_fc_ready, memory_order_relaxed)) {
        return true;
    }
    if (!wui_tk_fc_retain()) {
        return false;
    }
    const wui_tk_fc_api *fc = wui_tk_fc_get();
    if (fc && fc->FcConfigAppFontAddDir) {
        wui_tk_fc_query_lock();
        char app_fonts[WUI_TK_APP_IDENTITY_PATH_MAX];
        if (wui_tk_app_identity_data_path(wui_tk_app_identity_current(), app_fonts,
                                          sizeof(app_fonts), "fonts")) {
            fc->FcConfigAppFontAddDir(NULL, (const FcChar8 *)app_fonts);
        }
        for (size_t i = 0u; i < app_font_dir_count; i++) {
            (void)app_font_add_dir_once(fc, app_font_dirs[i]);
        }
        for (size_t i = 0u; i < app_font_count; i++) {
            (void)app_font_add_once(fc, app_font_files[i]);
        }
        wui_tk_fc_query_unlock();
    }
    atomic_store_explicit(&wui_tk_ft_fc_ready, true, memory_order_release);
    return true;
#else
    return false;
#endif
}

static void fc_release_locked(void) {
#ifdef WUI_TK_HAVE_FC_DLOPEN
    if (fc_pins > 0) {
        return;
    }
    if (atomic_load_explicit(&wui_tk_ft_fc_ready, memory_order_relaxed)) {
        atomic_store_explicit(&wui_tk_ft_fc_ready, false, memory_order_release);
        wui_tk_fc_release_ref();
    }
    fc_trim_heap();
#endif
}

bool wui_tk_ft_fc_pin(void) {
    pthread_mutex_lock(&fc_mu);
    bool ok = fc_ensure_locked();
    if (ok) {
        fc_pins++;
    }
    pthread_mutex_unlock(&fc_mu);
    return ok;
}

void wui_tk_ft_fc_unpin(void) {
    pthread_mutex_lock(&fc_mu);
    if (fc_pins > 0) {
        fc_pins--;
    }
    fc_release_locked();
    pthread_mutex_unlock(&fc_mu);
}

bool wui_tk_ft_app_font_add(const char *path) {
#ifdef WUI_TK_HAVE_FC_DLOPEN
    if (!path || path[0] == '\0') {
        return false;
    }
    pthread_mutex_lock(&fc_mu);
    if (app_font_count == app_font_cap) {
        size_t cap = app_font_cap ? app_font_cap * 2u : 4u;
        char **grown = (char **)realloc(app_font_files, cap * sizeof(*grown));
        if (!grown) {
            pthread_mutex_unlock(&fc_mu);
            return false;
        }
        app_font_files = grown;
        app_font_cap = cap;
    }
    char *copy = strdup(path);
    bool ok = copy != NULL;
    if (ok && atomic_load_explicit(&wui_tk_ft_fc_ready, memory_order_relaxed)) {
        const wui_tk_fc_api *fc = wui_tk_fc_get();
        wui_tk_fc_query_lock();
        ok = fc && app_font_add_once(fc, copy);
        wui_tk_fc_query_unlock();
    }
    if (ok) {
        app_font_files[app_font_count++] = copy;
    } else {
        free(copy);
    }
    pthread_mutex_unlock(&fc_mu);
    return ok;
#else
    (void)path;
    return false;
#endif
}

wui_tk_status wui_tk_ft_app_dir_add(const char *path, bool *changed) {
#ifdef WUI_TK_HAVE_FC_DLOPEN
    if (changed) {
        *changed = false;
    }
    if (!path || path[0] == '\0') {
        return WUI_TK_ERR_INVALID_ARG;
    }
    /* Resolve now, so the retained registration keeps working when the caller
     * frees the path or the process changes directory. */
    char resolved[PATH_MAX];
    if (realpath(path, resolved) == NULL) {
        return WUI_TK_ERR_IO;
    }
    struct stat st;
    if (stat(resolved, &st) != 0 || !S_ISDIR(st.st_mode)) {
        return WUI_TK_ERR_IO;
    }
    pthread_mutex_lock(&fc_mu);
    for (size_t i = 0u; i < app_font_dir_count; i++) {
        if (strcmp(app_font_dirs[i], resolved) == 0) {
            /* A repeated attachment changes nothing, so it also bumps no epoch. */
            pthread_mutex_unlock(&fc_mu);
            return WUI_TK_OK;
        }
    }
    if (!fc_ensure_locked()) {
        pthread_mutex_unlock(&fc_mu);
        return WUI_TK_ERR_IO;
    }
    const wui_tk_fc_api *fc = wui_tk_fc_get();
    wui_tk_fc_query_lock();
    bool ok = fc && app_font_add_dir_once(fc, resolved);
    /* Only faces change text resolution, so a directory that adds no pattern is a
     * successful no-op and bumps no epoch. */
    int added = ok ? app_font_count_under(fc, resolved) : 0;
    wui_tk_fc_query_unlock();
    if (!ok) {
        pthread_mutex_unlock(&fc_mu);
        return WUI_TK_ERR_IO;
    }
    if (added == 0) {
        pthread_mutex_unlock(&fc_mu);
        return WUI_TK_OK;
    }
    if (app_font_dir_count == app_font_dir_cap) {
        size_t cap = app_font_dir_cap ? app_font_dir_cap * 2u : 4u;
        char **grown = (char **)realloc(app_font_dirs, cap * sizeof(*grown));
        if (!grown) {
            pthread_mutex_unlock(&fc_mu);
            return WUI_TK_ERR_OUT_OF_MEMORY;
        }
        app_font_dirs = grown;
        app_font_dir_cap = cap;
    }
    char *copy = strdup(resolved);
    if (!copy) {
        pthread_mutex_unlock(&fc_mu);
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    app_font_dirs[app_font_dir_count++] = copy;
    if (changed) {
        *changed = true;
    }
    pthread_mutex_unlock(&fc_mu);
    return WUI_TK_OK;
#else
    (void)path;
    (void)changed;
    return WUI_TK_ERR_UNSUPPORTED;
#endif
}

bool wui_tk_ft_app_fonts_retained(void) {
    pthread_mutex_lock(&fc_mu);
    bool retained = app_font_count > 0u || app_font_dir_count > 0u;
    pthread_mutex_unlock(&fc_mu);
    return retained;
}

void wui_tk_ft_fc_fini(void) {
    pthread_mutex_lock(&fc_mu);
    for (size_t i = 0u; i < app_font_count; i++) {
        free(app_font_files[i]);
    }
    free(app_font_files);
    app_font_files = NULL;
    app_font_count = 0u;
    app_font_cap = 0u;
    for (size_t i = 0u; i < app_font_dir_count; i++) {
        free(app_font_dirs[i]);
    }
    free(app_font_dirs);
    app_font_dirs = NULL;
    app_font_dir_count = 0u;
    app_font_dir_cap = 0u;
    fc_pins = 0;
#ifdef WUI_TK_HAVE_FC_DLOPEN
    if (atomic_load_explicit(&wui_tk_ft_fc_ready, memory_order_relaxed)) {
        atomic_store_explicit(&wui_tk_ft_fc_ready, false, memory_order_release);
        wui_tk_fc_release_ref();
    }
#endif
    fc_trim_heap();
    pthread_mutex_unlock(&fc_mu);
}

void wui_tk_ft_fc_query_lock(void) {
#ifdef WUI_TK_HAVE_FC_DLOPEN
    wui_tk_fc_query_lock();
#endif
}

void wui_tk_ft_fc_query_unlock(void) {
#ifdef WUI_TK_HAVE_FC_DLOPEN
    wui_tk_fc_query_unlock();
#endif
}

bool wui_tk_ft_size_face(FT_Face face, int px) {
    if (FT_Set_Pixel_Sizes(face, 0u, (FT_UInt)px) == 0) {
        return true;
    }
    if (face->num_fixed_sizes <= 0) {
        return false;
    }
    int best = 0;
    for (int i = 1; i < face->num_fixed_sizes; i++) {
        if (abs((int)face->available_sizes[i].height - px) <
            abs((int)face->available_sizes[best].height - px)) {
            best = i;
        }
    }
    return FT_Select_Size(face, best) == 0;
}

#ifdef WUI_TK_HAVE_FC_DLOPEN
FcPattern *wui_tk_ft_fc_font_match(FcPattern *pat) {
    const wui_tk_fc_api *fc = wui_tk_fc_get();
    if (!fc || !pat) {
        return NULL;
    }
    fc->FcConfigSubstitute(NULL, pat, WUI_TK_FC_MATCH_PATTERN);
    fc->FcDefaultSubstitute(pat);
    FcResult result = WUI_TK_FC_RESULT_NO_MATCH;
    return fc->FcFontMatch(NULL, pat, &result);
}

/* Tolerance for style-probe weight matching: accept a file whose registered
 * fontconfig weight is close to the requested one, but a bold-or-heavier
 * request must never resolve to a regular-weight file. */
#define WUI_TK_FC_WEIGHT_PROBE_TOLERANCE 35

static bool fc_weight_matches(int file_weight, int wanted) {
    if (wanted >= WUI_TK_FC_WEIGHT_DEMIBOLD) {
        return file_weight >= WUI_TK_FC_WEIGHT_DEMIBOLD;
    }
    int delta = file_weight > wanted ? file_weight - wanted : wanted - file_weight;
    return delta <= WUI_TK_FC_WEIGHT_PROBE_TOLERANCE;
}

/* Checks the weight a font file registers against the requested probe weight.
 * Returns true when no weight info is available (no fontconfig, query failure). */
static bool fc_file_weight_matches(const char *path, int index, int wanted) {
    if (!path || !wui_tk_ft_fc_pin()) {
        return true;
    }
    const wui_tk_fc_api *fc = wui_tk_fc_get();
    if (!fc || !fc->FcFreeTypeQuery) {
        wui_tk_ft_fc_unpin();
        return true;
    }
    bool ok = true;
    wui_tk_ft_fc_query_lock();
    int count = 0;
    FcPattern *query = fc->FcFreeTypeQuery((const FcChar8 *)path, (unsigned)index, NULL, &count);
    if (query) {
        int file_weight = 0;
        if (fc->FcPatternGetInteger(query, "weight", 0, &file_weight) == WUI_TK_FC_RESULT_MATCH) {
            ok = fc_weight_matches(file_weight, wanted);
        }
        fc->FcPatternDestroy(query);
    }
    wui_tk_ft_fc_query_unlock();
    wui_tk_ft_fc_unpin();
    return ok;
}
#endif

static FT_Face load_verified_style_face(const char *path, int index, int slant,
                                        int weight, struct wui_tk_ft_font_blob **out_blob) {
    FT_Face styled = NULL;
    struct wui_tk_ft_font_blob *blob = NULL;
    if (!ft_new_face_cached(path, index, &styled, &blob)) {
        return NULL;
    }
#ifdef WUI_TK_HAVE_FC_DLOPEN
    if ((slant != WUI_TK_FC_SLANT_ROMAN && !(styled->style_flags & FT_STYLE_FLAG_ITALIC)) ||
        !fc_file_weight_matches(path, index, weight)) {
        FT_Done_Face(styled);
        ft_blob_release(blob);
        return NULL;
    }
#else
    (void)slant;
    (void)weight;
#endif
    *out_blob = blob;
    return styled;
}

/* Identity a styled-face probe is issued for: the family value list of the
 * slot's regular FILE plus its real fontconfig weight. The FT face's
 * family_name string only carries the base family, so weight-named legacy
 * aliases ("JetBrains Mono Thin") must come from the file's registered
 * families; otherwise the italic probe would resolve to the base family's
 * italic file for every weight. */
#define WUI_TK_STYLE_PROBE_FAMILY_MAX 8

struct style_probe_id {
    char *family[WUI_TK_STYLE_PROBE_FAMILY_MAX];
    int n_family;
    int weight;
};

static void style_probe_id_init(struct style_probe_id *id, int weight) {
    memset(id, 0, sizeof(*id));
    id->weight = weight;
}

static void style_probe_id_add_family(struct style_probe_id *id, const char *family) {
    if (!family || id->n_family >= WUI_TK_STYLE_PROBE_FAMILY_MAX) {
        return;
    }
    for (int i = 0; i < id->n_family; i++) {
        if (strcasecmp(id->family[i], family) == 0) {
            return;
        }
    }
    char *copy = strdup(family);
    if (copy) {
        id->family[id->n_family++] = copy;
    }
}

static void style_probe_id_clear(struct style_probe_id *id) {
    for (int i = 0; i < id->n_family; i++) {
        free(id->family[i]);
    }
    memset(id, 0, sizeof(*id));
}

#ifdef WUI_TK_HAVE_FC_DLOPEN
/* Adds every FC_FAMILY value the regular file registers, and (when allowed)
 * adopts the file's real FC_WEIGHT as the probe weight for non-bold variants. */
static void style_probe_id_add_file(struct style_probe_id *id, const char *path, int index,
                                    bool take_weight) {
    if (!path || !wui_tk_ft_fc_pin()) {
        return;
    }
    const wui_tk_fc_api *fc = wui_tk_fc_get();
    if (!fc || !fc->FcFreeTypeQuery) {
        wui_tk_ft_fc_unpin();
        return;
    }
    wui_tk_ft_fc_query_lock();
    int count = 0;
    FcPattern *query = fc->FcFreeTypeQuery((const FcChar8 *)path, (unsigned)index, NULL, &count);
    if (query) {
        for (int i = 0; i < WUI_TK_STYLE_PROBE_FAMILY_MAX * 2; i++) {
            FcChar8 *family = NULL;
            if (fc->FcPatternGetString(query, "family", i, &family) != WUI_TK_FC_RESULT_MATCH ||
                !family) {
                break;
            }
            style_probe_id_add_family(id, (const char *)family);
        }
        if (take_weight) {
            int file_weight = 0;
            if (fc->FcPatternGetInteger(query, "weight", 0, &file_weight) ==
                WUI_TK_FC_RESULT_MATCH) {
                id->weight = file_weight;
            }
        }
        fc->FcPatternDestroy(query);
    }
    wui_tk_ft_fc_query_unlock();
    wui_tk_ft_fc_unpin();
}
#endif

static FT_Face probe_style_face(const struct style_probe_id *id, int slant,
                                struct wui_tk_ft_font_blob **out_blob,
                                char **out_path, int *out_index) {
    *out_blob = NULL;
    *out_path = NULL;
    *out_index = 0;
#ifdef WUI_TK_HAVE_FC_DLOPEN
    if (!id || id->n_family == 0 || !wui_tk_ft_fc_pin()) {
        return NULL;
    }
    const wui_tk_fc_api *fc = wui_tk_fc_get();
    if (!fc) {
        wui_tk_ft_fc_unpin();
        return NULL;
    }
    wui_tk_ft_fc_query_lock();
    FcPattern *pat = fc->FcPatternCreate();
    FcPattern *match = NULL;
    if (pat) {
        for (int i = 0; i < id->n_family; i++) {
            fc->FcPatternAddString(pat, "family", (const FcChar8 *)id->family[i]);
        }
        fc->FcPatternAddInteger(pat, "slant", slant);
        fc->FcPatternAddInteger(pat, "weight", id->weight);
        match = wui_tk_ft_fc_font_match(pat);
        fc->FcPatternDestroy(pat);
    }
    char *matched_path = NULL;
    int index = 0;
    if (match) {
        FcChar8 *file = NULL;
        int mslant = 0, mweight = 0;
        fc->FcPatternGetInteger(match, "slant", 0, &mslant);
        bool have_mweight =
            fc->FcPatternGetInteger(match, "weight", 0, &mweight) == WUI_TK_FC_RESULT_MATCH;
        bool slant_ok = (slant == WUI_TK_FC_SLANT_ROMAN)
            ? (mslant == WUI_TK_FC_SLANT_ROMAN)
            : (mslant == WUI_TK_FC_SLANT_ITALIC || mslant == WUI_TK_FC_SLANT_OBLIQUE);
        bool weight_ok = !have_mweight || fc_weight_matches(mweight, id->weight);
        if (slant_ok && weight_ok &&
            fc->FcPatternGetString(match, "file", 0, &file) == WUI_TK_FC_RESULT_MATCH && file) {
            fc->FcPatternGetInteger(match, "index", 0, &index);
            matched_path = strdup((const char *)file);
        }
        fc->FcPatternDestroy(match);
    }
    wui_tk_ft_fc_query_unlock();
    wui_tk_ft_fc_unpin();
    if (!matched_path) {
        return NULL;
    }
    FT_Face styled = load_verified_style_face(matched_path, index, slant, id->weight, out_blob);
    if (styled) {
        *out_path = matched_path;
        *out_index = index;
    } else {
        free(matched_path);
    }
    return styled;
#else
    (void)id;
    (void)slant;
    return NULL;
#endif
}

/* Builds the probe identity from the slot's regular file (registered families
 * and real weight for non-bold variants) with the FT face's family_name and
 * the requested weight as fallbacks, then runs the fontconfig probe. */
static FT_Face probe_slot_style_face(const wui_tk_ft_face_slot *f, FT_Face regular,
                                     wui_tk_font_variant variant, int slant, int weight,
                                     struct wui_tk_ft_font_blob **out_blob,
                                     char **out_path, int *out_index) {
#ifndef WUI_TK_HAVE_FC_DLOPEN
    (void)f;
    (void)variant;
#endif
    struct style_probe_id id;
    style_probe_id_init(&id, weight);
#ifdef WUI_TK_HAVE_FC_DLOPEN
    style_probe_id_add_file(&id, f->path, f->index,
                            (variant & WUI_TK_FONT_VARIANT_BOLD) == 0);
#endif
    style_probe_id_add_family(&id, regular->family_name);
    FT_Face styled = probe_style_face(&id, slant, out_blob, out_path, out_index);
    style_probe_id_clear(&id);
    return styled;
}

static bool slot_matches_cfg_locked(int slot_idx, const wui_tk_ft_face_slot *f) {
    int cfg = atomic_load_explicit(&wui_tk_ft_configured_faces, memory_order_relaxed);
    return slot_idx >= 0 && slot_idx < cfg &&
           f->path && cfg_specs[slot_idx].path &&
           cfg_specs[slot_idx].index == f->index &&
           strcmp(cfg_specs[slot_idx].path, f->path) == 0;
}

static FT_Face load_style_face(int slot_idx, const wui_tk_ft_face_slot *f,
                               wui_tk_font_variant variant, FT_Face regular,
                               int slant, int weight,
                               struct wui_tk_ft_font_blob **out_blob) {
    *out_blob = NULL;
    if (!regular || !regular->family_name) {
        return NULL;
    }

    pthread_mutex_lock(&cfg_style_mu);
    bool is_cfg = slot_matches_cfg_locked(slot_idx, f);
    uint8_t state = is_cfg ? cfg_specs[slot_idx].styles[variant].state : CFG_STYLE_UNPROBED;
    char *cached_path = (is_cfg && state == CFG_STYLE_FOUND && cfg_specs[slot_idx].styles[variant].path)
        ? strdup(cfg_specs[slot_idx].styles[variant].path) : NULL;
    int cached_index = is_cfg ? cfg_specs[slot_idx].styles[variant].index : 0;
    pthread_mutex_unlock(&cfg_style_mu);

    if (is_cfg && state == CFG_STYLE_NONE) {
        return NULL;
    }
    if (cached_path) {
        FT_Face styled = load_verified_style_face(cached_path, cached_index, slant, weight, out_blob);
        free(cached_path);
        return styled;
    }

    if (!is_cfg) {
        char *unused_path = NULL;
        int unused_index = 0;
        FT_Face styled = probe_slot_style_face(f, regular, variant, slant, weight,
                                               out_blob, &unused_path, &unused_index);
        free(unused_path);
        return styled;
    }

    pthread_mutex_lock(&style_probe_mu);
    pthread_mutex_lock(&cfg_style_mu);
    is_cfg = slot_matches_cfg_locked(slot_idx, f);
    state = is_cfg ? cfg_specs[slot_idx].styles[variant].state : CFG_STYLE_UNPROBED;
    cached_path = (is_cfg && state == CFG_STYLE_FOUND && cfg_specs[slot_idx].styles[variant].path)
        ? strdup(cfg_specs[slot_idx].styles[variant].path) : NULL;
    cached_index = is_cfg ? cfg_specs[slot_idx].styles[variant].index : 0;
    pthread_mutex_unlock(&cfg_style_mu);

    FT_Face styled = NULL;
    if (is_cfg && state == CFG_STYLE_NONE) {
        pthread_mutex_unlock(&style_probe_mu);
        return NULL;
    }
    if (cached_path) {
        styled = load_verified_style_face(cached_path, cached_index, slant, weight, out_blob);
        free(cached_path);
        pthread_mutex_unlock(&style_probe_mu);
        return styled;
    }

    char *found_path = NULL;
    int found_index = 0;
    styled = probe_slot_style_face(f, regular, variant, slant, weight,
                                   out_blob, &found_path, &found_index);
    pthread_mutex_lock(&cfg_style_mu);
    if (slot_matches_cfg_locked(slot_idx, f) &&
        cfg_specs[slot_idx].styles[variant].state == CFG_STYLE_UNPROBED) {
        if (styled && found_path) {
            cfg_specs[slot_idx].styles[variant].path = found_path;
            cfg_specs[slot_idx].styles[variant].index = found_index;
            cfg_specs[slot_idx].styles[variant].state = CFG_STYLE_FOUND;
            found_path = NULL;
        } else {
            cfg_specs[slot_idx].styles[variant].state = CFG_STYLE_NONE;
        }
    }
    pthread_mutex_unlock(&cfg_style_mu);
    pthread_mutex_unlock(&style_probe_mu);
    free(found_path);
    return styled;
}

int wui_tk_ft_face_px(void) {
    return wui_tk_ft_num_faces ? wui_tk_ft_faces[0].applied_px : 0;
}

static bool slot_size_face(const wui_tk_ft_face_slot *f, FT_Face face) {
    if (!face) {
        return false;
    }
    if (!f->applied_px) {
        return true;
    }
    return wui_tk_ft_size_face(face, f->applied_px) && face->size;
}

void wui_tk_ft_ensure_primary_face(int i) {
    if (i < 0 || i >= wui_tk_ft_num_faces || !wui_tk_ft_faces[i].deferred) {
        return;
    }
    wui_tk_ft_face_slot *f = &wui_tk_ft_faces[i];
    if (!f->path) {
        return;
    }
    FT_Face face = NULL;
    struct wui_tk_ft_font_blob *blob = NULL;
    if (!ft_new_face_cached(f->path, f->index, &face, &blob)) {
        return;
    }
    if (!slot_size_face(f, face)) {
        FT_Done_Face(face);
        ft_blob_release(blob);
        return;
    }
    f->styles[0] = face;
    f->blobs[0] = blob;
    f->deferred = false;
    f->last_used = ++wui_tk_ft_face_stamp;
}

void wui_tk_ft_ensure_styled_face(int i, wui_tk_font_variant variant) {
    if (i < 0 || i >= wui_tk_ft_num_faces || !variant ||
        (unsigned)variant >= WUI_TK_FONT_VARIANT_COUNT) {
        return;
    }
    wui_tk_ft_ensure_primary_face(i);
    wui_tk_ft_face_slot *f = &wui_tk_ft_faces[i];
    uint8_t bit = (uint8_t)(1u << variant);
    if ((f->styles_checked & bit) || f->is_emoji) {
        return;
    }
    f->styles_checked |= bit;
#ifdef WUI_TK_HAVE_FC_DLOPEN
    int slant = (variant & WUI_TK_FONT_VARIANT_ITALIC) ? WUI_TK_FC_SLANT_ITALIC : WUI_TK_FC_SLANT_ROMAN;
    int weight = (variant & WUI_TK_FONT_VARIANT_BOLD) ? WUI_TK_FC_WEIGHT_BOLD : WUI_TK_FC_WEIGHT_REGULAR;
#else
    int slant = 0;
    int weight = 0;
#endif
    f->styles[variant] = load_style_face(i, f, variant, f->styles[WUI_TK_FONT_VARIANT_REGULAR],
                                         slant, weight, &f->blobs[variant]);
    if (f->styles[variant] && !slot_size_face(f, f->styles[variant])) {
        FT_Done_Face(f->styles[variant]);
        ft_blob_release(f->blobs[variant]);
        f->styles[variant] = NULL;
        f->blobs[variant] = NULL;
    }
}

static bool style_covers(int i, const uint32_t *cps, int len, wui_tk_font_variant variant) {
    if (i < 0 || i >= wui_tk_ft_num_faces || (unsigned)variant >= WUI_TK_FONT_VARIANT_COUNT) {
        return false;
    }
    wui_tk_ft_ensure_styled_face(i, variant);
    FT_Face ft = wui_tk_ft_faces[i].styles[variant];
    if (!ft) {
        return false;
    }
    const uint32_t *ascii_gid = NULL;
    for (int k = 0; k < len; k++) {
        uint32_t cp = cps[k];
        uint32_t gid;
        if (__builtin_expect(cp < 128u, 1)) {
            if (__builtin_expect(!ascii_gid, 0)) {
                ascii_gid = wui_tk_ft_ascii_gids(i, variant, ft);
            }
            gid = ascii_gid[cp];
        } else {
            gid = (uint32_t)FT_Get_Char_Index(ft, cp);
        }
        if (!gid) {
            return false;
        }
    }
    return true;
}

wui_tk_font_variant wui_tk_ft_pick_face_style(int i, const uint32_t *cps, int len,
                                              wui_tk_font_variant want) {
    for (int a = 0; a < 3; a++) {
        if ((wui_tk_font_style_order[a] & want) == wui_tk_font_style_order[a] &&
            style_covers(i, cps, len, wui_tk_font_style_order[a])) {
            return wui_tk_font_style_order[a];
        }
    }
    return WUI_TK_FONT_VARIANT_REGULAR;
}

hb_font_t *wui_tk_ft_face_hb_font(int i, wui_tk_font_variant variant) {
    if (i < 0 || i >= wui_tk_ft_num_faces || (unsigned)variant >= WUI_TK_FONT_VARIANT_COUNT) {
        return NULL;
    }
    wui_tk_ft_ensure_primary_face(i);
    if (variant && !wui_tk_ft_faces[i].styles[variant]) {
        wui_tk_ft_ensure_styled_face(i, variant);
        if (!wui_tk_ft_faces[i].styles[variant]) {
            variant = WUI_TK_FONT_VARIANT_REGULAR;
        }
    }
    if (!wui_tk_ft_faces[i].styles[variant]) {
        return NULL;
    }
    if (!wui_tk_ft_faces[i].hb[variant]) {
        wui_tk_ft_faces[i].hb[variant] =
            hb_ft_font_create_referenced(wui_tk_ft_faces[i].styles[variant]);
        if (wui_tk_ft_faces[i].hb[variant]) {
            hb_ft_font_set_load_flags(wui_tk_ft_faces[i].hb[variant],
                                      wui_tk_font_ft_load_flags());
        }
    }
    return wui_tk_ft_faces[i].hb[variant];
}

#ifdef WUI_TK_HAVE_FC_DLOPEN
static void pattern_face_attrs(FcPattern *p, int *index, bool *is_emoji) {
    const wui_tk_fc_api *fc = wui_tk_fc_get();
    if (!fc || !p) {
        return;
    }
    fc->FcPatternGetInteger(p, "index", 0, index);
    if (wui_tk_ft_pattern_is_emoji(p)) {
        *is_emoji = true;
    }
}
#endif

static char *resolve_font_path(const char *name_or_pattern, int *index, bool *is_emoji) {
    *index = 0;
    *is_emoji = false;
    if (!name_or_pattern || !name_or_pattern[0]) {
        return NULL;
    }
    if (access(name_or_pattern, R_OK) == 0) {
#ifdef WUI_TK_HAVE_FC_DLOPEN
        if (wui_tk_ft_fc_pin()) {
            const wui_tk_fc_api *fc = wui_tk_fc_get();
            if (fc && fc->FcFreeTypeQuery) {
                wui_tk_ft_fc_query_lock();
                int count = 0;
                FcPattern *query = fc->FcFreeTypeQuery((const FcChar8 *)name_or_pattern,
                                                       0u, NULL, &count);
                if (query) {
                    pattern_face_attrs(query, index, is_emoji);
                    fc->FcPatternDestroy(query);
                }
                wui_tk_ft_fc_query_unlock();
            }
            wui_tk_ft_fc_unpin();
        }
#endif
        return strdup(name_or_pattern);
    }

#ifdef WUI_TK_HAVE_FC_DLOPEN
    if (!wui_tk_ft_fc_pin()) {
        return NULL;
    }
    const wui_tk_fc_api *fc = wui_tk_fc_get();
    if (!fc) {
        wui_tk_ft_fc_unpin();
        return NULL;
    }
    wui_tk_ft_fc_query_lock();
    FcPattern *pat = fc->FcNameParse((const FcChar8 *)name_or_pattern);
    char *font_path = NULL;
    if (pat) {
        FcPattern *font = wui_tk_ft_fc_font_match(pat);
        FcChar8 *file = NULL;
        if (font && fc->FcPatternGetString(font, "file", 0, &file) == WUI_TK_FC_RESULT_MATCH && file) {
            pattern_face_attrs(font, index, is_emoji);
            if (access((const char *)file, R_OK) == 0) {
                font_path = strdup((const char *)file);
            }
        }
        if (font) {
            fc->FcPatternDestroy(font);
        }
        fc->FcPatternDestroy(pat);
    }
    wui_tk_ft_fc_query_unlock();
    wui_tk_ft_fc_unpin();
    return font_path;
#else
    return NULL;
#endif
}

static void release_face_hb(int i) {
    for (int s = 0; s < WUI_TK_FONT_VARIANT_COUNT; s++) {
        if (wui_tk_ft_faces[i].hb[s]) {
            hb_font_destroy(wui_tk_ft_faces[i].hb[s]);
        }
        wui_tk_ft_faces[i].hb[s] = NULL;
    }
}

static void release_face(int i) {
    unsigned gen = wui_tk_ft_faces[i].slot_reuse + 1u;
    for (unsigned v = 0u; v < WUI_TK_FONT_VARIANT_COUNT; v++) {
        unsigned idx = (((unsigned)i << 2) | v) & (WUI_TK_FT_ASCII_GID_ENTRIES - 1u);
        if (wui_tk_ft_ascii_gid_cache[idx].slot == i) {
            wui_tk_ft_ascii_gid_cache[idx].face = NULL;
        }
    }
    release_face_hb(i);
    for (int s = 0; s < WUI_TK_FONT_VARIANT_COUNT; s++) {
        if (wui_tk_ft_faces[i].styles[s]) {
            FT_Done_Face(wui_tk_ft_faces[i].styles[s]);
        }
        ft_blob_release(wui_tk_ft_faces[i].blobs[s]);
    }
    free(wui_tk_ft_faces[i].path);
    wui_tk_ft_faces[i] = (wui_tk_ft_face_slot){0};
    wui_tk_ft_faces[i].slot_reuse = gen;
}

static int insert_face(FT_Face face, struct wui_tk_ft_font_blob *blob, const char *path,
                       int index, bool is_emoji) {
    int slot = wui_tk_ft_num_faces;
    int px = wui_tk_ft_face_px();
    if (wui_tk_ft_num_faces == WUI_TK_MAX_FACES) {
        int cfg = wui_tk_ft_configured_faces_count();
        if (cfg >= WUI_TK_MAX_FACES) {
            FT_Done_Face(face);
            ft_blob_release(blob);
            return -1;
        }
        slot = cfg;
        for (int i = cfg + 1; i < wui_tk_ft_num_faces; i++) {
            if (wui_tk_ft_faces[i].last_used < wui_tk_ft_faces[slot].last_used) {
                slot = i;
            }
        }
        px = wui_tk_ft_faces[slot].applied_px;
        release_face(slot);
    } else {
        if (!faces_ensure(wui_tk_ft_num_faces + 1)) {
            FT_Done_Face(face);
            ft_blob_release(blob);
            return -1;
        }
        slot = wui_tk_ft_num_faces++;
    }

    wui_tk_ft_face_slot probe = { .applied_px = px };
    if (!slot_size_face(&probe, face)) {
        FT_Done_Face(face);
        ft_blob_release(blob);
        return -1;
    }

    wui_tk_ft_faces[slot] = (wui_tk_ft_face_slot){
        .styles = { face },
        .blobs = { blob },
        .path = strdup(path),
        .last_used = ++wui_tk_ft_face_stamp,
        .applied_px = px,
        .index = index,
        .slot_reuse = wui_tk_ft_faces[slot].slot_reuse,
        .is_emoji = is_emoji
    };
    return slot;
}

int wui_tk_ft_load_face(const char *path, int index, bool is_emoji) {
    if (!path) {
        return -1;
    }
    FT_Face face = NULL;
    struct wui_tk_ft_font_blob *blob = NULL;
    if (!ft_new_face_cached(path, index, &face, &blob)) {
        return -1;
    }
    return insert_face(face, blob, path, index, is_emoji);
}

int wui_tk_ft_load_embedded_face(const unsigned char *data, size_t len, bool is_emoji) {
    FT_Face face = NULL;
    if (FT_New_Memory_Face(wui_tk_ft_lib, data, (FT_Long)len, 0, &face)) {
        return -1;
    }
    return insert_face(face, NULL, wui_tk_embedded_cards_path, 0, is_emoji);
}

static int defer_face(const char *path, int index, bool is_emoji) {
    if (!path) {
        return -1;
    }
    if (wui_tk_ft_num_faces == WUI_TK_MAX_FACES) {
        return wui_tk_ft_load_face(path, index, is_emoji);
    }
    if (!faces_ensure(wui_tk_ft_num_faces + 1)) {
        return -1;
    }
    int slot = wui_tk_ft_num_faces++;
    wui_tk_ft_faces[slot] = (wui_tk_ft_face_slot){
        .path = strdup(path),
        .last_used = ++wui_tk_ft_face_stamp,
        .applied_px = wui_tk_ft_face_px(),
        .index = index,
        .slot_reuse = wui_tk_ft_faces[slot].slot_reuse,
        .is_emoji = is_emoji,
        .deferred = true
    };
    return slot;
}

static void load_named_face_ex(const char *name, bool defer) {
    int index = 0;
    bool is_emoji = false;
    char *path = resolve_font_path(name, &index, &is_emoji);
    if (!path) {
        return;
    }
    bool duplicate = false;
    for (int i = 0; i < wui_tk_ft_num_faces; i++) {
        if (wui_tk_ft_faces[i].path && wui_tk_ft_faces[i].index == index &&
            strcmp(path, wui_tk_ft_faces[i].path) == 0) {
            duplicate = true;
        }
    }
    if (!duplicate) {
        if (defer) {
            defer_face(path, index, is_emoji);
        } else {
            wui_tk_ft_load_face(path, index, is_emoji);
        }
    }
    free(path);
}

void wui_tk_ft_load_named_face(const char *name) {
    load_named_face_ex(name, false);
}

void wui_tk_ft_defer_named_face(const char *name) {
    load_named_face_ex(name, true);
}

void wui_tk_ft_release_all_faces(void) {
    for (int i = 0; i < wui_tk_ft_num_faces; i++) {
        release_face(i);
    }
    memset(wui_tk_ft_ascii_gid_cache, 0, sizeof(wui_tk_ft_ascii_gid_cache));
    wui_tk_ft_num_faces = 0;
}

static void cfg_specs_clear_locked(void) {
    for (int i = 0; i < WUI_TK_MAX_FACES; i++) {
        free(cfg_specs[i].path);
        for (int s = 0; s < WUI_TK_FONT_VARIANT_COUNT; s++) {
            free(cfg_specs[i].styles[s].path);
        }
        cfg_specs[i] = (struct cfg_face_spec){0};
    }
}

void wui_tk_ft_face_cfg_specs_destroy(void) {
    pthread_mutex_lock(&cfg_style_mu);
    atomic_store_explicit(&wui_tk_ft_configured_faces, 0, memory_order_release);
    cfg_specs_clear_locked();
    pthread_mutex_unlock(&cfg_style_mu);
}

void wui_tk_ft_face_snapshot_configured(void) {
    pthread_mutex_lock(&cfg_style_mu);
    atomic_store_explicit(&wui_tk_ft_configured_faces, 0, memory_order_release);
    cfg_specs_clear_locked();
    int n = (wui_tk_ft_faces && wui_tk_ft_num_faces > 0) ? wui_tk_ft_num_faces : 0;
    if (n > WUI_TK_MAX_FACES) {
        n = WUI_TK_MAX_FACES;
    }
    int count = 0;
    for (int i = 0; i < n; i++) {
        char *copy = wui_tk_ft_faces[i].path ? strdup(wui_tk_ft_faces[i].path) : NULL;
        if (!copy) {
            break;
        }
        cfg_specs[count++] = (struct cfg_face_spec){
            .path = copy,
            .index = wui_tk_ft_faces[i].index,
            .is_emoji = wui_tk_ft_faces[i].is_emoji,
            .deferred = wui_tk_ft_faces[i].deferred
        };
    }
    atomic_store_explicit(&wui_tk_ft_configured_faces, count, memory_order_release);
    pthread_mutex_unlock(&cfg_style_mu);
}

void wui_tk_ft_face_reload_configured(void) {
    struct cfg_face_copy {
        char *path;
        int index;
        bool is_emoji;
        bool deferred;
    } local[WUI_TK_MAX_FACES];
    int count = 0;

    pthread_mutex_lock(&cfg_style_mu);
    int n = atomic_load_explicit(&wui_tk_ft_configured_faces, memory_order_relaxed);
    if (n > WUI_TK_MAX_FACES) {
        n = WUI_TK_MAX_FACES;
    }
    for (int i = 0; i < n; i++) {
        char *copy = cfg_specs[i].path ? strdup(cfg_specs[i].path) : NULL;
        if (!copy) {
            break;
        }
        local[count++] = (struct cfg_face_copy){
            .path = copy,
            .index = cfg_specs[i].index,
            .is_emoji = cfg_specs[i].is_emoji,
            .deferred = cfg_specs[i].deferred
        };
    }
    pthread_mutex_unlock(&cfg_style_mu);

    for (int i = 0; i < count; i++) {
        if (local[i].deferred) {
            defer_face(local[i].path, local[i].index, local[i].is_emoji);
        } else {
            wui_tk_ft_load_face(local[i].path, local[i].index, local[i].is_emoji);
        }
        free(local[i].path);
    }
}

wui_tk_cell_metrics wui_tk_ft_measure_cell(FT_Face face, int px, bool monospace) {
    if (!face || !face->size) {
        return wui_tk_font_thread_metrics;
    }
    FT_Size_Metrics m = face->size->metrics;
    int advance = (int)(m.max_advance >> 6);
    int load_flags = wui_tk_font_ft_load_flags();
    if (monospace && !FT_Load_Char(face, 'M', load_flags)) {
        advance = wui_tk_ft_px_round(face->glyph->advance.x);
    }

    int line = wui_tk_ft_px_round(FT_MulFix(face->height, m.y_scale));
    int ascent = wui_tk_ft_px_round(FT_MulFix(face->ascender, m.y_scale));
    int descent = wui_tk_ft_px_round(FT_MulFix(face->descender, m.y_scale));
    if (descent > 0) {
        descent = -descent;
    }

    wui_tk_cell_metrics t = { .pixel_size = px };
    t.cell_w = advance < 1 ? 1 : advance;
    t.cell_h = line < 1 ? 1 : line;

    t.baseline = ascent + (t.cell_h - (ascent - descent)) / 2;
    if (t.baseline < 0) t.baseline = 0;
    if (t.baseline > t.cell_h) t.baseline = t.cell_h;

    if (!FT_Load_Char(face, '(', load_flags | FT_LOAD_RENDER) && face->glyph->bitmap.rows) {
        t.ink_rows = (int)face->glyph->bitmap.rows;
    } else {
        t.ink_rows = t.cell_h;
    }
    return t;
}

void wui_tk_ft_size_faces(int px) {
    for (int i = 0; i < wui_tk_ft_num_faces; i++) {
        if (wui_tk_ft_faces[i].applied_px == px) {
            continue;
        }
        wui_tk_ft_faces[i].applied_px = px;
        for (int s = 0; s < WUI_TK_FONT_VARIANT_COUNT; s++) {
            if (wui_tk_ft_faces[i].styles[s]) {
                wui_tk_ft_size_face(wui_tk_ft_faces[i].styles[s], px);
            }
        }
        release_face_hb(i);
    }
}

void wui_tk_cell_face_activate(const wui_tk_cell_metrics *m) {
    if (m) {
        wui_tk_ft_size_faces(m->pixel_size);
        wui_tk_font_thread_metrics_set(m);
    }
}
