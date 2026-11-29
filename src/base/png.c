/* Internal uncompressed stored-deflate PNG writer adapted from wsap-framework. */

#include "base/png.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define WUI_TK_PNG_STORED_MAX 65535u

static uint32_t g_crc_table[256];

static void crc_init(void) {
    if (g_crc_table[1] != 0u) {
        return;
    }
    for (uint32_t n = 0; n < 256u; n++) {
        uint32_t c = n;
        for (int k = 0; k < 8; k++) {
            c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
        }
        g_crc_table[n] = c;
    }
}

static uint32_t crc_update(uint32_t crc, const uint8_t *p, size_t n) {
    for (size_t i = 0; i < n; i++) {
        crc = g_crc_table[(crc ^ p[i]) & 0xFFu] ^ (crc >> 8);
    }
    return crc;
}

static void put_be32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static bool write_chunk(FILE *f, const char type[4], const uint8_t *data, size_t len) {
    uint8_t head[8];
    put_be32(head, (uint32_t)len);
    memcpy(head + 4, type, 4);
    uint32_t crc = crc_update(0xFFFFFFFFu, head + 4, 4);
    if (len > 0 && data) {
        crc = crc_update(crc, data, len);
    }
    crc ^= 0xFFFFFFFFu;
    uint8_t tail[4];
    put_be32(tail, crc);
    return fwrite(head, 1, 8, f) == 8 &&
           (len == 0 || fwrite(data, 1, len, f) == len) &&
           fwrite(tail, 1, 4, f) == 4;
}

static bool png_write_raw(const char *path, int32_t width, int32_t height,
                          uint8_t color_type, const uint8_t *raw, size_t raw_len) {
    size_t blocks = raw_len / WUI_TK_PNG_STORED_MAX + 1u;
    if (raw_len > (size_t)0x7FFFFFFFu - 6u - blocks * 5u) {
        return false;
    }
    size_t z_len = 2u + raw_len + blocks * 5u + 4u;
    uint8_t *z = (uint8_t *)malloc(z_len);
    if (!z) {
        return false;
    }

    size_t o = 0;
    z[o++] = 0x78u;
    z[o++] = 0x01u;
    uint32_t a = 1u;
    uint32_t b = 0u;
    for (size_t off = 0; off < raw_len;) {
        size_t n = raw_len - off;
        if (n > WUI_TK_PNG_STORED_MAX) {
            n = WUI_TK_PNG_STORED_MAX;
        }
        z[o++] = (off + n >= raw_len) ? 1u : 0u;
        z[o++] = (uint8_t)n;
        z[o++] = (uint8_t)(n >> 8);
        z[o++] = (uint8_t)~n;
        z[o++] = (uint8_t)(~n >> 8);
        memcpy(z + o, raw + off, n);
        for (size_t i = 0; i < n; i++) {
            a = (a + raw[off + i]) % 65521u;
            b = (b + a) % 65521u;
        }
        o += n;
        off += n;
    }
    put_be32(z + o, (b << 16) | a);
    o += 4u;

    uint8_t ihdr[13];
    put_be32(ihdr, (uint32_t)width);
    put_be32(ihdr + 4, (uint32_t)height);
    ihdr[8] = 8u;
    ihdr[9] = color_type;
    ihdr[10] = 0u;
    ihdr[11] = 0u;
    ihdr[12] = 0u;

    static const uint8_t sig[8] = { 0x89u, 'P', 'N', 'G', '\r', '\n', 0x1Au, '\n' };
    FILE *f = fopen(path, "wb");
    bool ok = f != NULL &&
              fwrite(sig, 1, sizeof(sig), f) == sizeof(sig) &&
              write_chunk(f, "IHDR", ihdr, sizeof(ihdr)) &&
              write_chunk(f, "IDAT", z, o) &&
              write_chunk(f, "IEND", NULL, 0);
    if (f && fclose(f) != 0) {
        ok = false;
    }
    free(z);
    return ok;
}

bool wui_tk_png_write_xrgb(const char *path, const uint32_t *px,
                           wui_tk_vec2i size, int32_t stride_pixels) {
    int32_t width = size.x;
    int32_t height = size.y;
    if (!path || !px || width <= 0 || height <= 0 || stride_pixels < width ||
        width > (1 << 24) / 3 || height > (1 << 24)) {
        return false;
    }
    crc_init();

    size_t row = 1u + (size_t)width * 3u;
    size_t raw_len = row * (size_t)height;
    uint8_t *raw = (uint8_t *)malloc(raw_len);
    if (!raw) {
        return false;
    }

    for (int32_t y = 0; y < height; y++) {
        uint8_t *out = raw + (size_t)y * row;
        const uint32_t *in = px + (size_t)y * (size_t)stride_pixels;
        *out++ = 0u;
        for (int32_t x = 0; x < width; x++) {
            *out++ = (uint8_t)(in[x] >> 16);
            *out++ = (uint8_t)(in[x] >> 8);
            *out++ = (uint8_t)in[x];
        }
    }

    bool ok = png_write_raw(path, width, height, 2u, raw, raw_len);
    free(raw);
    return ok;
}

bool wui_tk_png_write_rgba8(const char *path, const uint8_t *rgba,
                            wui_tk_vec2i size, int32_t stride_bytes) {
    int32_t width = size.x;
    int32_t height = size.y;
    if (!path || !rgba || width <= 0 || height <= 0 ||
        width > (1 << 24) / 4 || height > (1 << 24) ||
        stride_bytes < width * 4) {
        return false;
    }
    crc_init();

    size_t row = 1u + (size_t)width * 4u;
    size_t raw_len = row * (size_t)height;
    uint8_t *raw = (uint8_t *)malloc(raw_len);
    if (!raw) {
        return false;
    }

    for (int32_t y = 0; y < height; y++) {
        uint8_t *out = raw + (size_t)y * row;
        const uint8_t *in = rgba + (size_t)y * (size_t)stride_bytes;
        *out++ = 0u;
        memcpy(out, in, (size_t)width * 4u);
    }

    bool ok = png_write_raw(path, width, height, 6u, raw, raw_len);
    free(raw);
    return ok;
}
