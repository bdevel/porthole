// Camera: live preview from the Himax AI chip's camera, click to save a photo.
//
// Frames arrive as base64 JPEGs in the SSCMA client's event callback. That
// callback runs on a small stack, so it only hands the string over; this file's
// own task decodes it into one of two pixel buffers and swaps it on screen.

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/idf_additions.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "mbedtls/base64.h"
#include "sensecap-watcher.h"
#include "sscma_client_ops.h"
#include "app.h"
#include "apps.h"
#include "jpeg_util.h"

static const char *TAG = "camera";

#define SENSOR_ID       (1)
#define SENSOR_416      (1)                 // opt_id: 0=240, 1=416x416, 2=480, 3=640x480
#define FRAME_MAX       (416 * 416 * 2)
#define JPEG_MAX        (128 * 1024)

#define EV_FRAME        (1 << 0)
#define EV_STREAM       (1 << 1)

static TaskHandle_t task;
static sscma_client_handle_t client;
static SemaphoreHandle_t pending_lock;
static char *pending_b64;                   // newest frame not yet decoded
static volatile bool want_stream;
static volatile bool streaming;
static volatile bool capture_requested;
static bool camera_ok;

static uint8_t *jpg;
static size_t jpg_len;
static uint8_t *pixels[2];
static int front;                           // which pixels[] is on screen
static int next_photo = 1;

/* UI, LVGL locked and ui_alive only */
static bool ui_alive;
static lv_img_dsc_t dsc;
static lv_obj_t *img, *status, *hint, *flash;

/* ---------- SSCMA callbacks (SSCMA process task) ---------- */

static int event_count, frame_count;

static void on_event(sscma_client_handle_t c, const sscma_client_reply_t *reply, void *ctx)
{
    event_count++;
    if (!streaming) {
        return;
    }
    char *b64 = NULL;
    int len = 0;
    if (sscma_utils_fetch_image_from_reply(reply, &b64, &len) != ESP_OK || b64 == NULL) {
        ESP_LOGW(TAG, "Event %d has no image: %.*s", event_count, reply->len > 120 ? 120 : (int)reply->len, reply->data);
        return;
    }
    xSemaphoreTake(pending_lock, portMAX_DELAY);
    free(pending_b64);  // drop a frame we did not get to in time
    pending_b64 = b64;
    xSemaphoreGive(pending_lock);
    xTaskNotify(task, EV_FRAME, eSetBits);
}

static void on_log(sscma_client_handle_t c, const sscma_client_reply_t *reply, void *ctx)
{
    if (reply->len >= 100) {
        ESP_LOGD(TAG, "log: %.*s", 100, reply->data);
    }
}

/* ---------- UI helpers ---------- */

