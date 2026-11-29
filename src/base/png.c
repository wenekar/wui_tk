/* Minimal uncompressed stored-deflate PNG encoder and file writer. */

#include "wui_tk/png.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define WUI_TK_PNG_STORED_MAX 65535u

static const uint32_t g_png_crc_table[256] = {
    0x00000000u, 0x77073096u, 0xEE0E612Cu, 0x990951BAu, 0x076DC419u, 0x706AF48Fu, 0xE963A535u, 0x9E6495A3u,
    0x0EDB8832u, 0x79DCB8A4u, 0xE0D5E91Eu, 0x97D2D988u, 0x09B64C2Bu, 0x7EB17CBDu, 0xE7B82D07u, 0x90BF1D91u,
    0x1DB71064u, 0x6AB020F2u, 0xF3B97148u, 0x84BE41DEu, 0x1ADAD47Du, 0x6DDDE4EBu, 0xF4D4B551u, 0x83D385C7u,
    0x136C9856u, 0x646BA8C0u, 0xFD62F97Au, 0x8A65C9ECu, 0x14015C4Fu, 0x63066CD9u, 0xFA0F3D63u, 0x8D080DF5u,
    0x3B6E20C8u, 0x4C69105Eu, 0xD56041E4u, 0xA2677172u, 0x3C03E4D1u, 0x4B04D447u, 0xD20D85FDu, 0xA50AB56Bu,
    0x35B5A8FAu, 0x42B2986Cu, 0xDBBBC9D6u, 0xACBCF940u, 0x32D86CE3u, 0x45DF5C75u, 0xDCD60DCFu, 0xABD13D59u,
    0x26D930ACu, 0x51DE003Au, 0xC8D75180u, 0xBFD06116u, 0x21B4F4B5u, 0x56B3C423u, 0xCFBA9599u, 0xB8BDA50Fu,
    0x2802B89Eu, 0x5F058808u, 0xC60CD9B2u, 0xB10BE924u, 0x2F6F7C87u, 0x58684C11u, 0xC1611DABu, 0xB6662D3Du,
    0x76DC4190u, 0x01DB7106u, 0x98D220BCu, 0xEFD5102Au, 0x71B18589u, 0x06B6B51Fu, 0x9FBFE4A5u, 0xE8B8D433u,
    0x7807C9A2u, 0x0F00F934u, 0x9609A88Eu, 0xE10E9818u, 0x7F6A0DBBu, 0x086D3D2Du, 0x91646C97u, 0xE6635C01u,
    0x6B6B51F4u, 0x1C6C6162u, 0x856530D8u, 0xF262004Eu, 0x6C0695EDu, 0x1B01A57Bu, 0x8208F4C1u, 0xF50FC457u,
    0x65B0D9C6u, 0x12B7E950u, 0x8BBEB8EAu, 0xFCB9887Cu, 0x62DD1DDFu, 0x15DA2D49u, 0x8CD37CF3u, 0xFBD44C65u,
    0x4DB26158u, 0x3AB551CEu, 0xA3BC0074u, 0xD4BB30E2u, 0x4ADFA541u, 0x3DD895D7u, 0xA4D1C46Du, 0xD3D6F4FBu,
    0x4369E96Au, 0x346ED9FCu, 0xAD678846u, 0xDA60B8D0u, 0x44042D73u, 0x33031DE5u, 0xAA0A4C5Fu, 0xDD0D7CC9u,
    0x5005713Cu, 0x270241AAu, 0xBE0B1010u, 0xC90C2086u, 0x5768B525u, 0x206F85B3u, 0xB966D409u, 0xCE61E49Fu,
    0x5EDEF90Eu, 0x29D9C998u, 0xB0D09822u, 0xC7D7A8B4u, 0x59B33D17u, 0x2EB40D81u, 0xB7BD5C3Bu, 0xC0BA6CADu,
    0xEDB88320u, 0x9ABFB3B6u, 0x03B6E20Cu, 0x74B1D29Au, 0xEAD54739u, 0x9DD277AFu, 0x04DB2615u, 0x73DC1683u,
    0xE3630B12u, 0x94643B84u, 0x0D6D6A3Eu, 0x7A6A5AA8u, 0xE40ECF0Bu, 0x9309FF9Du, 0x0A00AE27u, 0x7D079EB1u,
    0xF00F9344u, 0x8708A3D2u, 0x1E01F268u, 0x6906C2FEu, 0xF762575Du, 0x806567CBu, 0x196C3671u, 0x6E6B06E7u,
    0xFED41B76u, 0x89D32BE0u, 0x10DA7A5Au, 0x67DD4ACCu, 0xF9B9DF6Fu, 0x8EBEEFF9u, 0x17B7BE43u, 0x60B08ED5u,
    0xD6D6A3E8u, 0xA1D1937Eu, 0x38D8C2C4u, 0x4FDFF252u, 0xD1BB67F1u, 0xA6BC5767u, 0x3FB506DDu, 0x48B2364Bu,
    0xD80D2BDAu, 0xAF0A1B4Cu, 0x36034AF6u, 0x41047A60u, 0xDF60EFC3u, 0xA867DF55u, 0x316E8EEFu, 0x4669BE79u,
    0xCB61B38Cu, 0xBC66831Au, 0x256FD2A0u, 0x5268E236u, 0xCC0C7795u, 0xBB0B4703u, 0x220216B9u, 0x5505262Fu,
    0xC5BA3BBEu, 0xB2BD0B28u, 0x2BB45A92u, 0x5CB36A04u, 0xC2D7FFA7u, 0xB5D0CF31u, 0x2CD99E8Bu, 0x5BDEAE1Du,
    0x9B64C2B0u, 0xEC63F226u, 0x756AA39Cu, 0x026D930Au, 0x9C0906A9u, 0xEB0E363Fu, 0x72076785u, 0x05005713u,
    0x95BF4A82u, 0xE2B87A14u, 0x7BB12BAEu, 0x0CB61B38u, 0x92D28E9Bu, 0xE5D5BE0Du, 0x7CDCEFB7u, 0x0BDBDF21u,
    0x86D3D2D4u, 0xF1D4E242u, 0x68DDB3F8u, 0x1FDA836Eu, 0x81BE16CDu, 0xF6B9265Bu, 0x6FB077E1u, 0x18B74777u,
    0x88085AE6u, 0xFF0F6A70u, 0x66063BCAu, 0x11010B5Cu, 0x8F659EFFu, 0xF862AE69u, 0x616BFFD3u, 0x166CCF45u,
    0xA00AE278u, 0xD70DD2EEu, 0x4E048354u, 0x3903B3C2u, 0xA7672661u, 0xD06016F7u, 0x4969474Du, 0x3E6E77DBu,
    0xAED16A4Au, 0xD9D65ADCu, 0x40DF0B66u, 0x37D83BF0u, 0xA9BCAE53u, 0xDEBB9EC5u, 0x47B2CF7Fu, 0x30B5FFE9u,
    0xBDBDF21Cu, 0xCABAC28Au, 0x53B39330u, 0x24B4A3A6u, 0xBAD03605u, 0xCDD70693u, 0x54DE5729u, 0x23D967BFu,
    0xB3667A2Eu, 0xC4614AB8u, 0x5D681B02u, 0x2A6F2B94u, 0xB40BBE37u, 0xC30C8EA1u, 0x5A05DF1Bu, 0x2D02EF8Du,
};

