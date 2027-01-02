/* FreeType face table management, 4-slot worker TLS, mmap font blob sharing, and
 * per-session dlopen Fontconfig resolution. */

#define _GNU_SOURCE
#include "font/internal/freetype.h"

#include <wui_tk/platform.h>

#include <hb-ft.h>

#include <fcntl.h>
#include <limits.h>
#ifdef __GLIBC__
#  include <malloc.h>
#endif
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#  include "font/internal.h"
#  include "font/internal/shared.h"
#  include <io.h>
#  include <sys/stat.h>
#  define strcasecmp _stricmp
#else
#  include <pthread.h>
#  include <strings.h>
#  include <sys/mman.h>
#  include <sys/stat.h>
#  include <unistd.h>
#endif

#define INITIAL_FACE_CAP 16

typedef struct wui_tk_ft_tls_table {
    uint64_t lru_clock;
    wui_tk_ft_tls_slot slots[WUI_TK_FT_TLS_SLOTS];
} wui_tk_ft_tls_table;

static _Thread_local wui_tk_ft_tls_table *ft_tls_table;
#ifdef _WIN32
static DWORD ft_tls_key = FLS_OUT_OF_INDEXES;
static INIT_ONCE ft_tls_once = INIT_ONCE_STATIC_INIT;
#else
static pthread_key_t ft_tls_key;
static pthread_once_t ft_tls_once = PTHREAD_ONCE_INIT;
static bool ft_tls_ready;
#endif

static void ft_tls_slot_clear(wui_tk_ft_tls_slot *ts);

static void ft_tls_table_destroy(void *p) {
    wui_tk_ft_tls_table *tbl = (wui_tk_ft_tls_table *)p;
    if (!tbl) {
        return;
    }
    for (int i = 0; i < WUI_TK_FT_TLS_SLOTS; i++) {
        if (tbl->slots[i].session_id != 0u) {
            ft_tls_slot_clear(&tbl->slots[i]);
        }
    }
    free(tbl);
}

#ifdef _WIN32
static VOID CALLBACK ft_tls_cleanup(void *table) {
    ft_tls_table_destroy(table);
}

static BOOL CALLBACK ft_tls_key_init(PINIT_ONCE once, PVOID param, PVOID *ctx) {
    (void)once;
    (void)param;
    (void)ctx;
    ft_tls_key = FlsAlloc(ft_tls_cleanup);
    return ft_tls_key != FLS_OUT_OF_INDEXES;
}

static bool ft_tls_register(wui_tk_ft_tls_table *table) {
    return InitOnceExecuteOnce(&ft_tls_once, ft_tls_key_init, NULL, NULL) &&
           FlsSetValue(ft_tls_key, table);
}
#else
static void ft_tls_key_init(void) {
    ft_tls_ready = (pthread_key_create(&ft_tls_key, ft_tls_table_destroy) == 0);
}

static bool ft_tls_register(wui_tk_ft_tls_table *table) {
    pthread_once(&ft_tls_once, ft_tls_key_init);
    return ft_tls_ready && !pthread_setspecific(ft_tls_key, table);
}
#endif

struct wui_tk_ft_session *wui_tk_ft_session_get(const wui_tk_font_session *session) {
    return session ? atomic_load_explicit(&session->ft, memory_order_acquire) : NULL;
}

struct wui_tk_ft_session *wui_tk_ft_session_ensure(wui_tk_font_session *session) {
    if (!session) {
        return NULL;
    }
    struct wui_tk_ft_session *ft = atomic_load_explicit(&session->ft, memory_order_acquire);
    if (ft) {
        return ft;
    }
    wui_tk_font_mutex_lock(&session->backend_mu);
    ft = atomic_load_explicit(&session->ft, memory_order_relaxed);
    if (!ft) {
        ft = (struct wui_tk_ft_session *)calloc(1u, sizeof(*ft));
        if (ft) {
            wui_tk_font_mutex_init(&ft->cfg_style_mu);
            wui_tk_font_mutex_init(&ft->style_probe_mu);
            wui_tk_font_mutex_init(&ft->fc_mu);
            wui_tk_font_mutex_init(&ft->fallback_mu);
            atomic_init(&ft->configured_faces, 0);
            atomic_init(&ft->sync_epoch, 0u);
            atomic_init(&ft->fc_ready, false);
            atomic_init(&ft->fallback_ready_flag, false);
            atomic_init(&ft->fallback_gen, 0u);
            ft->cell_mode = true;
            atomic_store_explicit(&session->ft, ft, memory_order_release);
        }
    }
    wui_tk_font_mutex_unlock(&session->backend_mu);
    return ft;
}

void wui_tk_ft_session_free(wui_tk_font_session *session) {
    if (!session) {
        return;
    }
    struct wui_tk_ft_session *ft = atomic_exchange_explicit(&session->ft, NULL, memory_order_acq_rel);
    if (!ft) {
        return;
    }
    wui_tk_font_mutex_destroy(&ft->cfg_style_mu);
    wui_tk_font_mutex_destroy(&ft->style_probe_mu);
    wui_tk_font_mutex_destroy(&ft->fc_mu);
    wui_tk_font_mutex_destroy(&ft->fallback_mu);
    free(ft);
}

wui_tk_ft_tls_slot *wui_tk_ft_tls_find(uint64_t session_id) {
    if (!ft_tls_table || session_id == 0u) {
        return NULL;
    }
    for (int i = 0; i < WUI_TK_FT_TLS_SLOTS; i++) {
        wui_tk_ft_tls_slot *ts = &ft_tls_table->slots[i];
        if (ts->session_id == session_id) {
            ts->lru_stamp = ++ft_tls_table->lru_clock;
            return ts;
        }
    }
    return NULL;
}

wui_tk_ft_tls_slot *wui_tk_ft_tls_get(uint64_t session_id) {
    if (session_id == 0u) {
        return NULL;
    }
    if (!ft_tls_table) {
        ft_tls_table = (wui_tk_ft_tls_table *)calloc(1u, sizeof(*ft_tls_table));
        if (!ft_tls_table) {
            return NULL;
        }
        if (!ft_tls_register(ft_tls_table)) {
            free(ft_tls_table);
            ft_tls_table = NULL;
            return NULL;
        }
    }
    wui_tk_ft_tls_slot *free_slot = NULL;
    wui_tk_ft_tls_slot *oldest = &ft_tls_table->slots[0];
    for (int i = 0; i < WUI_TK_FT_TLS_SLOTS; i++) {
        wui_tk_ft_tls_slot *ts = &ft_tls_table->slots[i];
        if (ts->session_id == session_id) {
            ts->lru_stamp = ++ft_tls_table->lru_clock;
            return ts;
        }
        if (ts->session_id == 0u && !free_slot) {
            free_slot = ts;
        }
        if (ts->session_id != 0u && ts->lru_stamp < oldest->lru_stamp) {
            oldest = ts;
        }
    }
    wui_tk_ft_tls_slot *target = free_slot ? free_slot : oldest;
    if (target->session_id != 0u) {
        ft_tls_slot_clear(target);
    }
    target->session_id = session_id;
    target->lru_stamp = ++ft_tls_table->lru_clock;
    target->cover_version = 1u;
    return target;
}

