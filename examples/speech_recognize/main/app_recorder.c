// Recorder: hold the knob to record, let go to hear it back. Every recording is
// saved to the SD card (/sdcard/rec/RECnnnnn.WAV) and listed under the
// controls: turn to pick one, click to play it.
//
// The audio runs on its own task. A recording is kept in PSRAM while it is
// made, so SD card writes cannot stall the microphone, and is saved afterwards.

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include <sys/stat.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/idf_additions.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "sensecap-watcher.h"
#include "alarm.h"
#include "app.h"
#include "apps.h"
#include "radio.h"
#include "audio_fx.h"
#include "settings.h"

static const char *TAG = "recorder";

#define CHUNK_SIZE       (1024)
#define SAMPLE_RATE      (16000)
#define SAMPLE_BITS      (16)
#define BYTES_PER_SEC    (SAMPLE_RATE * SAMPLE_BITS / 8)
#define RECORD_MAX_SEC   (30)
#define RECORD_MIN_MS    (300)   // shorter presses are clicks, not recordings
#define SHOW_AFTER_MS    (250)   // wait this long before showing "Recording"
#define SILENT_PEAK      (300)
#define LEVEL_FULL_PEAK  (12000)
#define REC_DIR          "/sdcard/rec"
#define MAX_RECORDINGS   (300)
#define NAME_LEN         (13)    // 8.3 name, long file names are off
#define LIST_ROWS        (3)

typedef enum { REC_IDLE, REC_RECORDING, REC_PLAYING, REC_ERROR } rec_state_t;

typedef struct {
    char name[NAME_LEN];
    int number;
    int seconds;
    time_t when;     // from the file, not a real date if the clock was not set
} recording_t;

/* State shared with the audio task */
static volatile bool busy;
static volatile bool app_open;
static volatile int play_request = -1;  // index into recs to play
static volatile int level;               // 0 to 100
static uint8_t *pcm;
static size_t play_start, play_len;      // what play() plays, in bytes

/* The list, only touched with LVGL locked */
static recording_t *recs;
static int rec_count, next_number = 1;
static int sel;

/* UI, only touched with LVGL locked and while ui_alive */
static bool ui_alive;
static rec_state_t ui_state;
static int64_t ui_since_us;
static int level_shown;
static lv_obj_t *icon, *ring, *title, *hint;
static lv_obj_t *rows[LIST_ROWS];
static lv_timer_t *tick;

/* ---------- the list of recordings ---------- */

static int cmp_newest_first(const void *a, const void *b)
{
    return ((const recording_t *)b)->number - ((const recording_t *)a)->number;
}

static void load_list(void)
{
    rec_count = 0;
    if (!sdcard_ok) {
        return;
    }
    mkdir(REC_DIR, 0775);
    DIR *d = opendir(REC_DIR);
    if (d == NULL) {
        return;
    }
    struct dirent *e;
    while ((e = readdir(d)) != NULL && rec_count < MAX_RECORDINGS) {
        int n;
        if (sscanf(e->d_name, "REC%5d.WAV", &n) != 1) {
            continue;
        }
        char path[48];
        snprintf(path, sizeof(path), REC_DIR "/%.12s", e->d_name);
        struct stat st;
        recording_t *r = &recs[rec_count++];
        strlcpy(r->name, e->d_name, sizeof(r->name));
        r->number = n;
        bool ok = stat(path, &st) == 0;
        r->seconds = ok ? (int)((st.st_size - 44) / BYTES_PER_SEC) : 0;
        r->when = ok ? st.st_mtime : 0;
        if (n >= next_number) {
            next_number = n + 1;
        }
    }
    closedir(d);
    qsort(recs, rec_count, sizeof(recording_t), cmp_newest_first);
}

static void draw_list(void)
{
    // Shows the selected recording in the middle row, with its neighbours.
    for (int r = 0; r < LIST_ROWS; r++) {
        int i = sel - 1 + r;
        lv_obj_t *row = rows[r];
        bool on = i == sel;
        lv_obj_set_style_bg_opa(row, on ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
        lv_obj_set_style_text_color(row, on ? lv_color_black() : COLOR_DIM, 0);
        if (i < 0 || i >= rec_count) {
            lv_label_set_text(row, "");
            lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, 0);
            continue;
        }
        const recording_t *rec = &recs[i];
        char when[32];
        if (clock_stamp(rec->when, false, when, sizeof(when))) {
            lv_label_set_text_fmt(row, "%d   %s   %d:%02d", rec->number, when, rec->seconds / 60, rec->seconds % 60);
        } else {
            lv_label_set_text_fmt(row, "Recording %d   %d:%02d", rec->number, rec->seconds / 60, rec->seconds % 60);
        }
    }
    if (rec_count == 0) {
        lv_label_set_text(rows[1], sdcard_ok ? "No recordings yet" : "No SD card, not saving");
        lv_obj_set_style_bg_opa(rows[1], LV_OPA_TRANSP, 0);
        lv_obj_set_style_text_color(rows[1], COLOR_DIM, 0);
    }
}