static uint32_t png_crc_update(uint32_t crc, const uint8_t *p, size_t n) {
    for (size_t i = 0; i < n; i++) {
        crc = g_png_crc_table[(crc ^ p[i]) & 0xFFu] ^ (crc >> 8);
    }
    return crc;
}

static void png_put_be32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static bool png_emit_chunk(wui_tk_png_write_fn write_fn, void *userdata,
                           const char type[4], const uint8_t *data, size_t len) {
    uint8_t head[8];
    png_put_be32(head, (uint32_t)len);
    memcpy(head + 4, type, 4);
    uint32_t crc = png_crc_update(0xFFFFFFFFu, head + 4, 4);
    if (len > 0 && data) {
        crc = png_crc_update(crc, data, len);
    }
    crc ^= 0xFFFFFFFFu;
    uint8_t tail[4];
    png_put_be32(tail, crc);
    if (!write_fn(userdata, head, 8u)) {
        return false;
    }
    if (len > 0u && !write_fn(userdata, data, len)) {
        return false;
    }
    return write_fn(userdata, tail, 4u);
}

static bool png_encode_raw(wui_tk_png_write_fn write_fn, void *userdata,
                           int32_t width, int32_t height, uint8_t color_type,
                           const uint8_t *raw, size_t raw_len) {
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
    png_put_be32(z + o, (b << 16) | a);
    o += 4u;

    uint8_t ihdr[13];
    png_put_be32(ihdr, (uint32_t)width);
    png_put_be32(ihdr + 4, (uint32_t)height);
    ihdr[8] = 8u;
    ihdr[9] = color_type;
    ihdr[10] = 0u;
    ihdr[11] = 0u;
    ihdr[12] = 0u;

    static const uint8_t sig[8] = { 0x89u, 'P', 'N', 'G', '\r', '\n', 0x1Au, '\n' };
    bool ok = write_fn(userdata, sig, sizeof(sig)) &&
              png_emit_chunk(write_fn, userdata, "IHDR", ihdr, sizeof(ihdr)) &&
              png_emit_chunk(write_fn, userdata, "IDAT", z, o) &&
              png_emit_chunk(write_fn, userdata, "IEND", NULL, 0u);
    free(z);
    return ok;
}