void wui_tk_ft_tls_evict(uint64_t session_id) {
    if (!ft_tls_table || session_id == 0u) {
        return;
    }
    bool any_live = false;
    for (int i = 0; i < WUI_TK_FT_TLS_SLOTS; i++) {
        wui_tk_ft_tls_slot *ts = &ft_tls_table->slots[i];
        if (ts->session_id == session_id) {
            ft_tls_slot_clear(ts);
        } else if (ts->session_id != 0u) {
            any_live = true;
        }
    }
    /* Release the table itself once its last slot empties so main-thread teardown
     * leaves zero heap allocations behind. */
    if (!any_live) {
        free(ft_tls_table);
        ft_tls_table = NULL;
        (void)ft_tls_register(NULL);
    }
}

void wui_tk_ft_tls_detach_all(void) {
    if (!ft_tls_table) {
        return;
    }
    wui_tk_ft_tls_table *tbl = ft_tls_table;
    ft_tls_table = NULL;
    (void)ft_tls_register(NULL);
    ft_tls_table_destroy(tbl);
}

void wui_tk_ft_ascii_gid_fill(wui_tk_ft_ascii_gid_entry *e, int slot,
                              unsigned slot_reuse, FT_Face ft) {
    for (unsigned cp = 0u; cp < 128u; cp++) {
        e->gid[cp] = (uint32_t)FT_Get_Char_Index(ft, cp);
    }
    e->face = ft;
    e->slot = slot;
    e->slot_reuse = slot_reuse;
}

static bool faces_ensure(wui_tk_ft_tls_slot *ts, int need) {
    if (need <= ts->faces_cap) {
        return true;
    }
    int cap = ts->faces_cap ? ts->faces_cap : INITIAL_FACE_CAP;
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
        ts->faces, (size_t)cap * sizeof(*next));
    if (!next) {
        return false;
    }
    memset(next + ts->faces_cap, 0, (size_t)(cap - ts->faces_cap) * sizeof(*next));
    ts->faces = next;
    ts->faces_cap = cap;
    return true;
}

void wui_tk_ft_faces_release_table(wui_tk_ft_tls_slot *ts) {
    if (!ts) {
        return;
    }
    memset(ts->ascii_gid_cache, 0, sizeof(ts->ascii_gid_cache));
    free(ts->faces);
    ts->faces = NULL;
    ts->faces_cap = 0;
    ts->num_faces = 0;
}

const char wui_tk_embedded_cards_path[] = "embedded:playing-cards";

const wui_tk_font_variant wui_tk_font_style_order[3] = {
    WUI_TK_FONT_VARIANT_BOLD_ITALIC,
    WUI_TK_FONT_VARIANT_BOLD,
    WUI_TK_FONT_VARIANT_ITALIC
};

#ifdef WUI_TK_HAVE_FC_DLOPEN
/* Adds path to cfg's application font set unless the set already contains it.
 * Requires the fontconfig query lock. */
static bool app_font_add_once(const wui_tk_fc_api *fc, FcConfig *cfg, const char *path) {
    FcFontSet *set = fc->FcConfigGetFonts(cfg, WUI_TK_FC_SET_APPLICATION);
    for (int i = 0; set && i < set->nfont; i++) {
        FcChar8 *file = NULL;
        if (fc->FcPatternGetString(set->fonts[i], "file", 0, &file) == WUI_TK_FC_RESULT_MATCH &&
            file && strcmp((const char *)file, path) == 0) {
            return true;
        }
    }
    return fc->FcConfigAppFontAddFile(cfg, (const FcChar8 *)path) != WUI_TK_FC_FALSE;
}

/* Returns how many application font patterns in cfg come from files under dir.
 * Requires the fontconfig query lock. */