static void set_status(const char *text)
{
    lvgl_port_lock(0);
    if (ui_alive) {
        lv_label_set_text(status, text ? text : "");
        if (text) {
            lv_obj_clear_flag(status, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(status, LV_OBJ_FLAG_HIDDEN);
        }
    }
    lvgl_port_unlock();
}

static void flash_done(lv_timer_t *t)
{
    if (ui_alive) {
        lv_obj_add_flag(flash, LV_OBJ_FLAG_HIDDEN);
    }
}

static void show_saved(const char *name)
{
    lvgl_port_lock(0);
    if (ui_alive) {
        lv_obj_clear_flag(flash, LV_OBJ_FLAG_HIDDEN);
        lv_timer_t *t = lv_timer_create(flash_done, 120, NULL);
        lv_timer_set_repeat_count(t, 1);
        static char buf[40];
        snprintf(buf, sizeof(buf), "Saved %s", name);
        lv_label_set_text(hint, buf);
    }
    lvgl_port_unlock();
}

/* ---------- camera task ---------- */

static int scan_next_photo_number(void)
{
    int max = 0;
    DIR *d = opendir(PHOTOS_DIR);
    if (d) {
        struct dirent *e;
        while ((e = readdir(d)) != NULL) {
            int n;
            if (sscanf(e->d_name, "IMG%5d.JPG", &n) == 1 && n > max) {
                max = n;
            }
        }
        closedir(d);
    }
    return max + 1;
}

static void save_photo(void)
{
    if (!sdcard_ok) {
        set_status("No SD card");
        return;
    }
    char name[16], path[48];
    snprintf(name, sizeof(name), "IMG%05d.JPG", next_photo);  // 8.3 name, long names are off
    snprintf(path, sizeof(path), PHOTOS_DIR "/%s", name);
    FILE *f = fopen(path, "wb");
    if (f == NULL) {
        ESP_LOGE(TAG, "Could not create %s", path);
        set_status("Could not save");
        return;
    }
    size_t n = fwrite(jpg, 1, jpg_len, f);
    fclose(f);
    if (n != jpg_len) {
        ESP_LOGE(TAG, "Short write to %s", path);
        set_status("Could not save");
        return;
    }
    ESP_LOGI(TAG, "Saved %s (%u bytes)", path, (unsigned)jpg_len);
    next_photo++;
    show_saved(name);
}

static void handle_frame(void)
{
    xSemaphoreTake(pending_lock, portMAX_DELAY);
    char *b64 = pending_b64;
    pending_b64 = NULL;
    xSemaphoreGive(pending_lock);
    if (b64 == NULL) {
        return;
    }

    size_t out = 0;
    int r = mbedtls_base64_decode(jpg, JPEG_MAX, &out, (const unsigned char *)b64, strlen(b64));
    free(b64);
    if (r != 0) {
        ESP_LOGW(TAG, "Frame did not base64 decode (%d)", r);
        return;
    }
    jpg_len = out;
    frame_count++;

    int back = front ^ 1;
    int w = 0, h = 0;
    if (jpeg_decode_rgb565(jpg, jpg_len, pixels[back], FRAME_MAX, &w, &h) != ESP_OK) {
        ESP_LOGW(TAG, "Frame did not decode (%u byte JPEG)", (unsigned)jpg_len);
        return;
    }
    if (frame_count == 1 || frame_count % 50 == 0) {
        ESP_LOGI(TAG, "Frame %d: %dx%d, %u byte JPEG", frame_count, w, h, (unsigned)jpg_len);
    }

    lvgl_port_lock(0);
    if (ui_alive) {
        front = back;
        dsc.header.w = w;
        dsc.header.h = h;
        dsc.data_size = w * h * 2;
        dsc.data = pixels[front];
        lv_img_cache_invalidate_src(&dsc);
        lv_img_set_src(img, &dsc);
        lv_obj_add_flag(status, LV_OBJ_FLAG_HIDDEN);
    }
    lvgl_port_unlock();

    if (capture_requested) {
        capture_requested = false;
        save_photo();
    }
}

static void update_stream(void)
{
    if (!camera_ok || want_stream == streaming) {
        return;
    }
    if (want_stream) {
        ESP_LOGI(TAG, "Starting preview");
        esp_err_t err = sscma_client_set_sensor(client, SENSOR_ID, SENSOR_416, true);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "Could not set the camera sensor: %s", esp_err_to_name(err));
            set_status("Camera not responding");
            return;
        }
        vTaskDelay(pdMS_TO_TICKS(50));
        streaming = true;
        // Stream with invoke, as Seeed's monitor example does. It also runs the
        // Himax's detection model, which costs nothing on this side.
        err = sscma_client_invoke(client, -1, false, true);
        ESP_LOGI(TAG, "Preview started: %s", esp_err_to_name(err));
        if (err != ESP_OK) {
            streaming = false;
            set_status("Camera not responding");
        }
    } else {
        ESP_LOGI(TAG, "Stopping preview");
        streaming = false;
        sscma_client_break(client);
        xSemaphoreTake(pending_lock, portMAX_DELAY);
        free(pending_b64);
        pending_b64 = NULL;
        xSemaphoreGive(pending_lock);
    }
}

