#include <stdio.h>
#include "esp_log.h"
#include "esp_timer.h"
#include "sensecap-watcher.h"
#include "alarm.h"
#include "app.h"
#include "apps.h"
#include "countdown.h"
#include "radio.h"
#include "seg.h"
#include "settings.h"

static const char *TAG = "countdown";

#define SOUND_EVERY_US (3500000)
#define SOUND_MAX_US   (2 * 60 * 1000000LL)  // then it stays on screen, silently
#define RING_SCREEN    (50)                  // at least this bright while it rings

static int64_t left_us = -1;   // while not running, -1 until the first use
static int64_t ends_us;        // 0 while not running
static lv_obj_t *layer, *digits;
static int64_t ring_started_us, last_sound_us;
static bool resume_radio;

static int64_t full_us(void) { return settings_timer_seconds() * 1000000LL; }

int64_t countdown_left_ms(void)
{
    int64_t us = ends_us ? ends_us - esp_timer_get_time() : (left_us < 0 ? full_us() : left_us);
    return us > 0 ? us / 1000 : 0;
}

bool countdown_running(void) { return ends_us != 0; }
bool countdown_fresh(void)   { return ends_us == 0 && (left_us < 0 || left_us == full_us()); }
bool countdown_ringing(void) { return layer != NULL; }

void countdown_reset(void)
{
    ends_us = 0;
    left_us = -1;
}

void countdown_set(int seconds)
{
    settings_set_timer_seconds(seconds);
    settings_save();
    countdown_reset();
}

void countdown_toggle(void)
{
    int64_t now = esp_timer_get_time();
    if (ends_us) {
        left_us = LV_MAX(ends_us - now, 0);
        ends_us = 0;
    } else {
        ends_us = now + (left_us < 0 ? full_us() : left_us);
    }
}

static void start_ringing(void)
{
    ESP_LOGI(TAG, "Time is up");
    countdown_reset();
    ring_started_us = esp_timer_get_time();
    last_sound_us = 0;
    resume_radio = radio_playing();
    radio_stop();
    sounds_stop();
    if (app_manager_active() == &app_recorder) {
        app_manager_show(&app_clock);  // or the press that stops this would start a recording
    }

    layer = lv_obj_create(lv_layer_sys());
    lv_obj_remove_style_all(layer);
    lv_obj_set_size(layer, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(layer, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(layer, LV_OPA_COVER, 0);
    lv_obj_clear_flag(layer, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t *title = lv_label_create(layer);
    lv_obj_set_style_text_font(title, FONT_TITLE, 0);
    lv_obj_set_style_text_color(title, COLOR_AMBER, 0);
    lv_label_set_text(title, "Time is up");
    lv_obj_align(title, LV_ALIGN_CENTER, 0, -100);
    digits = seg_create(layer, 84);
    lv_obj_align(digits, LV_ALIGN_CENTER, 0, -10);
    lv_obj_t *hint = lv_label_create(layer);
    lv_obj_set_style_text_font(hint, FONT_BODY, 0);
    lv_obj_set_style_text_color(hint, COLOR_DIM, 0);
    lv_label_set_text(hint, "Click to stop");
    lv_obj_align(hint, LV_ALIGN_CENTER, 0, 100);
    bsp_lcd_brightness_set(LV_MAX(settings_screen(), RING_SCREEN));
}

static void stop_ringing(void)
{
    ESP_LOGI(TAG, "Stopped");
    lv_obj_del(layer);
    layer = NULL;
    sounds_stop();
    clock_apply_brightness();
    if (resume_radio) {
        radio_play(radio_station());
    }
}

static bool input_hook(input_event_t ev)
{
    if (!countdown_ringing()) {
        return false;
    }
    if (ev == INPUT_CLICK || ev == INPUT_DOUBLE_CLICK || ev == INPUT_LONG_PRESS) {
        stop_ringing();
    }
    return true;
}

static void tick_cb(lv_timer_t *t)
{
    if (alarm_ringing()) {
        return;  // the alarm covers this and has the speaker
    }
    int64_t now = esp_timer_get_time();
    if (countdown_ringing()) {
        int over = (int)((now - ring_started_us) / 1000000);  // how long ago it ended
        char text[16];
        snprintf(text, sizeof(text), "%02d:%02d", over / 60 % 100, over % 60);
        seg_set(digits, text, (now - ring_started_us) / 500000 % 2 ? lv_color_hex(0x5A3F00) : COLOR_AMBER);
        if (now - last_sound_us > SOUND_EVERY_US && now - ring_started_us < SOUND_MAX_US) {
            last_sound_us = now;
            sounds_play_timer();
        }
    } else if (ends_us && now >= ends_us && !input_is_pressed()) {  // never cut off someone who is recording
        start_ringing();
    }
}

void countdown_init(void)
{
    lvgl_port_lock(0);
    app_manager_add_input_hook(input_hook);
    lv_timer_create(tick_cb, 200, NULL);
    lvgl_port_unlock();
}