/* ---------- UI ---------- */

static lv_color_t state_color(rec_state_t s)
{
    switch (s) {
    case REC_RECORDING: return COLOR_RED;
    case REC_PLAYING:   return COLOR_GREEN;
    case REC_ERROR:     return COLOR_AMBER;
    default:            return COLOR_TEXT;
    }
}

static void apply_state(const char *message)
{
    const char *t, *h;
    icon_t ic;
    switch (ui_state) {
    case REC_RECORDING: t = "Recording"; h = "Let go to hear it"; ic = ICON_RECORD; break;
    case REC_PLAYING:   t = "Playing";   h = "";                  ic = ICON_PLAY;   break;
    case REC_ERROR:     t = "Problem";   h = "";                  ic = ICON_STOP;   break;
    default:
        t = "Ready";
        h = rec_count ? "Hold to record, click to play\n" EXIT_HINT : "Hold the knob to record\n" EXIT_HINT;
        ic = ICON_STOP;
        break;
    }
    lv_color_t c = state_color(ui_state);
    lv_label_set_text(title, t);
    lv_obj_set_style_text_color(title, c, 0);
    lv_label_set_text(hint, message ? message : h);
    icon_obj_set(icon, ic, c, ui_state == REC_RECORDING ? 60 : 100);
    lv_arc_set_value(ring, 0);
    lv_obj_set_style_arc_color(ring, c, LV_PART_INDICATOR);
    if (ui_state == REC_RECORDING || ui_state == REC_PLAYING) {
        lv_obj_clear_flag(ring, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(ring, LV_OBJ_FLAG_HIDDEN);
    }
    draw_list();
}

// From the audio task. Does nothing once the app has been closed.
static void set_state(rec_state_t s, const char *message)
{
    lvgl_port_lock(0);
    if (ui_alive) {
        ui_state = s;
        ui_since_us = esp_timer_get_time();
        level = 0;
        level_shown = 0;
        apply_state(message);
    }
    lvgl_port_unlock();
}

static void tick_cb(lv_timer_t *t)
{
    level_shown += (level - level_shown) / 3;
    int ms = (int)((esp_timer_get_time() - ui_since_us) / 1000);
    if (ui_state == REC_RECORDING) {
        // The circle swells with the mic level, the ring fills toward the limit.
        icon_obj_set(icon, ICON_RECORD, COLOR_RED, 60 + 40 * level_shown / 100);
        lv_arc_set_value(ring, ms * 100 / (RECORD_MAX_SEC * 1000));
        static char buf[24];
        snprintf(buf, sizeof(buf), "%d.%d s", ms / 1000, (ms / 100) % 10);
        lv_label_set_text(hint, buf);
    } else if (ui_state == REC_PLAYING) {
        lv_arc_set_value(ring, level);
    }
}

static void enter(lv_obj_t *scr)
{
    if (recs == NULL) {
        recs = heap_caps_calloc(MAX_RECORDINGS, sizeof(recording_t), MALLOC_CAP_SPIRAM);
    }
    load_list();
    sel = 0;

    ring = lv_arc_create(scr);
    lv_obj_set_size(ring, DRV_LCD_H_RES - 24, DRV_LCD_V_RES - 24);
    lv_obj_center(ring);
    lv_arc_set_rotation(ring, 270);
    lv_arc_set_bg_angles(ring, 0, 360);
    lv_arc_set_range(ring, 0, 100);
    lv_obj_remove_style(ring, NULL, LV_PART_KNOB);
    lv_obj_clear_flag(ring, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_arc_width(ring, 10, LV_PART_MAIN);
    lv_obj_set_style_arc_width(ring, 10, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(ring, COLOR_TRACK, LV_PART_MAIN);

    icon = icon_obj_create(scr, 120, ICON_STOP, COLOR_TEXT);
    lv_obj_align(icon, LV_ALIGN_CENTER, 0, -100);

    title = lv_label_create(scr);
    lv_obj_set_style_text_font(title, FONT_TITLE, 0);
    lv_obj_align(title, LV_ALIGN_CENTER, 0, -22);

    hint = lv_label_create(scr);
    lv_obj_set_style_text_color(hint, COLOR_DIM, 0);
    lv_obj_set_style_text_align(hint, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(hint, LV_ALIGN_CENTER, 0, 16);

    for (int r = 0; r < LIST_ROWS; r++) {
        lv_obj_t *row = lv_label_create(scr);
        lv_obj_set_style_text_font(row, FONT_BODY, 0);
        lv_obj_set_style_bg_color(row, COLOR_TEXT, 0);
        lv_obj_set_style_radius(row, 16, 0);
        lv_obj_set_style_pad_hor(row, 16, 0);
        lv_obj_set_style_pad_ver(row, 5, 0);
        lv_obj_align(row, LV_ALIGN_CENTER, 0, 62 + r * 40);
        rows[r] = row;
    }

    ui_alive = true;
    ui_state = REC_IDLE;
    ui_since_us = esp_timer_get_time();
    apply_state(pcm ? NULL : "Out of memory");
    tick = lv_timer_create(tick_cb, 50, NULL);
    app_open = true;
}

static void leave(void)
{
    app_open = false;
    ui_alive = false;
    lv_timer_del(tick);
}

static void on_input(input_event_t ev)
{
    if (ui_state != REC_IDLE) {
        return;
    }
    if (ev == INPUT_ROTATE_RIGHT && sel + 1 < rec_count) {
        sel++;
        draw_list();
    } else if (ev == INPUT_ROTATE_LEFT && sel > 0) {
        sel--;
        draw_list();
    } else if (ev == INPUT_CLICK && rec_count > 0) {
        play_request = sel;
    }
}

/* ---------- audio ---------- */

static bool save_wav(const uint8_t *data, size_t len, recording_t *out)
{
    out->number = next_number;
    snprintf(out->name, sizeof(out->name), "REC%05d.WAV", out->number);
    out->seconds = (int)(len / BYTES_PER_SEC);
    out->when = time(NULL);
    char path[48];
    snprintf(path, sizeof(path), REC_DIR "/%s", out->name);
    mkdir(REC_DIR, 0775);
    FILE *f = fopen(path, "wb");
    if (f == NULL) {
        ESP_LOGW(TAG, "Could not create %s", path);
        return false;
    }
    struct __attribute__((packed)) {
        char riff[4]; uint32_t riff_size; char wave[4];
        char fmt[4]; uint32_t fmt_size; uint16_t format, channels; uint32_t rate, byte_rate; uint16_t align, bits;
        char data[4]; uint32_t data_size;
    } h = {
        { 'R', 'I', 'F', 'F' }, 36 + len, { 'W', 'A', 'V', 'E' },
        { 'f', 'm', 't', ' ' }, 16, 1, 1, SAMPLE_RATE, BYTES_PER_SEC, 2, SAMPLE_BITS,
        { 'd', 'a', 't', 'a' }, len,
    };
    size_t n = fwrite(&h, 1, sizeof(h), f);
    n += fwrite(data, 1, len, f);
    fclose(f);
    if (n != sizeof(h) + len) {
        ESP_LOGW(TAG, "Short write to %s", path);
        return false;
    }
    next_number++;
    ESP_LOGI(TAG, "Saved %s (%d s)", path, out->seconds);
    return true;
}

// Reads one of our WAV files into pcm. Returns false if it cannot.
static bool load_wav(const char *name)
{
    char path[48];
    snprintf(path, sizeof(path), REC_DIR "/%s", name);
    FILE *f = fopen(path, "rb");
    if (f == NULL) {
        return false;
    }
    fseek(f, 44, SEEK_SET);  // the header save_wav() writes
    size_t n = fread(pcm, 1, BYTES_PER_SEC * RECORD_MAX_SEC, f);
    fclose(f);
    play_start = 0;
    play_len = n & ~(size_t)1;
    return play_len > 0;
}

static void play(void)
{
    set_state(REC_PLAYING, NULL);
    ESP_ERROR_CHECK(bsp_codec_set_fs(SAMPLE_RATE, SAMPLE_BITS, 1));
    bsp_codec_volume_set(LV_MIN(settings_volume(), 95), NULL);
    size_t sent = 0;
    while (sent < play_len && app_open) {
        size_t n = LV_MIN(play_len - sent, CHUNK_SIZE);
        size_t done = 0;
        if (bsp_i2s_write(pcm + play_start + sent, n, &done, 0) != ESP_OK) {
            ESP_LOGE(TAG, "Speaker write failed");
            break;
        }
        sent += done;
        level = (int)(sent * 100 / play_len);
    }
    bsp_codec_dev_stop();
    ESP_LOGI(TAG, "Played %u bytes", (unsigned)sent);
}

// Returns true if a usable recording was made.
static bool record(void)
{
    const size_t capacity = BYTES_PER_SEC * RECORD_MAX_SEC;
    int64_t t0 = esp_timer_get_time();
    bool shown = false;
    size_t len = 0;

    ESP_ERROR_CHECK(bsp_codec_set_fs(SAMPLE_RATE, SAMPLE_BITS, 2));  // BSP picks one mic channel
    while (input_is_pressed() && app_open && len + CHUNK_SIZE <= capacity) {
        size_t got = 0;
        if (bsp_i2s_read(pcm + len, CHUNK_SIZE, &got, 0) != ESP_OK) {
            bsp_codec_dev_stop();
            set_state(REC_ERROR, "Microphone read failed");
            return false;
        }
        const int16_t *s = (const int16_t *)(pcm + len);
        int peak = 0;
        for (size_t i = 0; i < got / 2; i++) {
            peak = LV_MAX(peak, abs(s[i]));
        }
        level = LV_MIN(100, peak * 100 / LEVEL_FULL_PEAK);
        len += got;
        if (!shown && esp_timer_get_time() - t0 > SHOW_AFTER_MS * 1000) {
            set_state(REC_RECORDING, NULL);
            shown = true;
        }
    }
    bsp_codec_dev_stop();

    int ms = (int)(len * 1000 / BYTES_PER_SEC);
    if (ms < RECORD_MIN_MS || !app_open) {
        return false;  // a click, or the app was closed mid recording
    }
    while (input_is_pressed() && app_open) {
        vTaskDelay(pdMS_TO_TICKS(10));  // hit the time limit, wait for release
    }

    audio_fx_result_t fx = audio_fx_normalize((int16_t *)pcm, len / 2, SAMPLE_RATE, true);
    play_start = fx.start * 2;
    play_len = fx.count * 2;
    ESP_LOGI(TAG, "Recorded %d ms, peak %d, rms %d, boosted %.1fx", ms, fx.peak_before, fx.rms_before, fx.gain);
    if (fx.peak_before < SILENT_PEAK) {
        ESP_LOGW(TAG, "Recording is nearly silent, the microphone may not be working");
    }
    return true;
}

static void add_to_list(const recording_t *r)
{
    lvgl_port_lock(0);
    if (rec_count == MAX_RECORDINGS) {
        rec_count--;
    }
    memmove(&recs[1], &recs[0], rec_count * sizeof(recording_t));
    recs[0] = *r;
    rec_count++;
    sel = 0;
    lvgl_port_unlock();
}

static void audio_task(void *arg)
{
    pcm = heap_caps_malloc(BYTES_PER_SEC * RECORD_MAX_SEC, MALLOC_CAP_SPIRAM);
    if (pcm == NULL) {
        ESP_LOGE(TAG, "Could not allocate the recording buffer");
        vTaskDelete(NULL);
    }

    while (1) {
        if (!app_open) {
            vTaskDelay(pdMS_TO_TICKS(50));
            continue;
        }
        int want = play_request;
        if (want >= 0) {
            play_request = -1;
            char name[NAME_LEN] = "";
            lvgl_port_lock(0);
            if (want < rec_count) {
                strlcpy(name, recs[want].name, sizeof(name));
            }
            lvgl_port_unlock();
            busy = true;
            radio_stop_and_wait();
            if (name[0] && load_wav(name)) {
                play();
                set_state(REC_IDLE, NULL);
            } else {
                set_state(REC_ERROR, "Could not read that recording");
                vTaskDelay(pdMS_TO_TICKS(1500));
                set_state(REC_IDLE, NULL);
            }
            busy = false;
            continue;
        }
        if (!input_is_pressed()) {
            vTaskDelay(pdMS_TO_TICKS(10));
            continue;
        }
        busy = true;
        radio_stop_and_wait();
        if (record()) {
            play();
            recording_t r;
            if (sdcard_ok && save_wav(pcm + play_start, play_len, &r)) {
                add_to_list(&r);
            }
        }
        busy = false;
        set_state(REC_IDLE, NULL);
    }
}

bool recorder_busy(void)
{
    return busy;
}

void recorder_init(void)
{
    BaseType_t ok = xTaskCreateWithCaps(audio_task, "audio", 4096, NULL, 6, NULL, MALLOC_CAP_SPIRAM);
    assert(ok == pdPASS);
}

const app_t app_recorder = {
    .name = "Recorder",
    .icon = ICON_RECORD,
    .color = 0xE53935,
    .enter = enter,
    .leave = leave,
    .on_input = on_input,
};
