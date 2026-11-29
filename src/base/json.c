/* Incremental yyjson-backed JSON writer for wui_tk. */

#include "wui_tk/platform.h"

#ifdef WUI_TK_ENABLE_JSON
#  include <yyjson.h>
#endif

#include <inttypes.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef WUI_TK_ENABLE_JSON

static yyjson_mut_doc *doc_of(wui_tk_json_writer *j) {
    return (yyjson_mut_doc *)j->doc;
}

static yyjson_mut_val **stack_of(wui_tk_json_writer *j) {
    return (yyjson_mut_val **)j->stack;
}

static bool ready(wui_tk_json_writer *j) {
    if (!j || j->failed) {
        return false;
    }
    if (!j->doc) {
        j->doc = yyjson_mut_doc_new(NULL);
    }
    if (!j->doc) {
        j->failed = true;
    }
    return !j->failed;
}

static bool add_val(wui_tk_json_writer *j, yyjson_mut_val *value) {
    if (j->failed) {
        return false;
    }
    bool ok = value != NULL;
    if (ok && !j->depth) {
        ok = yyjson_mut_doc_get_root(doc_of(j)) == NULL;
        if (ok) {
            yyjson_mut_doc_set_root(doc_of(j), value);
        }
    } else if (ok) {
        yyjson_mut_val *parent = stack_of(j)[j->depth - 1];
        if (yyjson_mut_is_arr(parent)) {
            ok = yyjson_mut_arr_append(parent, value);
        } else {
            ok = j->key && yyjson_mut_obj_add(parent, (yyjson_mut_val *)j->key, value);
        }
    }
    j->key = NULL;
    j->failed = !ok;
    return ok;
}

static void open_container(wui_tk_json_writer *j, bool object) {
    if (!ready(j)) {
        return;
    }
    if (j->depth == INT_MAX ||
        !WUI_TK_GROW_I32(j->stack, j->depth_cap, j->depth + 1)) {
        j->failed = true;
        return;
    }
    yyjson_mut_val *value = object ? yyjson_mut_obj(doc_of(j)) : yyjson_mut_arr(doc_of(j));
    if (add_val(j, value)) {
        j->stack[j->depth++] = value;
    }
}

static void close_container(wui_tk_json_writer *j, bool object) {
    if (!j || j->failed) {
        return;
    }
    if (!j->depth || j->key ||
        yyjson_mut_is_obj(stack_of(j)[j->depth - 1]) != object) {
        j->failed = true;
        return;
    }
    j->depth--;
}

void wui_tk_json_obj_begin(wui_tk_json_writer *j) { open_container(j, true); }
void wui_tk_json_obj_end(wui_tk_json_writer *j) { close_container(j, true); }
void wui_tk_json_arr_begin(wui_tk_json_writer *j) { open_container(j, false); }
void wui_tk_json_arr_end(wui_tk_json_writer *j) { close_container(j, false); }

void wui_tk_json_key(wui_tk_json_writer *j, const char *key) {
    if (!ready(j)) {
        return;
    }
    if (!j->depth || j->key || !yyjson_mut_is_obj(stack_of(j)[j->depth - 1])) {
        j->failed = true;
        return;
    }
    j->key = yyjson_mut_strcpy(doc_of(j), key ? key : "");
    if (!j->key) {
        j->failed = true;
    }
}

void wui_tk_json_strn(wui_tk_json_writer *j, const char *s, size_t len) {
    if (ready(j)) {
        add_val(j, s ? yyjson_mut_strncpy(doc_of(j), s, len) : yyjson_mut_null(doc_of(j)));
    }
}

void wui_tk_json_str(wui_tk_json_writer *j, const char *s) {
    wui_tk_json_strn(j, s, s ? strlen(s) : 0u);
}

void wui_tk_json_int(wui_tk_json_writer *j, int64_t v) {
    if (ready(j)) {
        add_val(j, yyjson_mut_sint(doc_of(j), v));
    }
}

void wui_tk_json_uint(wui_tk_json_writer *j, uint64_t v) {
    if (ready(j)) {
        add_val(j, yyjson_mut_uint(doc_of(j), v));
    }
}

void wui_tk_json_hex(wui_tk_json_writer *j, uint64_t v) {
    char text[19];
    snprintf(text, sizeof(text), "0x%" PRIx64, v);
    wui_tk_json_str(j, text);
}

void wui_tk_json_double(wui_tk_json_writer *j, double v) {
    if (ready(j)) {
        add_val(j, isfinite(v) ? yyjson_mut_real(doc_of(j), v) : yyjson_mut_null(doc_of(j)));
    }
}

void wui_tk_json_bool(wui_tk_json_writer *j, bool v) {
    if (ready(j)) {
        add_val(j, yyjson_mut_bool(doc_of(j), v));
    }
}