static void camera_task(void *arg)
{
    client = bsp_sscma_client_init();
    if (client) {
        const sscma_client_callback_t cb = { .on_event = on_event, .on_log = on_log };
        sscma_client_register_callback(client, &cb, NULL);
        // No break here: on this Himax firmware it floods the link with
        // replies and the next command times out.
        camera_ok = sscma_client_init(client) == ESP_OK && sscma_client_set_model(client, 1) == ESP_OK;
    }
    ESP_LOGI(TAG, "%s", camera_ok ? "Camera ready" : "Camera did not start");

    while (1) {
        uint32_t ev = 0;
        xTaskNotifyWait(0, UINT32_MAX, &ev, pdMS_TO_TICKS(500));
        static int quiet_ticks;
        if (streaming && frame_count == 0 && ++quiet_ticks % 6 == 0) {
            ESP_LOGW(TAG, "Streaming but no frames yet (%d events seen)", event_count);
        }
        if (!camera_ok) {
            if (want_stream) {
                set_status("Camera did not start");
            }
            continue;
        }
        update_stream();
        if ((ev & EV_FRAME) && streaming) {
            handle_frame();
        }
    }
}

void camera_init(void)
{
    pending_lock = xSemaphoreCreateMutex();
    jpg = heap_caps_malloc(JPEG_MAX, MALLOC_CAP_SPIRAM);
    pixels[0] = jpeg_alloc_pixels(FRAME_MAX);
    pixels[1] = jpeg_alloc_pixels(FRAME_MAX);
    assert(pending_lock && jpg && pixels[0] && pixels[1]);
    BaseType_t ok = xTaskCreateWithCaps(camera_task, "camera", 6 * 1024, NULL, 4, &task, MALLOC_CAP_SPIRAM);
    assert(ok == pdPASS);
}

/* ---------- app ---------- */

static void enter(lv_obj_t *scr)
{
    dsc = (lv_img_dsc_t){ .header.cf = LV_IMG_CF_TRUE_COLOR };
    img = lv_img_create(scr);
    lv_obj_center(img);

    status = lv_label_create(scr);
    lv_obj_set_style_text_font(status, FONT_TITLE, 0);
    lv_label_set_text(status, "Starting camera");
    lv_obj_center(status);

    hint = lv_label_create(scr);
    lv_label_set_text(hint, sdcard_ok ? "Click to take a photo" : "No SD card, photos won't save");
    lv_obj_set_style_bg_color(hint, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(hint, LV_OPA_60, 0);
    lv_obj_set_style_pad_hor(hint, 12, 0);
    lv_obj_set_style_pad_ver(hint, 6, 0);
    lv_obj_set_style_radius(hint, 12, 0);
    lv_obj_align(hint, LV_ALIGN_BOTTOM_MID, 0, -45);

    flash = lv_obj_create(scr);
    lv_obj_remove_style_all(flash);
    lv_obj_set_size(flash, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(flash, lv_color_white(), 0);
    lv_obj_set_style_bg_opa(flash, LV_OPA_COVER, 0);
    lv_obj_add_flag(flash, LV_OBJ_FLAG_HIDDEN);

    next_photo = scan_next_photo_number();
    ui_alive = true;
    want_stream = true;
    xTaskNotify(task, EV_STREAM, eSetBits);
}

static void leave(void)
{
    ui_alive = false;
    want_stream = false;
    xTaskNotify(task, EV_STREAM, eSetBits);
}

static void on_input(input_event_t ev)
{
    if (ev == INPUT_CLICK && streaming) {
        capture_requested = true;
    }
}

const app_t app_camera = {
    .name = "Camera",
    .icon = ICON_CAMERA,
    .color = 0x1E88E5,
    .enter = enter,
    .leave = leave,
    .on_input = on_input,
};
