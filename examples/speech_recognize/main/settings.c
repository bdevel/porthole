#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_log.h"
#include "esp_timer.h"
#include "sensecap-watcher.h"
#include "apps.h"
#include "settings.h"

static const char *TAG = "settings";

#define PATH "/sdcard/settings.txt"

static int volume = 75;
static int light = 10;     // the LED is very bright at full power
static int screen = 100;
static uint32_t led_rgb;   // what led_show() was last asked to show
static char listener[160];
static int64_t listener_seen_us = -1;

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
                screen = clamp(atoi(val), 10, 100);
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
    fprintf(f, "volume=%d\nlight=%d\nscreen=%d\nlistener=%s\n", volume, light, screen, listener);
    fclose(f);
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
    screen = clamp(percent, 10, 100);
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
