#ifdef NDEBUG
#  undef NDEBUG
#endif

#include "wui_tk/platform.h"

#include <yyjson.h>

#include <assert.h>
#include <locale.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

static void values_test(void) {
    wui_tk_json_writer j = {0};
    wui_tk_json_arr_begin(&j);
    wui_tk_json_uint(&j, UINT64_MAX);
    wui_tk_json_int(&j, INT64_MIN);
    wui_tk_json_double(&j, 1.2345678901234567);
    wui_tk_json_double(&j, INFINITY);
    wui_tk_json_double(&j, NAN);
    char text[] = {'a', 0, 'b', '\n'};
    wui_tk_json_strn(&j, text, sizeof(text));
    text[0] = 'z';
    wui_tk_json_str(&j, "İstanbul 😊");
    wui_tk_json_arr_end(&j);
    size_t len = 0;
    char *out = wui_tk_json_take(&j, &len);
    assert(out && len == strlen(out));
    yyjson_doc *doc = yyjson_read(out, len, 0);
    assert(doc);
    yyjson_val *root = yyjson_doc_get_root(doc);
    assert(yyjson_arr_size(root) == 7);
    assert(yyjson_get_uint(yyjson_arr_get(root, 0)) == UINT64_MAX);
    assert(yyjson_get_sint(yyjson_arr_get(root, 1)) == INT64_MIN);
    assert(yyjson_get_real(yyjson_arr_get(root, 2)) == 1.2345678901234567);
    assert(yyjson_is_null(yyjson_arr_get(root, 3)));
    assert(yyjson_is_null(yyjson_arr_get(root, 4)));
    assert(yyjson_get_len(yyjson_arr_get(root, 5)) == sizeof(text));
    assert(!memcmp(yyjson_get_str(yyjson_arr_get(root, 5)), "a\0b\n", sizeof(text)));
    assert(!strcmp(yyjson_get_str(yyjson_arr_get(root, 6)), "İstanbul 😊"));
    yyjson_doc_free(doc);
    free(out);
}

static void append_test(void) {
    wui_tk_json_writer j = {0}, source = {0};
    wui_tk_json_obj_begin(&source);
    wui_tk_json_key(&source, "value");
    wui_tk_json_int(&source, 42);
    wui_tk_json_obj_end(&source);
    wui_tk_json_arr_begin(&j);
    wui_tk_json_append(&j, &source);
    wui_tk_json_int(&source, 7);
    wui_tk_json_append(&j, &source);
    wui_tk_json_arr_end(&j);
    char *out = wui_tk_json_take(&j, NULL);
    assert(out && !strcmp(out, "[{\"value\":42},7]"));
    free(out);
}

static void errors_test(void) {
    wui_tk_json_writer j = {0};
    size_t len = 123;
    wui_tk_json_str(&j, "\xff");
    assert(!wui_tk_json_take(&j, &len) && len == 0);
    wui_tk_json_obj_begin(&j);
    wui_tk_json_arr_end(&j);
    assert(!wui_tk_json_take(&j, NULL));
    wui_tk_json_obj_begin(&j);
    wui_tk_json_key(&j, "missing");
    wui_tk_json_obj_end(&j);
    assert(!wui_tk_json_take(&j, NULL));
    wui_tk_json_int(&j, 1);
    wui_tk_json_int(&j, 2);
    assert(!wui_tk_json_take(&j, NULL));
    wui_tk_json_int(&j, 3);
    char *out = wui_tk_json_take(&j, NULL);
    assert(out && !strcmp(out, "3"));
    free(out);
    wui_tk_json_writer source = {0};
    wui_tk_json_arr_begin(&source);
    wui_tk_json_append(&j, &source);
    assert(!wui_tk_json_take(&j, NULL));
    wui_tk_json_reset(&source);
}

int main(void) {
    values_test();
    append_test();
    errors_test();
    if (setlocale(LC_NUMERIC, "tr_TR.UTF-8") ||
        setlocale(LC_NUMERIC, "de_DE.UTF-8")) {
        values_test();
    }
    return 0;
}
