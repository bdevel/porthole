#include <stdbool.h>
#include <stdlib.h>
#include "esp_heap_caps.h"
#include "esp_jpeg_dec.h"
#include "esp_jpeg_enc.h"
#include "jpeg_util.h"

uint8_t *jpeg_alloc_pixels(size_t bytes)
{
    return heap_caps_aligned_alloc(16, bytes, MALLOC_CAP_SPIRAM);
}

esp_err_t jpeg_decode_rgb565(const uint8_t *jpg, size_t jpg_len, uint8_t *out, size_t out_cap, int *w, int *h)
{
    jpeg_dec_config_t cfg = { .output_type = JPEG_RAW_TYPE_RGB565_BE, .rotate = JPEG_ROTATE_0D };
    jpeg_dec_handle_t *dec = jpeg_dec_open(&cfg);
    if (dec == NULL) {
        return ESP_ERR_NO_MEM;
    }
    // The header struct is large, keep it off the stack.
    jpeg_dec_header_info_t *info = calloc(1, sizeof(*info));
    esp_err_t ret = ESP_FAIL;
    jpeg_dec_io_t io = { .inbuf = (uint8_t *)jpg, .inbuf_len = (int)jpg_len };

    if (info && jpeg_dec_parse_header(dec, &io, info) >= 0) {
        size_t need = (size_t)info->width * info->height * 2;
        if (need <= out_cap) {
            int used = io.inbuf_len - io.inbuf_remain;
            io.inbuf = (uint8_t *)jpg + used;
            io.inbuf_len = io.inbuf_remain;
            io.outbuf = out;
            if (jpeg_dec_process(dec, &io) >= 0) {
                *w = info->width;
                *h = info->height;
                ret = ESP_OK;
            }
        } else {
            ret = ESP_ERR_INVALID_SIZE;
        }
    }
    free(info);
    jpeg_dec_close(dec);
    return ret;
}

uint8_t *jpeg_encode_rgb565(const uint8_t *px, int w, int h, int quality, size_t *len)
{
    int pw = (w + 7) & ~7, ph = (h + 7) & ~7;
    size_t rgb_len = pw * ph * 3, cap = rgb_len / 2;
    uint8_t *rgb = heap_caps_aligned_calloc(16, 1, rgb_len, MALLOC_CAP_SPIRAM);
    uint8_t *jpg = heap_caps_malloc(cap, MALLOC_CAP_SPIRAM);
    // No colour subsampling: it would blur thin coloured lines.
    jpeg_enc_info_t cfg = { .width = pw, .height = ph, .src_type = JPEG_RAW_TYPE_RGB888,
                            .subsampling = JPEG_SUB_SAMPLE_YUV444, .quality = quality, .rotate = JPEG_ROTATE_0D };
    void *enc = rgb && jpg ? jpeg_enc_open(&cfg) : NULL;
    int size = 0;
    bool ok = false;
    if (enc) {
        for (int y = 0; y < h; y++) {
            uint8_t *d = rgb + y * pw * 3;
            for (int x = 0; x < w; x++, px += 2, d += 3) {
                unsigned c = px[0] << 8 | px[1];
                unsigned r = c >> 11, g = c >> 5 & 0x3F, b = c & 0x1F;
                d[0] = r << 3 | r >> 2;
                d[1] = g << 2 | g >> 4;
                d[2] = b << 3 | b >> 2;
            }
        }
        ok = jpeg_enc_process(enc, rgb, rgb_len, jpg, cap, &size) == JPEG_ERR_OK && size > 0;
        jpeg_enc_close(enc);
    }
    heap_caps_free(rgb);
    if (!ok) {
        heap_caps_free(jpg);
        return NULL;
    }
    *len = size;
    return jpg;
}

/* ---------- scaled decode with the ROM TJpgDec ---------- */

#include <string.h>
#include "esp32s3/rom/tjpgd.h"

typedef struct {
    const uint8_t *src;
    size_t len, pos;
    uint8_t *out;
    int out_w, out_h;   // size of the output picture
    int off_x, off_y;   // crop offset into the scaled image
} fit_ctx_t;

static UINT fit_in(JDEC *jd, BYTE *buf, UINT n)
{
    fit_ctx_t *c = jd->device;
    size_t left = c->len - c->pos;
    if (n > left) {
        n = left;
    }
    if (buf) {
        memcpy(buf, c->src + c->pos, n);
    }
    c->pos += n;
    return n;
}

static UINT fit_out(JDEC *jd, void *bitmap, JRECT *r)
{
    fit_ctx_t *c = jd->device;
    const uint8_t *rgb = bitmap;  // RGB888, one block
    for (int y = r->top; y <= r->bottom; y++) {
        int oy = y - c->off_y;
        for (int x = r->left; x <= r->right; x++, rgb += 3) {
            int ox = x - c->off_x;
            if (ox < 0 || oy < 0 || ox >= c->out_w || oy >= c->out_h) {
                continue;
            }
            uint16_t px = ((rgb[0] & 0xF8) << 8) | ((rgb[1] & 0xFC) << 3) | (rgb[2] >> 3);
            uint8_t *d = c->out + (oy * c->out_w + ox) * 2;
            d[0] = px >> 8;  // byte swapped, as LVGL expects with LV_COLOR_16_SWAP
            d[1] = px & 0xFF;
        }
    }
    return 1;
}

esp_err_t jpeg_decode_fit(const uint8_t *jpg, size_t jpg_len, int max_w, int max_h,
                          uint8_t *out, size_t out_cap, int *w, int *h)
{
    const size_t work_size = 3100;  // what TJpgDec needs for its tables
    void *work = malloc(work_size);
    if (work == NULL) {
        return ESP_ERR_NO_MEM;
    }
    fit_ctx_t c = { .src = jpg, .len = jpg_len, .out = out };
    JDEC jd;
    esp_err_t ret = ESP_FAIL;
    if (jd_prepare(&jd, fit_in, work, work_size, &c) == JDR_OK) {
        int scale = 0;
        while (scale < 3 && ((int)(jd.width >> scale) > max_w || (int)(jd.height >> scale) > max_h)) {
            scale++;
        }
        int sw = jd.width >> scale, sh = jd.height >> scale;
        c.out_w = sw < max_w ? sw : max_w;
        c.out_h = sh < max_h ? sh : max_h;
        c.off_x = (sw - c.out_w) / 2;
        c.off_y = (sh - c.out_h) / 2;
        if ((size_t)c.out_w * c.out_h * 2 > out_cap) {
            ret = ESP_ERR_INVALID_SIZE;
        } else {
            memset(out, 0, (size_t)c.out_w * c.out_h * 2);
            JRESULT jr = jd_decomp(&jd, fit_out, scale);
            if (jr == JDR_OK) {
                *w = c.out_w;
                *h = c.out_h;
                ret = ESP_OK;
            } else {
                ret = jr == JDR_FMT3 ? ESP_ERR_NOT_SUPPORTED : ESP_FAIL;
            }
        }
    }
    free(work);
    return ret;
}
