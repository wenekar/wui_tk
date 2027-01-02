/* A font file can back scene and cell faces in several sessions and threads. */

#define _GNU_SOURCE
#include "font/internal/mapping.h"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <unistd.h>
#ifdef __linux__
#  include <sys/resource.h>
#  include <sys/sendfile.h>
#endif

struct file_version {
    dev_t dev;
    ino_t ino;
    size_t len;
    struct timespec modified;
    struct timespec changed;
};

struct wui_tk_font_mapping {
    struct wui_tk_font_mapping *next;
    struct file_version version;
    void *bytes;
    size_t refs;
    wui_tk_font_blob_kind kind;
    wui_tk_status status;
    bool loading;
};

static pthread_mutex_t mappings_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t mappings_ready = PTHREAD_COND_INITIALIZER;
static struct wui_tk_font_mapping *mappings;

static struct file_version file_version(const struct stat *st) {
    return (struct file_version){
        .dev = st->st_dev,
        .ino = st->st_ino,
        .len = (size_t)st->st_size,
#ifdef __APPLE__
        .modified = st->st_mtimespec,
        .changed = st->st_ctimespec,
#else
        .modified = st->st_mtim,
        .changed = st->st_ctim,
#endif
    };
}

static bool same_version(const struct file_version *a, const struct file_version *b) {
    return a->dev == b->dev && a->ino == b->ino && a->len == b->len &&
           a->modified.tv_sec == b->modified.tv_sec && a->modified.tv_nsec == b->modified.tv_nsec &&
           a->changed.tv_sec == b->changed.tv_sec && a->changed.tv_nsec == b->changed.tv_nsec;
}

bool wui_tk_font_mapping_matches(const wui_tk_font_blob *blob, const struct stat *st) {
    if (!blob->mapping || !S_ISREG(st->st_mode) || st->st_size <= 0 ||
        (uintmax_t)st->st_size != blob->len) {
        return false;
    }
    struct file_version current = file_version(st);
    return same_version(&blob->mapping->version, &current);
}

static void discard_mapping(struct wui_tk_font_mapping *m) {
    if (m->kind == WUI_TK_FONT_BLOB_MMAP) {
        munmap(m->bytes, m->version.len);
    } else {
        free(m->bytes);
    }
    free(m);
}

#if defined(__linux__) && defined(O_TMPFILE)
/* An unnamed file lets the kernel reclaim cold pages of large font collections
 * without requiring swap or keeping a visible cache file. */
static int open_backing_file(void) {
    const char *cache = getenv("XDG_CACHE_HOME");
    int flags = O_TMPFILE | O_RDWR | O_EXCL | O_CLOEXEC;
    if (cache && cache[0] == '/') {
        return open(cache, flags, 0600);
    }
    const char *home = getenv("HOME");
    if (!home || home[0] != '/') {
        return -1;
    }
    int dir = open(home, O_PATH | O_DIRECTORY | O_CLOEXEC);
    if (dir < 0) {
        return -1;
    }
    int fd = openat(dir, ".cache", flags, 0600);
    close(dir);
    return fd;
}

static void *map_backing_file(int source, size_t len) {
    /* A write beyond RLIMIT_FSIZE can terminate the application with SIGXFSZ. */
    struct rlimit limit;
    if (getrlimit(RLIMIT_FSIZE, &limit) != 0 || limit.rlim_cur < len) {
        return MAP_FAILED;
    }
    int fd = open_backing_file();
    if (fd < 0) {
        return MAP_FAILED;
    }
    off_t offset = 0;
    while ((size_t)offset < len) {
        ssize_t n = sendfile(fd, source, &offset, len - (size_t)offset);
        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n <= 0) {
            close(fd);
            return MAP_FAILED;
        }
    }
    void *bytes = mmap(NULL, len, PROT_READ, MAP_PRIVATE, fd, 0);
    close(fd);
    return bytes;
}
#endif

