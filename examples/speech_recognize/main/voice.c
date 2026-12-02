#include <stdlib.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/idf_additions.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "cJSON.h"
#include "sensecap-watcher.h"
#include "app.h"
#include "apps.h"
#include "radio.h"
#include "audio_fx.h"
#include "messages.h"
#include "net.h"
#include "settings.h"
#include "voice.h"

static const char *TAG = "voice";

#define RATE           (16000)
#define BYTES_PER_SEC  (RATE * 2)
#define MAX_SEC        (30)
#define CHUNK          (1024)
#define SHOW_AFTER_MS  (250)   // a press shorter than this is a click
#define MIN_MS         (400)
#define REPLY_MAX      (4096)
#define SILENT_PEAK    (300)   // quieter than this and nobody was talking

static TaskHandle_t task;
static const voice_user_t *volatile wanted;  // who the next recording is for
static uint8_t *pcm;
static volatile int level;

/* ---------- overlay ---------- */

static lv_obj_t *layer, *icon, *title, *hint;
static int level_shown;
static lv_timer_t *tick;

static void tick_cb(lv_timer_t *t)
{
    level_shown += (level - level_shown) / 3;
    if (icon) {
        icon_obj_set(icon, ICON_RECORD, COLOR_RED, 55 + 45 * level_shown / 100);
    }
}