static int app_font_count_under(const wui_tk_fc_api *fc, FcConfig *cfg, const char *dir) {
    FcFontSet *set = fc->FcConfigGetFonts(cfg, WUI_TK_FC_SET_APPLICATION);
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

/* Adds dir to cfg's application font set unless the set already contains a font file from
 * that directory. Returns false when fontconfig rejects the directory. Requires the
 * fontconfig query lock. */
static bool app_font_add_dir_once(const wui_tk_fc_api *fc, FcConfig *cfg, const char *dir) {
    FcFontSet *set = fc->FcConfigGetFonts(cfg, WUI_TK_FC_SET_APPLICATION);
    size_t len = strlen(dir);
    for (int i = 0; set && i < set->nfont; i++) {
        FcChar8 *file = NULL;
        if (fc->FcPatternGetString(set->fonts[i], "file", 0, &file) == WUI_TK_FC_RESULT_MATCH &&
            file && strncmp((const char *)file, dir, len) == 0 &&
            ((const char *)file)[len] == '/') {
            return true;
        }
    }
    return fc->FcConfigAppFontAddDir(cfg, (const FcChar8 *)dir) != WUI_TK_FC_FALSE;
}
#endif

#ifdef _WIN32
/* Reuse the UTF-16 file loader of the proportional font backend. Separate
 * read-only views of an installed face share physical pages on Windows. */
struct wui_tk_ft_font_blob {
    wui_tk_font_blob *file;
    const FT_Byte *data;
    size_t size;
};

void wui_tk_ft_blob_release(struct wui_tk_ft_font_blob *b) {
    if (b) {
        wui_tk_font_blob_free_storage(b->file);
        free(b);
    }
}

static struct wui_tk_ft_font_blob *ft_blob_acquire(const char *path) {
    struct wui_tk_ft_font_blob *b = calloc(1, sizeof(*b));
    if (!b) return NULL;
    if (wui_tk_font_blob_open_file(path, &b->file) != WUI_TK_OK ||
        !b->file->len || b->file->len > LONG_MAX) {
        wui_tk_ft_blob_release(b);
        return NULL;
    }
    b->data = b->file->bytes;
    b->size = b->file->len;
    return b;
}
#else
/* Process-wide immutable mmap cache of font file bytes, refcounted per live FT_Face. */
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

void wui_tk_ft_blob_release(struct wui_tk_ft_font_blob *b) {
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

#endif

bool wui_tk_ft_new_face_cached(wui_tk_ft_tls_slot *ts, const char *path, int index,
                               FT_Face *out_face, struct wui_tk_ft_font_blob **out_blob) {
    *out_face = NULL;
    *out_blob = NULL;
    if (!ts || !ts->ft_lib) {
        return false;
    }
    struct wui_tk_ft_font_blob *blob = ft_blob_acquire(path);
    if (!blob) {
        return false;
    }
    FT_Face face = NULL;
    if (FT_New_Memory_Face(ts->ft_lib, blob->data, (FT_Long)blob->size, index, &face) != 0) {
        wui_tk_ft_blob_release(blob);
        return false;
    }
    *out_face = face;
    *out_blob = blob;
    return true;
}

static void fc_trim_heap(void) {
#if defined(__GLIBC__) && !defined(__SANITIZE_ADDRESS__)
    malloc_trim(0);
#endif
}

static bool fc_ensure_locked(struct wui_tk_ft_session *ft) {
#ifdef WUI_TK_HAVE_FC_DLOPEN
    if (ft->fc_cfg) {
        return true;
    }
    if (!wui_tk_fc_retain()) {
        return false;
    }
    const wui_tk_fc_api *fc = wui_tk_fc_get();
    if (!fc || !fc->FcInitLoadConfigAndFonts) {
        wui_tk_fc_release_ref();
        return false;
    }
    wui_tk_fc_query_lock();
    FcConfig *cfg = fc->FcInitLoadConfigAndFonts();
    if (!cfg) {
        wui_tk_fc_query_unlock();
        wui_tk_fc_release_ref();
        return false;
    }
    if (fc->FcConfigAppFontAddDir) {
        char app_fonts[WUI_TK_APP_IDENTITY_PATH_MAX];
        if (wui_tk_app_identity_data_path(wui_tk_app_identity_current(), app_fonts,
                                          sizeof(app_fonts), "fonts")) {
            fc->FcConfigAppFontAddDir(cfg, (const FcChar8 *)app_fonts);
        }
        for (size_t i = 0u; i < ft->app_font_dir_count; i++) {
            (void)app_font_add_dir_once(fc, cfg, ft->app_font_dirs[i]);
        }
        for (size_t i = 0u; i < ft->app_font_count; i++) {
            (void)app_font_add_once(fc, cfg, ft->app_font_files[i]);
        }
    }
    wui_tk_fc_query_unlock();
    ft->fc_cfg = cfg;
    atomic_store_explicit(&ft->fc_ready, true, memory_order_release);
    return true;
#else
    (void)ft;
    return false;
#endif
}

static void fc_release_locked(struct wui_tk_ft_session *ft) {
#ifdef WUI_TK_HAVE_FC_DLOPEN
    if (ft->fc_pins > 0) {
        return;
    }
    if (ft->fc_cfg) {
        const wui_tk_fc_api *fc = wui_tk_fc_get();
        if (fc && fc->FcConfigDestroy) {
            wui_tk_fc_query_lock();
            fc->FcConfigDestroy(ft->fc_cfg);
            wui_tk_fc_query_unlock();
        }
        ft->fc_cfg = NULL;
    }
    if (atomic_load_explicit(&ft->fc_ready, memory_order_relaxed)) {
        atomic_store_explicit(&ft->fc_ready, false, memory_order_release);
        wui_tk_fc_release_ref();
    }
    fc_trim_heap();
#else
    (void)ft;
#endif
}

bool wui_tk_ft_fc_pin(wui_tk_font_session *session) {
    struct wui_tk_ft_session *ft = wui_tk_ft_session_ensure(session);
    if (!ft) {
        return false;
    }
    wui_tk_font_mutex_lock(&ft->fc_mu);
    bool ok = fc_ensure_locked(ft);
    if (ok) {
        ft->fc_pins++;
    }
    wui_tk_font_mutex_unlock(&ft->fc_mu);
    return ok;
}

void wui_tk_ft_fc_unpin(wui_tk_font_session *session) {
    struct wui_tk_ft_session *ft = wui_tk_ft_session_get(session);
    if (!ft) {
        return;
    }
    wui_tk_font_mutex_lock(&ft->fc_mu);
    if (ft->fc_pins > 0) {
        ft->fc_pins--;
    }
    fc_release_locked(ft);
    wui_tk_font_mutex_unlock(&ft->fc_mu);
}

#ifdef WUI_TK_HAVE_FC_DLOPEN
FcConfig *wui_tk_ft_fc_config(const wui_tk_font_session *session) {
    struct wui_tk_ft_session *ft = wui_tk_ft_session_get(session);
    return ft ? ft->fc_cfg : NULL;
}

FcConfig *wui_tk_ft_fc_acquire_for_session(wui_tk_font_session *session) {
    if (!wui_tk_ft_fc_pin(session)) {
        return NULL;
    }
    const wui_tk_fc_api *fc = wui_tk_fc_get();
    FcConfig *base = wui_tk_ft_fc_config(session);
    if (!fc || !base || !fc->FcConfigReference) {
        wui_tk_ft_fc_unpin(session);
        return NULL;
    }
    wui_tk_fc_query_lock();
    FcConfig *ref = fc->FcConfigReference(base);
    wui_tk_fc_query_unlock();
    if (!ref) {
        wui_tk_ft_fc_unpin(session);
        return NULL;
    }
    return ref;
}

void wui_tk_ft_fc_release_for_session(wui_tk_font_session *session, FcConfig *cfg) {
    if (!cfg) {
        return;
    }
    const wui_tk_fc_api *fc = wui_tk_fc_get();
    if (fc && fc->FcConfigDestroy) {
        wui_tk_fc_query_lock();
        fc->FcConfigDestroy(cfg);
        wui_tk_fc_query_unlock();
    }
    wui_tk_ft_fc_unpin(session);
}
#endif

bool wui_tk_ft_app_font_add(wui_tk_font_session *session, const char *path) {
#ifdef WUI_TK_HAVE_FC_DLOPEN
    if (!session || !path || path[0] == '\0') {
        return false;
    }
    struct wui_tk_ft_session *ft = wui_tk_ft_session_ensure(session);
    if (!ft) {
        return false;
    }
    wui_tk_font_mutex_lock(&ft->fc_mu);
    if (ft->app_font_count == ft->app_font_cap) {
        size_t cap = ft->app_font_cap ? ft->app_font_cap * 2u : 4u;
        char **grown = (char **)realloc(ft->app_font_files, cap * sizeof(*grown));
        if (!grown) {
            wui_tk_font_mutex_unlock(&ft->fc_mu);
            return false;
        }
        ft->app_font_files = grown;
        ft->app_font_cap = cap;
    }
    char *copy = strdup(path);
    bool ok = copy != NULL;
    if (ok && ft->fc_cfg) {
        const wui_tk_fc_api *fc = wui_tk_fc_get();
        wui_tk_fc_query_lock();
        ok = fc && app_font_add_once(fc, ft->fc_cfg, copy);
        wui_tk_fc_query_unlock();
    }
    if (ok) {
        ft->app_font_files[ft->app_font_count++] = copy;
    } else {
        free(copy);
    }
    wui_tk_font_mutex_unlock(&ft->fc_mu);
    return ok;
#else
    (void)session;
    (void)path;
    return false;
#endif
}

wui_tk_status wui_tk_ft_app_dir_add(wui_tk_font_session *session, const char *path,
                                    bool *changed) {
#ifdef WUI_TK_HAVE_FC_DLOPEN
    if (changed) {
        *changed = false;
    }
    if (!session || !path || path[0] == '\0') {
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
    struct wui_tk_ft_session *ft = wui_tk_ft_session_ensure(session);
    if (!ft) {
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    wui_tk_font_mutex_lock(&ft->fc_mu);
    for (size_t i = 0u; i < ft->app_font_dir_count; i++) {
        if (strcmp(ft->app_font_dirs[i], resolved) == 0) {
            /* A repeated attachment changes nothing, so it also bumps no epoch. */
            wui_tk_font_mutex_unlock(&ft->fc_mu);
            return WUI_TK_OK;
        }
    }
    if (!fc_ensure_locked(ft)) {
        wui_tk_font_mutex_unlock(&ft->fc_mu);
        return WUI_TK_ERR_IO;
    }
    const wui_tk_fc_api *fc = wui_tk_fc_get();
    wui_tk_fc_query_lock();
    bool ok = fc && app_font_add_dir_once(fc, ft->fc_cfg, resolved);
    /* Only faces change text resolution, so a directory that adds no pattern is a
     * successful no-op and bumps no epoch. */
    int added = ok ? app_font_count_under(fc, ft->fc_cfg, resolved) : 0;
    wui_tk_fc_query_unlock();
    if (!ok) {
        fc_release_locked(ft);
        wui_tk_font_mutex_unlock(&ft->fc_mu);
        return WUI_TK_ERR_IO;
    }
    if (added == 0) {
        fc_release_locked(ft);
        wui_tk_font_mutex_unlock(&ft->fc_mu);
        return WUI_TK_OK;
    }
    if (ft->app_font_dir_count == ft->app_font_dir_cap) {
        size_t cap = ft->app_font_dir_cap ? ft->app_font_dir_cap * 2u : 4u;
        char **grown = (char **)realloc(ft->app_font_dirs, cap * sizeof(*grown));
        if (!grown) {
            fc_release_locked(ft);
            wui_tk_font_mutex_unlock(&ft->fc_mu);
            return WUI_TK_ERR_OUT_OF_MEMORY;
        }
        ft->app_font_dirs = grown;
        ft->app_font_dir_cap = cap;
    }
    char *copy = strdup(resolved);
    if (!copy) {
        fc_release_locked(ft);
        wui_tk_font_mutex_unlock(&ft->fc_mu);
        return WUI_TK_ERR_OUT_OF_MEMORY;
    }
    ft->app_font_dirs[ft->app_font_dir_count++] = copy;
    if (changed) {
        *changed = true;
    }
    wui_tk_font_mutex_unlock(&ft->fc_mu);
    return WUI_TK_OK;
#else
    (void)session;
    (void)path;
    (void)changed;
    return WUI_TK_ERR_UNSUPPORTED;
#endif
}

void wui_tk_ft_fc_fini(struct wui_tk_ft_session *ft) {
    if (!ft) {
        return;
    }
    wui_tk_font_mutex_lock(&ft->fc_mu);
    for (size_t i = 0u; i < ft->app_font_count; i++) {
        free(ft->app_font_files[i]);
    }
    free(ft->app_font_files);
    ft->app_font_files = NULL;
    ft->app_font_count = 0u;
    ft->app_font_cap = 0u;
    for (size_t i = 0u; i < ft->app_font_dir_count; i++) {
        free(ft->app_font_dirs[i]);
    }
    free(ft->app_font_dirs);
    ft->app_font_dirs = NULL;
    ft->app_font_dir_count = 0u;
    ft->app_font_dir_cap = 0u;
    ft->fc_pins = 0;
    fc_release_locked(ft);
    wui_tk_font_mutex_unlock(&ft->fc_mu);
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
    if (!face) {
        return false;
    }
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
FcPattern *wui_tk_ft_fc_font_match(FcConfig *cfg, FcPattern *pat) {
    const wui_tk_fc_api *fc = wui_tk_fc_get();
    if (!fc || !cfg || !pat) {
        return NULL;
    }
    fc->FcConfigSubstitute(cfg, pat, WUI_TK_FC_MATCH_PATTERN);
    fc->FcDefaultSubstitute(pat);
    FcResult result = WUI_TK_FC_RESULT_NO_MATCH;
    return fc->FcFontMatch(cfg, pat, &result);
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
static bool fc_file_weight_matches(wui_tk_font_session *session, const char *path,
                                   int index, int wanted) {
    if (!path || !wui_tk_ft_fc_pin(session)) {
        return true;
    }
    const wui_tk_fc_api *fc = wui_tk_fc_get();
    if (!fc || !fc->FcFreeTypeQuery) {
        wui_tk_ft_fc_unpin(session);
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
    wui_tk_ft_fc_unpin(session);
    return ok;
}
#endif

static FT_Face load_verified_style_face(wui_tk_font_session *session, wui_tk_ft_tls_slot *ts,
                                        const char *path, int index, int slant, int weight,
                                        struct wui_tk_ft_font_blob **out_blob) {
    FT_Face styled = NULL;
    struct wui_tk_ft_font_blob *blob = NULL;
    if (!wui_tk_ft_new_face_cached(ts, path, index, &styled, &blob)) {
        return NULL;
    }
#ifdef WUI_TK_HAVE_FC_DLOPEN
    if ((slant != WUI_TK_FC_SLANT_ROMAN && !(styled->style_flags & FT_STYLE_FLAG_ITALIC)) ||
        !fc_file_weight_matches(session, path, index, weight)) {
        FT_Done_Face(styled);
        wui_tk_ft_blob_release(blob);
        return NULL;
    }
#else
    (void)session;
    (void)slant;
    (void)weight;
#endif
    *out_blob = blob;
    return styled;
}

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
static void style_probe_id_add_file(wui_tk_font_session *session, struct style_probe_id *id,
                                    const char *path, int index, bool take_weight) {
    if (!path || !wui_tk_ft_fc_pin(session)) {
        return;
    }
    const wui_tk_fc_api *fc = wui_tk_fc_get();
    if (!fc || !fc->FcFreeTypeQuery) {
        wui_tk_ft_fc_unpin(session);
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
    wui_tk_ft_fc_unpin(session);
}
#endif

static FT_Face probe_style_face(wui_tk_font_session *session, wui_tk_ft_tls_slot *ts,
                                const struct style_probe_id *id, int slant,
                                struct wui_tk_ft_font_blob **out_blob,
                                char **out_path, int *out_index) {
    *out_blob = NULL;
    *out_path = NULL;
    *out_index = 0;
#ifdef WUI_TK_HAVE_FC_DLOPEN
    if (!id || id->n_family == 0 || !wui_tk_ft_fc_pin(session)) {
        return NULL;
    }
    const wui_tk_fc_api *fc = wui_tk_fc_get();
    FcConfig *cfg = wui_tk_ft_fc_config(session);
    if (!fc || !cfg) {
        wui_tk_ft_fc_unpin(session);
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
        match = wui_tk_ft_fc_font_match(cfg, pat);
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
    wui_tk_ft_fc_unpin(session);
    if (!matched_path) {
        return NULL;
    }
    FT_Face styled = load_verified_style_face(session, ts, matched_path, index, slant, id->weight,
                                              out_blob);
    if (styled) {
        *out_path = matched_path;
        *out_index = index;
    } else {
        free(matched_path);
    }
    return styled;
#else
    (void)session;
    (void)ts;
    (void)id;
    (void)slant;
    return NULL;
#endif
}

static FT_Face probe_slot_style_face(wui_tk_font_session *session, wui_tk_ft_tls_slot *ts,
                                     const wui_tk_ft_face_slot *f, FT_Face regular,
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
    style_probe_id_add_file(session, &id, f->path, f->index,
                            (variant & WUI_TK_FONT_VARIANT_BOLD) == 0);
#endif
    style_probe_id_add_family(&id, regular->family_name);
    FT_Face styled = probe_style_face(session, ts, &id, slant, out_blob, out_path, out_index);
    style_probe_id_clear(&id);
    return styled;
}

static bool slot_matches_cfg_locked(const struct wui_tk_ft_session *ft, int slot_idx,
                                    const wui_tk_ft_face_slot *f) {
    int cfg = atomic_load_explicit(&ft->configured_faces, memory_order_relaxed);
    return slot_idx >= 0 && slot_idx < cfg &&
           f->path && ft->cfg_specs[slot_idx].path &&
           ft->cfg_specs[slot_idx].index == f->index &&
           strcmp(ft->cfg_specs[slot_idx].path, f->path) == 0;
}

static FT_Face load_style_face(wui_tk_font_session *session, struct wui_tk_ft_session *ft,
                               wui_tk_ft_tls_slot *ts, int slot_idx,
                               const wui_tk_ft_face_slot *f, wui_tk_font_variant variant,
                               FT_Face regular, int slant, int weight,
                               struct wui_tk_ft_font_blob **out_blob) {
    *out_blob = NULL;
    if (!regular || !regular->family_name) {
        return NULL;
    }

    wui_tk_font_mutex_lock(&ft->cfg_style_mu);
    bool is_cfg = slot_matches_cfg_locked(ft, slot_idx, f);
    uint8_t state = is_cfg ? ft->cfg_specs[slot_idx].styles[variant].state : WUI_TK_CFG_STYLE_UNPROBED;
    char *cached_path = (is_cfg && state == WUI_TK_CFG_STYLE_FOUND &&
                         ft->cfg_specs[slot_idx].styles[variant].path)
        ? strdup(ft->cfg_specs[slot_idx].styles[variant].path) : NULL;
    int cached_index = is_cfg ? ft->cfg_specs[slot_idx].styles[variant].index : 0;
    wui_tk_font_mutex_unlock(&ft->cfg_style_mu);

    if (is_cfg && state == WUI_TK_CFG_STYLE_NONE) {
        return NULL;
    }
    if (cached_path) {
        FT_Face styled = load_verified_style_face(session, ts, cached_path, cached_index, slant,
                                                  weight, out_blob);
        free(cached_path);
        return styled;
    }

    if (!is_cfg) {
        char *unused_path = NULL;
        int unused_index = 0;
        FT_Face styled = probe_slot_style_face(session, ts, f, regular, variant, slant, weight,
                                               out_blob, &unused_path, &unused_index);
        free(unused_path);
        return styled;
    }

    wui_tk_font_mutex_lock(&ft->style_probe_mu);
    wui_tk_font_mutex_lock(&ft->cfg_style_mu);
    is_cfg = slot_matches_cfg_locked(ft, slot_idx, f);
    state = is_cfg ? ft->cfg_specs[slot_idx].styles[variant].state : WUI_TK_CFG_STYLE_UNPROBED;
    cached_path = (is_cfg && state == WUI_TK_CFG_STYLE_FOUND &&
                   ft->cfg_specs[slot_idx].styles[variant].path)
        ? strdup(ft->cfg_specs[slot_idx].styles[variant].path) : NULL;
    cached_index = is_cfg ? ft->cfg_specs[slot_idx].styles[variant].index : 0;
    wui_tk_font_mutex_unlock(&ft->cfg_style_mu);

    FT_Face styled = NULL;
    if (is_cfg && state == WUI_TK_CFG_STYLE_NONE) {
        wui_tk_font_mutex_unlock(&ft->style_probe_mu);
        return NULL;
    }
    if (cached_path) {
        styled = load_verified_style_face(session, ts, cached_path, cached_index, slant, weight,
                                          out_blob);
        free(cached_path);
        wui_tk_font_mutex_unlock(&ft->style_probe_mu);
        return styled;
    }

    char *found_path = NULL;
    int found_index = 0;
    styled = probe_slot_style_face(session, ts, f, regular, variant, slant, weight,
                                   out_blob, &found_path, &found_index);
    wui_tk_font_mutex_lock(&ft->cfg_style_mu);
    if (slot_matches_cfg_locked(ft, slot_idx, f) &&
        ft->cfg_specs[slot_idx].styles[variant].state == WUI_TK_CFG_STYLE_UNPROBED) {
        if (styled && found_path) {
            ft->cfg_specs[slot_idx].styles[variant].path = found_path;
            ft->cfg_specs[slot_idx].styles[variant].index = found_index;
            ft->cfg_specs[slot_idx].styles[variant].state = WUI_TK_CFG_STYLE_FOUND;
            found_path = NULL;
        } else {
            ft->cfg_specs[slot_idx].styles[variant].state = WUI_TK_CFG_STYLE_NONE;
        }
    }
    wui_tk_font_mutex_unlock(&ft->cfg_style_mu);
    wui_tk_font_mutex_unlock(&ft->style_probe_mu);
    free(found_path);
    return styled;
}

int wui_tk_ft_face_px(const wui_tk_ft_tls_slot *ts) {
    return (ts && ts->num_faces > 0) ? ts->faces[0].applied_px : 0;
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

void wui_tk_ft_ensure_primary_face(wui_tk_ft_tls_slot *ts, int i) {
    if (!ts || i < 0 || i >= ts->num_faces || !ts->faces[i].deferred) {
        return;
    }
    wui_tk_ft_face_slot *f = &ts->faces[i];
    if (!f->path) {
        return;
    }
    FT_Face face = NULL;
    struct wui_tk_ft_font_blob *blob = NULL;
    if (!wui_tk_ft_new_face_cached(ts, f->path, f->index, &face, &blob)) {
        return;
    }
    if (!slot_size_face(f, face)) {
        FT_Done_Face(face);
        wui_tk_ft_blob_release(blob);
        return;
    }
    f->styles[0] = face;
    f->blobs[0] = blob;
    f->deferred = false;
    f->last_used = ++ts->face_stamp;
}

void wui_tk_ft_ensure_styled_face(wui_tk_font_session *session, struct wui_tk_ft_session *ft,
                                  wui_tk_ft_tls_slot *ts, int i, wui_tk_font_variant variant) {
    if (!ts || !ft || i < 0 || i >= ts->num_faces || !variant ||
        (unsigned)variant >= WUI_TK_FONT_VARIANT_COUNT) {
        return;
    }
    wui_tk_ft_ensure_primary_face(ts, i);
    wui_tk_ft_face_slot *f = &ts->faces[i];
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
    f->styles[variant] = load_style_face(session, ft, ts, i, f, variant,
                                         f->styles[WUI_TK_FONT_VARIANT_REGULAR],
                                         slant, weight, &f->blobs[variant]);
    if (f->styles[variant] && !slot_size_face(f, f->styles[variant])) {
        FT_Done_Face(f->styles[variant]);
        wui_tk_ft_blob_release(f->blobs[variant]);
        f->styles[variant] = NULL;
        f->blobs[variant] = NULL;
    }
}

static bool style_covers(wui_tk_font_session *session, struct wui_tk_ft_session *ft,
                         wui_tk_ft_tls_slot *ts, int i, const uint32_t *cps, int len,
                         wui_tk_font_variant variant) {
    if (i < 0 || i >= ts->num_faces || (unsigned)variant >= WUI_TK_FONT_VARIANT_COUNT) {
        return false;
    }
    wui_tk_ft_ensure_styled_face(session, ft, ts, i, variant);
    FT_Face ft_face = ts->faces[i].styles[variant];
    if (!ft_face) {
        return false;
    }
    const uint32_t *ascii_gid = NULL;
    for (int k = 0; k < len; k++) {
        uint32_t cp = cps[k];
        uint32_t gid;
        if (WUI_TK_EXPECT(cp < 128u, 1)) {
            if (WUI_TK_EXPECT(!ascii_gid, 0)) {
                ascii_gid = wui_tk_ft_ascii_gids(ts, i, variant, ft_face);
            }
            gid = ascii_gid[cp];
        } else {
            gid = (uint32_t)FT_Get_Char_Index(ft_face, cp);
        }
        if (!gid) {
            return false;
        }
    }
    return true;
}

wui_tk_font_variant wui_tk_ft_pick_face_style(wui_tk_font_session *session,
                                              struct wui_tk_ft_session *ft,
                                              wui_tk_ft_tls_slot *ts, int i,
                                              const uint32_t *cps, int len,
                                              wui_tk_font_variant want) {
    for (int a = 0; a < 3; a++) {
        if ((wui_tk_font_style_order[a] & want) == wui_tk_font_style_order[a] &&
            style_covers(session, ft, ts, i, cps, len, wui_tk_font_style_order[a])) {
            return wui_tk_font_style_order[a];
        }
    }
    return WUI_TK_FONT_VARIANT_REGULAR;
}

hb_font_t *wui_tk_ft_face_hb_font(wui_tk_font_session *session, struct wui_tk_ft_session *ft,
                                  wui_tk_ft_tls_slot *ts, int i, wui_tk_font_variant variant) {
    if (!ts || i < 0 || i >= ts->num_faces || (unsigned)variant >= WUI_TK_FONT_VARIANT_COUNT) {
        return NULL;
    }
    wui_tk_ft_ensure_primary_face(ts, i);
    if (variant && !ts->faces[i].styles[variant]) {
        wui_tk_ft_ensure_styled_face(session, ft, ts, i, variant);
        if (!ts->faces[i].styles[variant]) {
            variant = WUI_TK_FONT_VARIANT_REGULAR;
        }
    }
    if (!ts->faces[i].styles[variant]) {
        return NULL;
    }
    if (!ts->faces[i].hb[variant]) {
        ts->faces[i].hb[variant] =
            hb_ft_font_create_referenced(ts->faces[i].styles[variant]);
        if (ts->faces[i].hb[variant]) {
            hb_ft_font_set_load_flags(ts->faces[i].hb[variant],
                                      wui_tk_font_ft_load_flags(session));
        }
    }
    return ts->faces[i].hb[variant];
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

/* A family name can match a file or directory in the working directory, so only a name with a
 * separator counts as a path. */
static bool names_font_file(const char *name) {
#ifdef _WIN32
    struct _stat64 st;
    return strpbrk(name, "/\\") && _access(name, 4) == 0 && _stat64(name, &st) == 0 &&
           (st.st_mode & _S_IFMT) == _S_IFREG;
#else
    struct stat st;
    return strchr(name, '/') && access(name, R_OK) == 0 && stat(name, &st) == 0 &&
           S_ISREG(st.st_mode);
#endif
}

static char *resolve_font_path(wui_tk_font_session *session, const char *name_or_pattern,
                               int *index, bool *is_emoji) {
    *index = 0;
    *is_emoji = false;
    if (!name_or_pattern || !name_or_pattern[0]) {
        return NULL;
    }
    if (names_font_file(name_or_pattern)) {
#ifdef WUI_TK_HAVE_FC_DLOPEN
        if (wui_tk_ft_fc_pin(session)) {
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
            wui_tk_ft_fc_unpin(session);
        }
#endif
        return strdup(name_or_pattern);
    }

#ifdef WUI_TK_HAVE_FC_DLOPEN
    if (!wui_tk_ft_fc_pin(session)) {
        return NULL;
    }
    const wui_tk_fc_api *fc = wui_tk_fc_get();
    FcConfig *cfg = wui_tk_ft_fc_config(session);
    if (!fc || !cfg) {
        wui_tk_ft_fc_unpin(session);
        return NULL;
    }
    wui_tk_ft_fc_query_lock();
    FcPattern *pat = fc->FcNameParse((const FcChar8 *)name_or_pattern);
    char *font_path = NULL;
    if (pat) {
        FcPattern *font = wui_tk_ft_fc_font_match(cfg, pat);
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
    wui_tk_ft_fc_unpin(session);
    return font_path;
#elif defined(_WIN32)
    wui_tk_font_system *sys = wui_tk_font_shared_system(session);
    if (!sys || !sys->backend->find_family_font) return NULL;
    char path[4096], family[WUI_TK_FONT_FAMILY_NAME_MAX];
    const char *p = name_or_pattern;
    while (*p) {
        p += strspn(p, " \t,");
        size_t len = strcspn(p, ",");
        const char *start = p;
        p += len;
        while (len && (start[len - 1] == ' ' || start[len - 1] == '\t')) --len;
        if (!len || len >= sizeof(family)) continue;
        memcpy(family, start, len);
        family[len] = '\0';
        uint32_t face = 0;
        wui_tk_font_mutex_lock(&sys->mutex);
        bool found = sys->backend->find_family_font(sys, family, 400, false,
                                                    path, sizeof(path), &face);
        wui_tk_font_mutex_unlock(&sys->mutex);
        if (found) {
            *index = (int)face;
            *is_emoji = !_stricmp(family, "Segoe UI Emoji") || !_stricmp(family, "emoji");
            return strdup(path);
        }
    }
    return NULL;
#else
    (void)session;
    return NULL;
#endif
}

static void release_face_hb(wui_tk_ft_tls_slot *ts, int i) {
    for (int s = 0; s < WUI_TK_FONT_VARIANT_COUNT; s++) {
        if (ts->faces[i].hb[s]) {
            hb_font_destroy(ts->faces[i].hb[s]);
        }
        ts->faces[i].hb[s] = NULL;
    }
}

static void release_face(wui_tk_ft_tls_slot *ts, int i) {
    unsigned gen = ts->faces[i].slot_reuse + 1u;
    for (unsigned v = 0u; v < WUI_TK_FONT_VARIANT_COUNT; v++) {
        unsigned idx = (((unsigned)i << 2) | v) & (WUI_TK_FT_ASCII_GID_ENTRIES - 1u);
        if (ts->ascii_gid_cache[idx].slot == i) {
            ts->ascii_gid_cache[idx].face = NULL;
        }
    }
    release_face_hb(ts, i);
    for (int s = 0; s < WUI_TK_FONT_VARIANT_COUNT; s++) {
        if (ts->faces[i].styles[s]) {
            FT_Done_Face(ts->faces[i].styles[s]);
        }
        wui_tk_ft_blob_release(ts->faces[i].blobs[s]);
    }
    free(ts->faces[i].path);
    ts->faces[i] = (wui_tk_ft_face_slot){0};
    ts->faces[i].slot_reuse = gen;
}

static void ft_tls_slot_clear(wui_tk_ft_tls_slot *ts) {
    ts->last_scan.cps = NULL;
    /* Destroy cached FT_BitmapGlyphs and HB buffer before FT_Done_Face/FT_Done_FreeType. */
    wui_tk_ft_shape_slot_reset(ts);
    wui_tk_ft_fallback_slot_reset(ts);
    wui_tk_ft_release_all_faces(ts);
    wui_tk_ft_faces_release_table(ts);
    if (ts->ft_lib) {
        FT_Done_FreeType(ts->ft_lib);
        ts->ft_lib = NULL;
    }
    ts->session_id = 0u;
    ts->lru_stamp = 0u;
    ts->synced_epoch = 0u;
    ts->face_stamp = 0u;
}

static int insert_face(const struct wui_tk_ft_session *ft, wui_tk_ft_tls_slot *ts,
                       FT_Face face, struct wui_tk_ft_font_blob *blob, const char *path,
                       int index, bool is_emoji) {
    bool evict = ts->num_faces == WUI_TK_MAX_FACES;
    int slot = ts->num_faces;
    int px = wui_tk_ft_face_px(ts);
    if (evict) {
        int cfg = wui_tk_ft_configured_faces_count(ft);
        if (cfg >= WUI_TK_MAX_FACES) {
            FT_Done_Face(face);
            wui_tk_ft_blob_release(blob);
            return -1;
        }
        slot = cfg;
        for (int i = cfg + 1; i < ts->num_faces; i++) {
            if (ts->faces[i].last_used < ts->faces[slot].last_used) {
                slot = i;
            }
        }
        px = ts->faces[slot].applied_px;
    } else if (!faces_ensure(ts, ts->num_faces + 1)) {
        FT_Done_Face(face);
        wui_tk_ft_blob_release(blob);
        return -1;
    }

    wui_tk_ft_face_slot probe = { .applied_px = px };
    char *path_copy = strdup(path);
    if (!path_copy || !slot_size_face(&probe, face)) {
        free(path_copy);
        FT_Done_Face(face);
        wui_tk_ft_blob_release(blob);
        return -1;
    }

    if (evict) {
        release_face(ts, slot);
    } else {
        slot = ts->num_faces++;
    }

    ts->faces[slot] = (wui_tk_ft_face_slot){
        .styles = { face },
        .blobs = { blob },
        .path = path_copy,
        .last_used = ++ts->face_stamp,
        .applied_px = px,
        .index = index,
        .slot_reuse = ts->faces[slot].slot_reuse,
        .is_emoji = is_emoji
    };
    return slot;
}

int wui_tk_ft_load_face(const struct wui_tk_ft_session *ft, wui_tk_ft_tls_slot *ts,
                        const char *path, int index, bool is_emoji) {
    if (!ts || !path) {
        return -1;
    }
    FT_Face face = NULL;
    struct wui_tk_ft_font_blob *blob = NULL;
    if (!wui_tk_ft_new_face_cached(ts, path, index, &face, &blob)) {
        return -1;
    }
    return insert_face(ft, ts, face, blob, path, index, is_emoji);
}

int wui_tk_ft_load_embedded_face(const struct wui_tk_ft_session *ft, wui_tk_ft_tls_slot *ts,
                                 const unsigned char *data, size_t len, bool is_emoji) {
    if (!ts || !ts->ft_lib) {
        return -1;
    }
    FT_Face face = NULL;
    if (FT_New_Memory_Face(ts->ft_lib, data, (FT_Long)len, 0, &face)) {
        return -1;
    }
    return insert_face(ft, ts, face, NULL, wui_tk_embedded_cards_path, 0, is_emoji);
}

static int defer_face(const struct wui_tk_ft_session *ft, wui_tk_ft_tls_slot *ts,
                      const char *path, int index, bool is_emoji) {
    if (!ts || !path) {
        return -1;
    }
    if (ts->num_faces == WUI_TK_MAX_FACES) {
        return wui_tk_ft_load_face(ft, ts, path, index, is_emoji);
    }
    if (!faces_ensure(ts, ts->num_faces + 1)) {
        return -1;
    }
    char *path_copy = strdup(path);
    if (!path_copy) {
        return -1;
    }
    int slot = ts->num_faces++;
    ts->faces[slot] = (wui_tk_ft_face_slot){
        .path = path_copy,
        .last_used = ++ts->face_stamp,
        .applied_px = wui_tk_ft_face_px(ts),
        .index = index,
        .slot_reuse = ts->faces[slot].slot_reuse,
        .is_emoji = is_emoji,
        .deferred = true
    };
    return slot;
}

static void load_named_face_ex(wui_tk_font_session *session, struct wui_tk_ft_session *ft,
                               wui_tk_ft_tls_slot *ts, const char *name, bool defer) {
    int index = 0;
    bool is_emoji = false;
    char *path = resolve_font_path(session, name, &index, &is_emoji);
    if (!path) {
        return;
    }
    bool duplicate = false;
    for (int i = 0; i < ts->num_faces; i++) {
        if (ts->faces[i].path && ts->faces[i].index == index &&
            strcmp(path, ts->faces[i].path) == 0) {
            duplicate = true;
        }
    }
    if (!duplicate) {
        if (defer) {
            defer_face(ft, ts, path, index, is_emoji);
        } else {
            wui_tk_ft_load_face(ft, ts, path, index, is_emoji);
        }
    }
    free(path);
}

void wui_tk_ft_load_named_face(wui_tk_font_session *session, struct wui_tk_ft_session *ft,
                               wui_tk_ft_tls_slot *ts, const char *name) {
    load_named_face_ex(session, ft, ts, name, false);
}

void wui_tk_ft_defer_named_face(wui_tk_font_session *session, struct wui_tk_ft_session *ft,
                                wui_tk_ft_tls_slot *ts, const char *name) {
    load_named_face_ex(session, ft, ts, name, true);
}

void wui_tk_ft_release_all_faces(wui_tk_ft_tls_slot *ts) {
    if (!ts) {
        return;
    }
    for (int i = 0; i < ts->num_faces; i++) {
        release_face(ts, i);
    }
    memset(ts->ascii_gid_cache, 0, sizeof(ts->ascii_gid_cache));
    ts->num_faces = 0;
}

static void cfg_specs_clear_locked(struct wui_tk_ft_session *ft) {
    for (int i = 0; i < WUI_TK_MAX_FACES; i++) {
        free(ft->cfg_specs[i].path);
        for (int s = 0; s < WUI_TK_FONT_VARIANT_COUNT; s++) {
            free(ft->cfg_specs[i].styles[s].path);
        }
        ft->cfg_specs[i] = (struct wui_tk_ft_cfg_face_spec){0};
    }
}

void wui_tk_ft_face_cfg_specs_destroy(struct wui_tk_ft_session *ft) {
    if (!ft) {
        return;
    }
    wui_tk_font_mutex_lock(&ft->cfg_style_mu);
    atomic_store_explicit(&ft->configured_faces, 0, memory_order_release);
    cfg_specs_clear_locked(ft);
    wui_tk_font_mutex_unlock(&ft->cfg_style_mu);
}

void wui_tk_ft_face_snapshot_configured(struct wui_tk_ft_session *ft,
                                        const wui_tk_ft_tls_slot *ts) {
    if (!ft || !ts) {
        return;
    }
    wui_tk_font_mutex_lock(&ft->cfg_style_mu);
    atomic_store_explicit(&ft->configured_faces, 0, memory_order_release);
    cfg_specs_clear_locked(ft);
    int n = (ts->faces && ts->num_faces > 0) ? ts->num_faces : 0;
    if (n > WUI_TK_MAX_FACES) {
        n = WUI_TK_MAX_FACES;
    }
    int count = 0;
    for (int i = 0; i < n; i++) {
        char *copy = ts->faces[i].path ? strdup(ts->faces[i].path) : NULL;
        if (!copy) {
            break;
        }
        ft->cfg_specs[count++] = (struct wui_tk_ft_cfg_face_spec){
            .path = copy,
            .index = ts->faces[i].index,
            .is_emoji = ts->faces[i].is_emoji,
            .deferred = ts->faces[i].deferred
        };
    }
    atomic_store_explicit(&ft->configured_faces, count, memory_order_release);
    wui_tk_font_mutex_unlock(&ft->cfg_style_mu);
}

void wui_tk_ft_face_reload_configured(struct wui_tk_ft_session *ft, wui_tk_ft_tls_slot *ts) {
    if (!ft || !ts) {
        return;
    }
    struct cfg_face_copy {
        char *path;
        int index;
        bool is_emoji;
        bool deferred;
    } local[WUI_TK_MAX_FACES];
    int count = 0;

    wui_tk_font_mutex_lock(&ft->cfg_style_mu);
    int n = atomic_load_explicit(&ft->configured_faces, memory_order_relaxed);
    if (n > WUI_TK_MAX_FACES) {
        n = WUI_TK_MAX_FACES;
    }
    for (int i = 0; i < n; i++) {
        char *copy = ft->cfg_specs[i].path ? strdup(ft->cfg_specs[i].path) : NULL;
        if (!copy) {
            break;
        }
        local[count++] = (struct cfg_face_copy){
            .path = copy,
            .index = ft->cfg_specs[i].index,
            .is_emoji = ft->cfg_specs[i].is_emoji,
            .deferred = ft->cfg_specs[i].deferred
        };
    }
    wui_tk_font_mutex_unlock(&ft->cfg_style_mu);

    for (int i = 0; i < count; i++) {
        if (local[i].deferred) {
            defer_face(ft, ts, local[i].path, local[i].index, local[i].is_emoji);
        } else {
            wui_tk_ft_load_face(ft, ts, local[i].path, local[i].index, local[i].is_emoji);
        }
        free(local[i].path);
    }
}

wui_tk_cell_metrics wui_tk_ft_measure_cell(const wui_tk_font_session *session, FT_Face face,
                                           int px, bool monospace) {
    if (!face || !face->size) {
        return wui_tk_font_thread_metrics;
    }
    FT_Size_Metrics m = face->size->metrics;
    int advance = (int)(m.max_advance >> 6);
    int load_flags = wui_tk_font_ft_load_flags(session);
    if (monospace && !FT_Load_Char(face, 'M', load_flags)) {
        advance = wui_tk_ft_px_round(face->glyph->advance.x);
    }

    /* Bitmap faces have no design units. Their metrics come from the selected strike. */
    bool scalable = FT_IS_SCALABLE(face);
    int line = wui_tk_ft_px_round(scalable ? FT_MulFix(face->height, m.y_scale) : m.height);
    int ascent = wui_tk_ft_px_round(scalable ? FT_MulFix(face->ascender, m.y_scale) : m.ascender);
    int descent = wui_tk_ft_px_round(scalable ? FT_MulFix(face->descender, m.y_scale) : m.descender);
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

void wui_tk_ft_size_faces(wui_tk_ft_tls_slot *ts, int px) {
    if (!ts) {
        return;
    }
    for (int i = 0; i < ts->num_faces; i++) {
        if (ts->faces[i].applied_px == px) {
            continue;
        }
        ts->faces[i].applied_px = px;
        for (int s = 0; s < WUI_TK_FONT_VARIANT_COUNT; s++) {
            if (ts->faces[i].styles[s]) {
                wui_tk_ft_size_face(ts->faces[i].styles[s], px);
            }
        }
        release_face_hb(ts, i);
    }
}

void wui_tk_cell_face_activate(wui_tk_font_session *session, const wui_tk_cell_metrics *m) {
    if (m) {
        if (session) {
            wui_tk_ft_tls_slot *ts = wui_tk_ft_tls_find(session->id);
            if (ts) {
                wui_tk_ft_size_faces(ts, m->pixel_size);
            }
        }
        wui_tk_font_thread_metrics_set(m);
    }
}