void wui_tk_json_null(wui_tk_json_writer *j) {
    if (ready(j)) {
        add_val(j, yyjson_mut_null(doc_of(j)));
    }
}

void wui_tk_json_append(wui_tk_json_writer *j, wui_tk_json_writer *source) {
    if (!j || !source) {
        return;
    }
    if (j == source) {
        j->failed = true;
        return;
    }
    if (ready(j)) {
        yyjson_mut_val *root = source->doc ? yyjson_mut_doc_get_root(doc_of(source)) : NULL;
        if (source->failed || source->depth || source->key) {
            j->failed = true;
        } else {
            add_val(j, root ? yyjson_mut_val_mut_copy(doc_of(j), root) : yyjson_mut_null(doc_of(j)));
        }
    }
    wui_tk_json_reset(source);
}

char *wui_tk_json_take(wui_tk_json_writer *j, size_t *len) {
    if (len) {
        *len = 0;
    }
    if (!j) {
        return NULL;
    }
    char *out = NULL;
    if (!j->failed && j->doc && !j->depth && !j->key) {
        out = yyjson_mut_write(doc_of(j), 0, len);
    }
    wui_tk_json_reset(j);
    return out;
}

void wui_tk_json_reset(wui_tk_json_writer *j) {
    if (!j) {
        return;
    }
    yyjson_mut_doc_free(doc_of(j));
    free(j->stack);
    *j = (wui_tk_json_writer){0};
}

#else

void wui_tk_json_obj_begin(wui_tk_json_writer *j) { if (j) j->failed = true; }
void wui_tk_json_obj_end(wui_tk_json_writer *j) { if (j) j->failed = true; }
void wui_tk_json_arr_begin(wui_tk_json_writer *j) { if (j) j->failed = true; }
void wui_tk_json_arr_end(wui_tk_json_writer *j) { if (j) j->failed = true; }
void wui_tk_json_key(wui_tk_json_writer *j, const char *key) { (void)key; if (j) j->failed = true; }
void wui_tk_json_strn(wui_tk_json_writer *j, const char *s, size_t len) { (void)s; (void)len; if (j) j->failed = true; }
void wui_tk_json_str(wui_tk_json_writer *j, const char *s) { (void)s; if (j) j->failed = true; }
void wui_tk_json_int(wui_tk_json_writer *j, int64_t v) { (void)v; if (j) j->failed = true; }
void wui_tk_json_uint(wui_tk_json_writer *j, uint64_t v) { (void)v; if (j) j->failed = true; }
void wui_tk_json_hex(wui_tk_json_writer *j, uint64_t v) { (void)v; if (j) j->failed = true; }
void wui_tk_json_double(wui_tk_json_writer *j, double v) { (void)v; if (j) j->failed = true; }
void wui_tk_json_bool(wui_tk_json_writer *j, bool v) { (void)v; if (j) j->failed = true; }
void wui_tk_json_null(wui_tk_json_writer *j) { if (j) j->failed = true; }
void wui_tk_json_append(wui_tk_json_writer *j, wui_tk_json_writer *source) {
    if (j) j->failed = true;
    wui_tk_json_reset(source);
}
char *wui_tk_json_take(wui_tk_json_writer *j, size_t *len) {
    if (len) *len = 0;
    wui_tk_json_reset(j);
    return NULL;
}
void wui_tk_json_reset(wui_tk_json_writer *j) {
    if (!j) return;
    free(j->stack);
    *j = (wui_tk_json_writer){0};
}

#endif

void wui_tk_json_rect(wui_tk_json_writer *j, wui_tk_rect2i r) {
    wui_tk_json_arr_begin(j);
    wui_tk_json_int(j, r.x);
    wui_tk_json_int(j, r.y);
    wui_tk_json_int(j, r.width);
    wui_tk_json_int(j, r.height);
    wui_tk_json_arr_end(j);
}

void wui_tk_json_vec(wui_tk_json_writer *j, wui_tk_vec2i v) {
    wui_tk_json_arr_begin(j);
    wui_tk_json_int(j, v.x);
    wui_tk_json_int(j, v.y);
    wui_tk_json_arr_end(j);
}

void wui_tk_json_insets(wui_tk_json_writer *j, wui_tk_insets2i i) {
    wui_tk_json_obj_begin(j);
    wui_tk_json_key(j, "t"); wui_tk_json_int(j, i.top);
    wui_tk_json_key(j, "r"); wui_tk_json_int(j, i.right);
    wui_tk_json_key(j, "b"); wui_tk_json_int(j, i.bottom);
    wui_tk_json_key(j, "l"); wui_tk_json_int(j, i.left);
    wui_tk_json_obj_end(j);
}
