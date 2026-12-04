#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_log.h"
#include "esp_timer.h"
#include "sensecap-watcher.h"
#include "apps.h"
#include "countdown.h"
#include "settings.h"

static const char *TAG = "settings";

#define PATH "/sdcard/settings.txt"

static int volume = 75;
static int light = 10;     // the LED is very bright at full power
static int screen = 100;
#define SCREEN_MIN (5)     // percent, the dimmest it can be and still be seen
static uint32_t led_rgb;   // what led_show() was last asked to show
static int clock_24h, rtc_set;
static int alarm_on, alarm_minutes = 7 * 60;
static int timer_seconds = 5 * 60, drive_best, pairs_best, herd_best, nectar_best, geode_best;
static int book_wpm = 300, book_scroll = 1;
static char listener[160];
static int64_t listener_seen_us = -1;
static bool voice_mac;
static bool voice_female;

static int clamp(int v, int lo, int hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

void settings_load(void)
{
    FILE *f = sdcard_ok ? fopen(PATH, "r") : NULL;
    if (f) {
        char line[200];
        while (fgets(line, sizeof(line), f)) {
            line[strcspn(line, "\r\n")] = '\0';
            char *eq = strchr(line, '=');
            if (eq == NULL) {
                continue;
            }
            *eq = '\0';
            const char *key = line, *val = eq + 1;
            if (strcmp(key, "volume") == 0) {
                volume = clamp(atoi(val), 0, 100);
            } else if (strcmp(key, "light") == 0) {
                light = clamp(atoi(val), 0, 100);
            } else if (strcmp(key, "screen") == 0) {
                screen = clamp(atoi(val), SCREEN_MIN, 100);
            } else if (strcmp(key, "clock_24h") == 0) {
                clock_24h = atoi(val) != 0;
            } else if (strcmp(key, "alarm_on") == 0) {
                alarm_on = atoi(val) != 0;
            } else if (strcmp(key, "alarm_minutes") == 0) {
                alarm_minutes = clamp(atoi(val), 0, 1439);
            } else if (strcmp(key, "timer_seconds") == 0) {
                settings_set_timer_seconds(atoi(val));
            } else if (strcmp(key, "drive_best") == 0) {
                settings_set_drive_best(atoi(val));
            } else if (strcmp(key, "pairs_best") == 0) {
                settings_set_pairs_best(atoi(val));
            } else if (strcmp(key, "herd_best") == 0) {
                settings_set_herd_best(atoi(val));
            } else if (strcmp(key, "nectar_best") == 0) {
                settings_set_nectar_best(atoi(val));
            } else if (strcmp(key, "geode_best") == 0) {
                settings_set_geode_best(atoi(val));
            } else if (strcmp(key, "book_scroll") == 0) {
                book_scroll = atoi(val) != 0;
            } else if (strcmp(key, "book_wpm") == 0) {
                settings_set_book_wpm(atoi(val));
            } else if (strcmp(key, "rtc_set") == 0) {
                rtc_set = atoi(val) != 0;
            } else if (strcmp(key, "voice_female") == 0) {
                voice_female = atoi(val) != 0;
            } else if (strcmp(key, "voice_mac") == 0) {
                voice_mac = atoi(val) != 0;
            } else if (strcmp(key, "listener") == 0) {
                strlcpy(listener, val, sizeof(listener));
            }
        }
        fclose(f);
    }
    ESP_LOGI(TAG, "volume %d, light %d%%, screen %d%%", volume, light, screen);
    bsp_lcd_brightness_set(screen);
}

void settings_save(void)
{
    if (!sdcard_ok) {
        return;
    }
    FILE *f = fopen(PATH, "w");
    if (f == NULL) {
        ESP_LOGW(TAG, "Could not save %s", PATH);
        return;
    }
    fprintf(f, "volume=%d\nlight=%d\nscreen=%d\nlistener=%s\nvoice_mac=%d\nvoice_female=%d\n", volume, light, screen, listener, voice_mac,
            voice_female);
    fprintf(f, "clock_24h=%d\nalarm_on=%d\nalarm_minutes=%d\nrtc_set=%d\n", clock_24h, alarm_on, alarm_minutes,
            rtc_set);
    fprintf(f, "timer_seconds=%d\ndrive_best=%d\npairs_best=%d\nherd_best=%d\nnectar_best=%d\nbook_wpm=%d\nbook_scroll=%d\n"
               "geode_best=%d\n",
            timer_seconds, drive_best, pairs_best, herd_best, nectar_best, book_wpm,
            book_scroll, geode_best);
    fclose(f);
}

bool settings_voice_female(void)
{
    return voice_female;
}

void settings_set_voice_female(bool female)
{
    voice_female = female;
}

bool settings_voice_mac(void)
{
    return voice_mac;
}

void settings_set_voice_mac(bool mac)
{
    voice_mac = mac;
}

const char *settings_listener(void)
{
    return listener;
}

void settings_set_listener(const char *url)
{
    listener_seen_us = esp_timer_get_time();
    if (strcmp(url, listener) != 0) {
        strlcpy(listener, url, sizeof(listener));
        ESP_LOGI(TAG, "Voice goes to %s", listener[0] ? listener : "(nothing)");
        settings_save();
    }
}

int settings_listener_age(void)
{
    return listener_seen_us < 0 ? -1 : (int)((esp_timer_get_time() - listener_seen_us) / 1000000);
}

bool settings_clock_24h(void) { return clock_24h; }
void settings_set_clock_24h(bool on) { clock_24h = on; }
bool settings_alarm_on(void) { return alarm_on; }
int settings_alarm_minutes(void) { return alarm_minutes; }
bool settings_rtc_set(void) { return rtc_set; }
void settings_set_rtc_set(bool set) { rtc_set = set; }

void settings_set_alarm(bool on, int minutes)
{
    alarm_on = on;
    alarm_minutes = clamp(minutes, 0, 1439);
}

int settings_timer_seconds(void) { return timer_seconds; }
void settings_set_timer_seconds(int seconds) { timer_seconds = clamp(seconds, 1, COUNTDOWN_MAX); }
int settings_drive_best(void) { return drive_best; }
void settings_set_drive_best(int score) { drive_best = clamp(score, 0, 9999999); }

int settings_pairs_best(void) { return pairs_best; }
void settings_set_pairs_best(int tries) { pairs_best = clamp(tries, 0, 9999); }

int settings_herd_best(void) { return herd_best; }
void settings_set_herd_best(int score) { herd_best = clamp(score, 0, 9999999); }

int settings_geode_best(void) { return geode_best; }
void settings_set_geode_best(int score) { geode_best = clamp(score, 0, 9999999); }
int settings_nectar_best(void) { return nectar_best; }
void settings_set_nectar_best(int score) { nectar_best = clamp(score, 0, 9999999); }

bool settings_book_scroll(void) { return book_scroll; }
void settings_set_book_scroll(bool scroll) { book_scroll = scroll; }
int settings_book_wpm(void) { return book_wpm; }
void settings_set_book_wpm(int wpm) { book_wpm = clamp(wpm, 100, 1000); }

int settings_volume(void) { return volume; }
int settings_light(void) { return light; }
int settings_screen(void) { return screen; }

void settings_set_volume(int v)
{
    volume = clamp(v, 0, 100);
}

void settings_set_light(int percent)
{
    light = clamp(percent, 0, 100);
    led_show(led_rgb);  // apply the new brightness to whatever is showing
}

void settings_set_screen(int percent)
{
    screen = clamp(percent, SCREEN_MIN, 100);
    bsp_lcd_brightness_set(screen);
}

void led_show(uint32_t rgb)
{
    led_rgb = rgb;
    // Perceived brightness is far from linear, so square the setting: 10% is
    // a gentle glow rather than a tenth of a searchlight.
    uint32_t scale = (uint32_t)light * light;  // 0 to 10000
    uint8_t r = ((rgb >> 16) & 0xFF) * scale / 10000;
    uint8_t g = ((rgb >> 8) & 0xFF) * scale / 10000;
    uint8_t b = (rgb & 0xFF) * scale / 10000;
    if (rgb && light && r == 0 && g == 0 && b == 0) {
        // Very dim colours round to off. Keep at least one step of the brightest channel.
        uint8_t mx = LV_MAX(LV_MAX((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF), rgb & 0xFF);
        r = ((rgb >> 16) & 0xFF) == mx;
        g = ((rgb >> 8) & 0xFF) == mx;
        b = (rgb & 0xFF) == mx;
    }
    bsp_rgb_set(r, g, b);
}
