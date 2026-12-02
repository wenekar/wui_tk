#ifdef NDEBUG
#  undef NDEBUG
#endif

#include "wui_tk/platform.h"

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
    size_t len = 0u;
    char *out = wui_tk_json_take(&j, &len);
    const char *expected =
        "[18446744073709551615,-9223372036854775808,1.2345678901234567,"
        "null,null,\"a\\u0000b\\n\",\"İstanbul 😊\"]";
    assert(out && len == strlen(out) && strcmp(out, expected) == 0);
    free(out);
}

static void escapes_and_helpers_test(void) {
    wui_tk_json_writer j = {0};
    wui_tk_json_obj_begin(&j);
    wui_tk_json_key(&j, "esc");
    wui_tk_json_str(&j, "\"\\\b\f\n\r\t\x1f");
    wui_tk_json_key(&j, "hex");
    wui_tk_json_hex(&j, 0x1a2bu);
    wui_tk_json_key(&j, "rect");
    wui_tk_json_rect(&j, wui_tk_rect2i_make(1, 2, 3, 4));
    wui_tk_json_key(&j, "vec");
    wui_tk_json_vec(&j, wui_tk_vec2i_make(-5, 6));
    wui_tk_json_key(&j, "insets");
    wui_tk_json_insets(&j, wui_tk_insets2i_make(1, 2, 3, 4));
    wui_tk_json_key(&j, "nil");
    wui_tk_json_str(&j, NULL);
    wui_tk_json_obj_end(&j);
    size_t len = 0u;
    char *out = wui_tk_json_take(&j, &len);
    const char *expected =
        "{\"esc\":\"\\\"\\\\\\b\\f\\n\\r\\t\\u001f\",\"hex\":\"0x1a2b\","
        "\"rect\":[1,2,3,4],\"vec\":[-5,6],\"insets\":{\"t\":1,\"r\":2,\"b\":3,\"l\":4},"
        "\"nil\":null}";
    assert(out && len == strlen(out) && strcmp(out, expected) == 0);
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
    wui_tk_json_append(&j, &source);
    wui_tk_json_arr_end(&j);
    char *out = wui_tk_json_take(&j, NULL);
    assert(out && strcmp(out, "[{\"value\":42},7,null]") == 0);
    free(out);
}

static void errors_test(void) {
    wui_tk_json_writer j = {0};
    size_t len = 123u;
    wui_tk_json_str(&j, "\xff");
    assert(!wui_tk_json_take(&j, &len) && len == 0u);
    /* Overlong UTF-8, UTF-16 surrogate, and above-Unicode sequences must fail. */
    wui_tk_json_str(&j, "\xc0\x80");
    assert(!wui_tk_json_take(&j, NULL));
    wui_tk_json_str(&j, "\xed\xa0\x80");
    assert(!wui_tk_json_take(&j, NULL));
    wui_tk_json_str(&j, "\xf4\x90\x80\x80");
    assert(!wui_tk_json_take(&j, NULL));
    wui_tk_json_obj_begin(&j);
    wui_tk_json_key(&j, "\xff");
    wui_tk_json_int(&j, 1);
    wui_tk_json_obj_end(&j);
    assert(!wui_tk_json_take(&j, NULL));
    wui_tk_json_obj_begin(&j);
    wui_tk_json_arr_end(&j);
    assert(!wui_tk_json_take(&j, NULL));
    wui_tk_json_obj_begin(&j);
    wui_tk_json_key(&j, "missing");
    wui_tk_json_obj_end(&j);
    assert(!wui_tk_json_take(&j, NULL));
    wui_tk_json_obj_begin(&j);
    wui_tk_json_int(&j, 1);
    wui_tk_json_obj_end(&j);
    assert(!wui_tk_json_take(&j, NULL));
    wui_tk_json_int(&j, 1);
    wui_tk_json_int(&j, 2);
    assert(!wui_tk_json_take(&j, NULL));
    wui_tk_json_int(&j, 3);
    char *out = wui_tk_json_take(&j, NULL);
    assert(out && strcmp(out, "3") == 0);
    free(out);
    wui_tk_json_writer source = {0};
    wui_tk_json_arr_begin(&source);
    wui_tk_json_append(&j, &source);
    assert(!wui_tk_json_take(&j, NULL));
    wui_tk_json_reset(&source);
}

int main(void) {
    values_test();
    escapes_and_helpers_test();
    append_test();
    errors_test();
    if (setlocale(LC_NUMERIC, "tr_TR.UTF-8") ||
        setlocale(LC_NUMERIC, "de_DE.UTF-8")) {
        values_test();
    }
    return 0;
}
