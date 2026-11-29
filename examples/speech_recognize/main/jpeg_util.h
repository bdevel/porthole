#pragma once

#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

// Decodes a JPEG into RGB565 in the byte order LVGL expects here
// (CONFIG_LV_COLOR_16_SWAP=y). out must be 16 byte aligned and hold
// out_cap bytes. Fails if the image does not fit.
esp_err_t jpeg_decode_rgb565(const uint8_t *jpg, size_t jpg_len, uint8_t *out, size_t out_cap, int *w, int *h);

// A PSRAM buffer suitable for jpeg_decode_rgb565().
uint8_t *jpeg_alloc_pixels(size_t bytes);

// Encodes RGB565 pixels (in the same byte order) as a JPEG, with black added
// on the right and bottom to make the size a multiple of 8. Returns a PSRAM
// buffer to free with heap_caps_free(), or NULL.
uint8_t *jpeg_encode_rgb565(const uint8_t *px, int w, int h, int quality, size_t *len);

// Decodes a JPEG of any size, shrinking it by 2, 4 or 8 so it fits within
// max_w x max_h (anything still larger is cropped to the centre). Uses the
// ESP32-S3 ROM decoder, which supports baseline JPEGs (not progressive).
esp_err_t jpeg_decode_fit(const uint8_t *jpg, size_t jpg_len, int max_w, int max_h,
                          uint8_t *out, size_t out_cap, int *w, int *h);
