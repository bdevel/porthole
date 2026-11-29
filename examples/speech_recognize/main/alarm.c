#include <stdio.h>
#include <stdlib.h>
#include <sys/time.h>
#include "esp_log.h"
#include "esp_timer.h"
#include "sdkconfig.h"
#include "sensecap-watcher.h"
#include "alarm.h"
#include "app.h"
#include "apps.h"
#include "radio.h"
#include "seg.h"
#include "settings.h"

static const char *TAG = "alarm";

#define EARLIEST     (1760000000)  // October 2025: anything before this is not a real time
#define RING_MAX_US  (10 * 60 * 1000000LL)  // then it snoozes by itself
#define MAX_RINGS    (6)           // and gives up if nobody is there
#define RING_SCREEN  (70)          // at least this bright while it rings
#define RED          lv_color_hex(0xFF0000)

/* ---------- time ---------- */

static time_t utc_to_epoch(const struct tm *t)
{
    // Days since 1970 from a date, counting years from March so that the leap
    // day comes last. mktime() would apply the local time zone.
    int y = t->tm_year + 1900 - (t->tm_mon < 2);
    int m = (t->tm_mon + 10) % 12;
    int64_t days = 365LL * y + y / 4 - y / 100 + y / 400 + (m * 306 + 5) / 10 + t->tm_mday - 1 - 719468;
    return days * 86400 + t->tm_hour * 3600 + t->tm_min * 60 + t->tm_sec;
}

bool clock_local(struct tm *out)
{
    time_t now = time(NULL);
    localtime_r(&now, out);
    return now > EARLIEST;
}

void clock_format(int hour, int minute, char *buf, size_t n, const char **suffix)
{
    if (settings_clock_24h()) {
        snprintf(buf, n, "%02d:%02d", hour, minute);
        *suffix = "";
    } else {
        snprintf(buf, n, "%d:%02d", (hour + 11) % 12 + 1, minute);
        *suffix = hour < 12 ? "AM" : "PM";
    }
}

bool clock_stamp(time_t when, bool year, char *buf, size_t n)
{
    buf[0] = '\0';
    if (when < EARLIEST) {
        return false;
    }
    struct tm t;
    localtime_r(&when, &t);
    char date[32], clock[8];
    const char *suffix;
    strftime(date, sizeof(date), year ? "%b %d, %Y" : "%b %d", &t);
    clock_format(t.tm_hour, t.tm_min, clock, sizeof(clock), &suffix);
    snprintf(buf, n, "%s, %s%s%s", date, clock, suffix[0] ? " " : "", suffix);
    return true;
}

static void load_clock_chip(void)
{
    struct tm t = { 0 };
    bsp_rtc_init();
    // Only trust it once this firmware has set it: the factory firmware may
    // have left local time in it.
    if (!settings_rtc_set() || bsp_rtc_get_time(&t) != ESP_OK) {
        ESP_LOGI(TAG, "Waiting for the time from the network");
        return;
    }
    struct timeval tv = { .tv_sec = utc_to_epoch(&t) };
    if (tv.tv_sec < EARLIEST) {
        ESP_LOGW(TAG, "The clock chip has lost the time");
        return;
    }
    settimeofday(&tv, NULL);
    struct tm local;
    clock_local(&local);
    ESP_LOGI(TAG, "Time from the clock chip: %04d-%02d-%02d %02d:%02d:%02d", local.tm_year + 1900,
             local.tm_mon + 1, local.tm_mday, local.tm_hour, local.tm_min, local.tm_sec);
}

void alarm_time_synced(void)
{
    time_t now = time(NULL);
    struct tm utc, local;
    gmtime_r(&now, &utc);
    localtime_r(&now, &local);
    esp_err_t err = bsp_rtc_set_time(&utc);
    ESP_LOGI(TAG, "Time from the network: %04d-%02d-%02d %02d:%02d:%02d, clock chip %s", local.tm_year + 1900,
             local.tm_mon + 1, local.tm_mday, local.tm_hour, local.tm_min, local.tm_sec,
             err == ESP_OK ? "set" : "NOT set");
    if (err == ESP_OK && !settings_rtc_set()) {
        settings_set_rtc_set(true);
        settings_save();
    }
}

/* ---------- ringing ---------- */

// Everything below runs on the LVGL task.
static lv_obj_t *layer, *digits, *suffix_label;
static int64_t ring_started_us;
static int rings;            // how often this alarm has rung, counting snoozes
static time_t snooze_until;
static int last_minute = -1;  // the last minute looked at, so each one can only ring once

bool alarm_ringing(void) { return layer != NULL; }
time_t alarm_snoozed_until(void) { return snooze_until; }
void alarm_cancel_snooze(void) { snooze_until = 0; }