static void overlay_show(const char *t, const char *h, bool listening)
{
    lvgl_port_lock(0);
    if (layer == NULL) {
        layer = lv_obj_create(lv_layer_top());
        lv_obj_remove_style_all(layer);
        lv_obj_set_size(layer, LV_PCT(100), LV_PCT(100));
        lv_obj_set_style_bg_color(layer, COLOR_BG, 0);
        lv_obj_set_style_bg_opa(layer, LV_OPA_90, 0);
        lv_obj_clear_flag(layer, LV_OBJ_FLAG_SCROLLABLE);
        icon = icon_obj_create(layer, 150, ICON_RECORD, COLOR_RED);
        lv_obj_align(icon, LV_ALIGN_CENTER, 0, -50);
        title = lv_label_create(layer);
        lv_obj_set_style_text_font(title, FONT_TITLE, 0);
        lv_obj_set_style_text_color(title, COLOR_TEXT, 0);
        lv_obj_align(title, LV_ALIGN_CENTER, 0, 55);
        hint = lv_label_create(layer);
        lv_obj_set_width(hint, 290);
        lv_obj_set_style_text_align(hint, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_style_text_font(hint, FONT_BODY, 0);
        lv_obj_set_style_text_color(hint, COLOR_DIM, 0);
        lv_label_set_long_mode(hint, LV_LABEL_LONG_WRAP);
        lv_obj_align(hint, LV_ALIGN_CENTER, 0, 105);
        tick = lv_timer_create(tick_cb, 50, NULL);
    }
    lv_label_set_text(title, t);
    lv_label_set_text(hint, h);
    if (listening) {
        icon_obj_set(icon, ICON_RECORD, COLOR_RED, 55);
    } else {
        icon_obj_set(icon, ICON_MESSAGE, lv_color_hex(0x00ACC1), 70);
    }
    level = 0;
    level_shown = 0;
    lvgl_port_unlock();
}

static void overlay_close(void)
{
    lvgl_port_lock(0);
    if (layer) {
        lv_timer_del(tick);
        lv_obj_del(layer);
        layer = NULL;
        icon = NULL;
    }
    lvgl_port_unlock();
}

/* ---------- recording ---------- */

// Records while the knob is held. Returns the number of bytes, 0 if it was a
// click. Shows the overlay once the press is clearly a hold.
static size_t record(const voice_user_t *user)
{
    const size_t capacity = BYTES_PER_SEC * MAX_SEC;
    int64_t t0 = esp_timer_get_time();
    bool shown = false;
    size_t len = 0;

    ESP_ERROR_CHECK(bsp_codec_set_fs(RATE, 16, 2));  // BSP picks one mic channel
    while (input_is_pressed() && len + CHUNK <= capacity) {
        size_t got = 0;
        if (bsp_i2s_read(pcm + len, CHUNK, &got, 0) != ESP_OK) {
            break;
        }
        const int16_t *s = (const int16_t *)(pcm + len);
        int peak = 0;
        for (size_t i = 0; i < got / 2; i++) {
            peak = LV_MAX(peak, abs(s[i]));
        }
        level = LV_MIN(100, peak * 100 / 12000);
        len += got;
        if (!shown && esp_timer_get_time() - t0 > SHOW_AFTER_MS * 1000) {
            overlay_show(user->title, user->hint, true);
            shown = true;
        }
    }
    bsp_codec_dev_stop();
    while (input_is_pressed()) {
        vTaskDelay(pdMS_TO_TICKS(10));  // hit the time limit, wait for release
    }
    return len * 1000 / BYTES_PER_SEC < MIN_MS ? 0 : len;
}

/* ---------- sending ---------- */

esp_http_client_handle_t voice_post(const char *url, const uint8_t *data, size_t len, int *status)
{
    struct __attribute__((packed)) {
        char riff[4]; uint32_t riff_size; char wave[4];
        char fmt[4]; uint32_t fmt_size; uint16_t format, channels; uint32_t rate, byte_rate; uint16_t align, bits;
        char data[4]; uint32_t data_size;
    } h = {
        { 'R', 'I', 'F', 'F' }, 36 + len, { 'W', 'A', 'V', 'E' },
        { 'f', 'm', 't', ' ' }, 16, 1, 1, RATE, BYTES_PER_SEC, 2, 16,
        { 'd', 'a', 't', 'a' }, len,
    };

    esp_http_client_config_t cfg = {
        .url = url,
        .method = HTTP_METHOD_POST,
        .timeout_ms = 60000,  // the computer works before it answers
    };
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    if (c == NULL) {
        return NULL;
    }
    net_wake();  // until voice_post_end()
    char auth[96];
    snprintf(auth, sizeof(auth), "Bearer %s", CONFIG_WATCHER_API_TOKEN);
    esp_http_client_set_header(c, "Authorization", auth);
    esp_http_client_set_header(c, "Content-Type", "audio/wav");

    bool ok = esp_http_client_open(c, sizeof(h) + len) == ESP_OK &&
              esp_http_client_write(c, (const char *)&h, sizeof(h)) == sizeof(h);
    for (size_t sent = 0; ok && sent < len;) {
        int n = esp_http_client_write(c, (const char *)data + sent, LV_MIN(len - sent, 8192));
        ok = n > 0;
        sent += n > 0 ? n : 0;
    }
    if (!ok) {
        voice_post_end(c);
        return NULL;
    }
    esp_http_client_fetch_headers(c);
    *status = esp_http_client_get_status_code(c);
    return c;
}

void voice_post_end(esp_http_client_handle_t c)
{
    if (c) {
        esp_http_client_close(c);
        esp_http_client_cleanup(c);
        net_rest();
    }
}

// Sends the recording to be turned into text. On success fills text with it.
static esp_err_t post_voice(const uint8_t *data, size_t len, char *text, size_t text_len, char *who, size_t who_len)
{
    int status = 0;
    esp_http_client_handle_t c = voice_post(settings_listener(), data, len, &status);
    esp_err_t err = c ? ESP_OK : ESP_FAIL;
    char *body = NULL;
    if (err == ESP_OK) {
        body = calloc(1, REPLY_MAX + 1);
        int n = body ? esp_http_client_read_response(c, body, REPLY_MAX) : 0;
        if (status != 200 || n <= 0) {
            ESP_LOGW(TAG, "Listener answered %d: %.*s", status, n > 0 ? n : 0, body ? body : "");
            err = ESP_FAIL;
        }
    }
    if (err == ESP_OK) {
        cJSON *j = cJSON_Parse(body);
        cJSON *t = cJSON_GetObjectItemCaseSensitive(j, "text");
        cJSON *w = cJSON_GetObjectItemCaseSensitive(j, "name");
        strlcpy(text, cJSON_IsString(t) ? t->valuestring : "", text_len);
        strlcpy(who, cJSON_IsString(w) ? w->valuestring : "Mac", who_len);
        if (!cJSON_IsString(t)) {
            err = ESP_FAIL;
        }
        cJSON_Delete(j);
    }
    free(body);
    voice_post_end(c);
    return err;
}

// Hold to talk in Messages.
static void send_to_chat(const uint8_t *clip, size_t clip_len, bool silent)
{
    if (!net_connected() || !settings_listener()[0]) {
        overlay_show("No Mac listening", net_connected() ? "Run tools/watcher listen on your Mac."
                                                          : "The Watcher is not on Wi-Fi.", false);
        vTaskDelay(pdMS_TO_TICKS(3000));
        overlay_close();
        return;
    }
    ESP_LOGI(TAG, "Sending %u ms to %s", (unsigned)(clip_len * 1000 / BYTES_PER_SEC), settings_listener());
    overlay_show("Sending", "Your Mac is turning it into text", false);

    message_in_t *m = calloc(1, sizeof(*m));
    char who[MSG_FROM_LEN] = "Mac";
    int64_t t0 = esp_timer_get_time();
    esp_err_t err = m ? post_voice(clip, clip_len, m->text, sizeof(m->text), who, sizeof(who)) : ESP_ERR_NO_MEM;
    ESP_LOGI(TAG, "Listener took %d ms: %s", (int)((esp_timer_get_time() - t0) / 1000), esp_err_to_name(err));
    overlay_close();
    if (m == NULL) {
        return;
    }
    if (err != ESP_OK) {
        strlcpy(m->title, "Not sent", sizeof(m->title));
        snprintf(m->text, sizeof(m->text), "Could not reach the listener at %s. Is tools/watcher listen running?",
                 settings_listener());
    } else if (m->text[0] == '\0') {
        strlcpy(m->text, "(Nothing was heard.)", sizeof(m->text));
    }
    snprintf(m->from, sizeof(m->from), "You, to %.31s", who);
    // Keep the recording with the transcript so you can hear what was heard.
    m->pcm = heap_caps_malloc(clip_len, MALLOC_CAP_SPIRAM);
    if (m->pcm) {
        memcpy(m->pcm, clip, clip_len);
        m->pcm_samples = clip_len / 2;
        m->pcm_rate = RATE;
    }
    messages_add(m, "none");
    free(m);
}

static const voice_user_t chat = { "Listening", "Let go to send to your Mac", send_to_chat };

static void voice_task(void *arg)
{
    while (1) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        const voice_user_t *user = wanted;
        if (recorder_busy() || !input_is_pressed()) {
            continue;
        }
        sounds_stop();
        radio_stop_and_wait();
        vTaskDelay(pdMS_TO_TICKS(30));  // let a playing sound let go of the speaker

        size_t len = record(user);
        overlay_close();
        if (len == 0) {
            continue;  // a click, not a hold
        }
        audio_fx_result_t fx = audio_fx_normalize((int16_t *)pcm, len / 2, RATE, true);
        user->on_clip(pcm + fx.start * 2, fx.count * 2, fx.peak_before < SILENT_PEAK);
    }
}

void voice_press_for(const voice_user_t *user)
{
    if (task) {
        wanted = user;
        xTaskNotifyGive(task);
    }
}

void voice_press(void)
{
    voice_press_for(&chat);
}

void voice_init(void)
{
    pcm = heap_caps_malloc(BYTES_PER_SEC * MAX_SEC, MALLOC_CAP_SPIRAM);
    if (pcm == NULL) {
        ESP_LOGE(TAG, "No memory for hold to talk");
        return;
    }
    BaseType_t ok = xTaskCreateWithCaps(voice_task, "voice", 8192, NULL, 5, &task, MALLOC_CAP_SPIRAM);
    assert(ok == pdPASS);
}