static bool png_file_write_cb(void *userdata, const void *bytes, size_t size) {
    FILE *f = (FILE *)userdata;
    return f != NULL && (size == 0u || fwrite(bytes, 1u, size, f) == size);
}

typedef struct wui_tk_png_mem_sink {
    uint8_t *data;
    size_t len;
    size_t cap;
} wui_tk_png_mem_sink;

static bool png_mem_write_cb(void *userdata, const void *bytes, size_t size) {
    wui_tk_png_mem_sink *sink = (wui_tk_png_mem_sink *)userdata;
    if (size == 0u) {
        return true;
    }
    if (size > SIZE_MAX - sink->len) {
        return false;
    }
    size_t needed = sink->len + size;
    if (needed > sink->cap) {
        size_t next_cap = sink->cap > 0u ? sink->cap : 4096u;
        while (next_cap < needed) {
            if (next_cap > SIZE_MAX / 2u) {
                next_cap = needed;
                break;
            }
            next_cap *= 2u;
        }
        uint8_t *grown = (uint8_t *)realloc(sink->data, next_cap);
        if (!grown) {
            return false;
        }
        sink->data = grown;
        sink->cap = next_cap;
    }
    memcpy(sink->data + sink->len, bytes, size);
    sink->len = needed;
    return true;
}

bool wui_tk_png_write_xrgb(const char *path, const uint32_t *px,
                           wui_tk_vec2i size, int32_t stride_pixels) {
    int32_t width = size.x;
    int32_t height = size.y;
    if (!path || !px || width <= 0 || height <= 0 || stride_pixels < width ||
        width > (1 << 24) / 3 || height > (1 << 24)) {
        return false;
    }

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

    FILE *f = fopen(path, "wb");
    bool ok = f != NULL && png_encode_raw(png_file_write_cb, f, width, height, 2u, raw, raw_len);
    if (f && fclose(f) != 0) {
        ok = false;
    }
    free(raw);
    return ok;
}

bool wui_tk_png_encode_rgba8(const uint8_t *rgba, wui_tk_vec2i size,
                             int32_t stride_bytes,
                             wui_tk_png_write_fn write_fn, void *userdata) {
    int32_t width = size.x;
    int32_t height = size.y;
    if (!rgba || !write_fn || width <= 0 || height <= 0 ||
        width > (1 << 24) / 4 || height > (1 << 24) ||
        stride_bytes < width * 4) {
        return false;
    }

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

    bool ok = png_encode_raw(write_fn, userdata, width, height, 6u, raw, raw_len);
    free(raw);
    return ok;
}

bool wui_tk_png_write_rgba8(const char *path, const uint8_t *rgba,
                            wui_tk_vec2i size, int32_t stride_bytes) {
    if (!path) {
        return false;
    }
    FILE *f = fopen(path, "wb");
    if (!f) {
        return false;
    }
    bool ok = wui_tk_png_encode_rgba8(rgba, size, stride_bytes, png_file_write_cb, f);
    if (fclose(f) != 0) {
        ok = false;
    }
    return ok;
}

bool wui_tk_png_encode_rgba8_alloc(const uint8_t *rgba, wui_tk_vec2i size,
                                   int32_t stride_bytes,
                                   uint8_t **out_bytes, size_t *out_size) {
    if (!out_bytes || !out_size) {
        return false;
    }
    *out_bytes = NULL;
    *out_size = 0u;
    wui_tk_png_mem_sink sink = {0};
    if (!wui_tk_png_encode_rgba8(rgba, size, stride_bytes, png_mem_write_cb, &sink)) {
        free(sink.data);
        return false;
    }
    *out_bytes = sink.data;
    *out_size = sink.len;
    return true;
}