void alarm_end_snooze(void)
{
    if (snooze_until) {
        snooze_until = time(NULL);
    }
}

static int minute_of(const struct tm *t)
{
    return t->tm_yday * 1440 + t->tm_hour * 60 + t->tm_min;
}

void alarm_changed(void)
{
    // Setting the alarm to this very minute means tomorrow, not right now.
    struct tm now;
    last_minute = clock_local(&now) ? minute_of(&now) : -1;
    snooze_until = 0;
}

static void draw_ring(const struct tm *now)
{
    char t[8];
    const char *suffix;
    clock_format(now->tm_hour, now->tm_min, t, sizeof(t), &suffix);
    // Blink, so it is clearly the alarm and not just the clock.
    bool on = ((esp_timer_get_time() - ring_started_us) / 500000) % 2 == 0;
    seg_set(digits, t, on ? RED : lv_color_hex(0x500000));
    lv_label_set_text(suffix_label, suffix);
}

static void start_ringing(const struct tm *now)
{
    ESP_LOGI(TAG, "Ringing at %02d:%02d", now->tm_hour, now->tm_min);
    snooze_until = 0;
    rings++;
    ring_started_us = esp_timer_get_time();
    // Free the speaker. Opening the clock also closes the recorder, which
    // would otherwise start recording when the knob is pressed.
    radio_stop();
    sounds_stop();
    app_manager_show(&app_clock);

    layer = lv_obj_create(lv_layer_sys());  // above banners and questions
    lv_obj_remove_style_all(layer);
    lv_obj_set_size(layer, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_bg_color(layer, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(layer, LV_OPA_COVER, 0);
    digits = seg_create(layer, 120);
    lv_obj_align(digits, LV_ALIGN_CENTER, 0, -25);
    suffix_label = lv_label_create(layer);
    lv_obj_set_style_text_font(suffix_label, FONT_TITLE, 0);
    lv_obj_set_style_text_color(suffix_label, RED, 0);
    lv_obj_align(suffix_label, LV_ALIGN_CENTER, 0, 65);
    lv_obj_t *hint = lv_label_create(layer);
    lv_obj_set_style_text_font(hint, FONT_BODY, 0);
    lv_obj_set_style_text_color(hint, RED, 0);
    lv_obj_set_style_text_align(hint, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text_fmt(hint, "Click to snooze %d minutes\nHold to stop", ALARM_SNOOZE_MIN);
    lv_obj_align(hint, LV_ALIGN_CENTER, 0, 120);
    draw_ring(now);
    bsp_lcd_brightness_set(LV_MAX(settings_screen(), RING_SCREEN));
}

static void stop_ringing(bool snooze)
{
    lv_obj_del(layer);
    layer = NULL;
    sounds_stop();
    if (snooze && rings < MAX_RINGS) {
        snooze_until = time(NULL) + ALARM_SNOOZE_MIN * 60;
        ESP_LOGI(TAG, "Snoozed for %d minutes", ALARM_SNOOZE_MIN);
    } else {
        rings = 0;
        ESP_LOGI(TAG, "Stopped");
    }
    clock_apply_brightness();  // the clock app is open and decides this
}

static bool input_hook(input_event_t ev)
{
    if (!alarm_ringing()) {
        return false;
    }
    // Any ordinary press only snoozes. Stopping it takes a deliberate hold.
    if (ev == INPUT_LONG_PRESS) {
        stop_ringing(false);
    } else if (ev == INPUT_CLICK || ev == INPUT_DOUBLE_CLICK) {
        stop_ringing(true);
    }
    return true;
}

static void tick_cb(lv_timer_t *timer)
{
    struct tm now;
    if (!clock_local(&now)) {
        return;
    }
    if (alarm_ringing()) {
        draw_ring(&now);
        sounds_play_alarm();  // does nothing while it is still playing
        if (esp_timer_get_time() - ring_started_us > RING_MAX_US) {
            stop_ringing(true);
        }
        return;
    }
    if (snooze_until && time(NULL) >= snooze_until) {
        start_ringing(&now);
        return;
    }
    int minute = minute_of(&now);
    if (minute != last_minute) {
        last_minute = minute;
        if (settings_alarm_on() && now.tm_hour * 60 + now.tm_min == settings_alarm_minutes()) {
            rings = 0;
            start_ringing(&now);
        }
    }
}

void alarm_init(void)
{
    setenv("TZ", CONFIG_WATCHER_TZ, 1);
    tzset();
    load_clock_chip();
    lvgl_port_lock(0);
    app_manager_add_input_hook(input_hook);  // first, so it beats messages and questions
    lv_timer_create(tick_cb, 500, NULL);
    lvgl_port_unlock();
}