static wui_tk_status load_mapping(int fd, struct wui_tk_font_mapping *m) {
    const size_t len = m->version.len;
#ifdef __linux__
    /* MAP_PRIVATE still faults with SIGBUS if the original inode shrinks. */
#  ifdef O_TMPFILE
    if (len >= 2u * 1024u * 1024u) {
        void *file = map_backing_file(fd, len);
        if (file != MAP_FAILED) {
            m->bytes = file;
            m->kind = WUI_TK_FONT_BLOB_MMAP;
            return WUI_TK_OK;
        }
    }
#  endif
    void *bytes = mmap(NULL, len, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
#else
    void *bytes = mmap(NULL, len, PROT_READ, MAP_PRIVATE, fd, 0);
#endif
    if (bytes != MAP_FAILED) {
        m->bytes = bytes;
        m->kind = WUI_TK_FONT_BLOB_MMAP;
#ifndef __linux__
        return WUI_TK_OK;
#endif
    } else {
        m->bytes = malloc(len);
        if (!m->bytes) {
            return WUI_TK_ERR_OUT_OF_MEMORY;
        }
        m->kind = WUI_TK_FONT_BLOB_HEAP;
    }

    size_t done = 0;
    while (done < len) {
        ssize_t n = read(fd, (uint8_t *)m->bytes + done, len - done);
        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n <= 0) {
            return WUI_TK_ERR_IO;
        }
        done += (size_t)n;
    }
    if (m->kind == WUI_TK_FONT_BLOB_MMAP && mprotect(m->bytes, len, PROT_READ) != 0) {
        return WUI_TK_ERR_IO;
    }
    return WUI_TK_OK;
}

static wui_tk_status read_version(int fd, struct wui_tk_font_mapping *m) {
    wui_tk_status status = load_mapping(fd, m);
    if (status != WUI_TK_OK) {
        return status;
    }
    struct stat after;
    if (fstat(fd, &after) != 0 || after.st_size <= 0 || (uintmax_t)after.st_size != m->version.len) {
        return WUI_TK_ERR_IO;
    }
    struct file_version end = file_version(&after);
    return same_version(&m->version, &end) ? WUI_TK_OK : WUI_TK_ERR_IO;
}

wui_tk_status wui_tk_font_mapping_acquire(int fd, const struct stat *st, wui_tk_font_blob *blob) {
    struct file_version version = file_version(st);
    pthread_mutex_lock(&mappings_lock);
    struct wui_tk_font_mapping *m = mappings;
    while (m && !same_version(&m->version, &version)) {
        m = m->next;
    }
    if (m) {
        m->refs++;
        while (m->loading) {
            pthread_cond_wait(&mappings_ready, &mappings_lock);
        }
    } else {
        m = calloc(1u, sizeof(*m));
        if (!m) {
            pthread_mutex_unlock(&mappings_lock);
            return WUI_TK_ERR_OUT_OF_MEMORY;
        }
        /* Reserve this version before dropping the lock so that workers share
         * a single read. Other files can load while the read is in progress. */
        m->version = version;
        m->next = mappings;
        m->refs = 1u;
        m->loading = true;
        mappings = m;
        pthread_mutex_unlock(&mappings_lock);
        wui_tk_status result = read_version(fd, m);
        pthread_mutex_lock(&mappings_lock);
        m->status = result;
        m->loading = false;
        if (m->refs > 1u) {
            pthread_cond_broadcast(&mappings_ready);
        }
    }
    wui_tk_status status = m->status;
    pthread_mutex_unlock(&mappings_lock);
    if (status != WUI_TK_OK) {
        wui_tk_font_mapping_release(m);
        return status;
    }
    blob->mapping = m;
    blob->kind = m->kind;
    blob->bytes = m->bytes;
    blob->len = m->version.len;
    return WUI_TK_OK;
}

void wui_tk_font_mapping_release(struct wui_tk_font_mapping *mapping) {
    pthread_mutex_lock(&mappings_lock);
    if (--mapping->refs) {
        pthread_mutex_unlock(&mappings_lock);
        return;
    }
    struct wui_tk_font_mapping **p = &mappings;
    while (*p != mapping) {
        p = &(*p)->next;
    }
    *p = mapping->next;
    pthread_mutex_unlock(&mappings_lock);
    discard_mapping(mapping);
}
