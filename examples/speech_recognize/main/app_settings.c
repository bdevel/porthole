// Settings: turn to choose a row. For volume, light and screen brightness, click
// to edit, turn to change it, and click again to save it to the SD card. Restart
// and Power off ask for a second click to confirm.

#include <stdio.h>
#include <string.h>
#include "esp_system.h"
#include "esp_log.h"
#include "sensecap-watcher.h"
#include "app.h"
#include "apps.h"
#include "net.h"
#include "gemini.h"
#include "settings.h"

static const char *TAG = "settings";

#define ROWS (5)  // rows on screen, the selected one in the middle

typedef enum { S_VOLUME, S_LIGHT, S_SCREEN, S_TALK, S_VOICE, S_WIFI, S_BATTERY, S_RESTART, S_POWER, S_COUNT } item_t;

static const char *names[S_COUNT] = {
    "Volume", "Light", "Screen", "Talk to", "Voice", "Wi-Fi", "Battery", "Restart", "Power off",
};
#define VOLUME_STEP (5)
#define HEAR_MS     (350)  // plays the new volume once it has stopped changing
static const int lights[] = { 0, 5, 10, 25, 50, 100 };
static const int screens[] = { 5, 10, 20, 40, 60, 80, 100 };

static int sel;
static bool editing;                // turning changes the value instead of the row
static item_t confirming = S_COUNT;  // Restart or Power off waiting for a second click
static const char *notice;          // a one off message in place of a value
static lv_obj_t *row_box[ROWS], *row_name[ROWS], *row_value[ROWS], *hint;
static lv_timer_t *refresh_timer, *preview_timer, *hear_timer;

bool power_on_usb(void)
{
    return bsp_exp_io_get_level(BSP_PWR_VBUS_IN_DET) == 0;  // as the factory firmware reads it
}

static void value_of(item_t it, char *buf, size_t n)
{
    if (it == confirming) {
        snprintf(buf, n, "Click to confirm");
        return;
    }
    if (notice && it == (item_t)sel) {
        snprintf(buf, n, "%s", notice);
        return;
    }
    switch (it) {
    case S_VOLUME:  snprintf(buf, n, "%d", settings_volume()); break;
    case S_LIGHT:   settings_light() ? snprintf(buf, n, "%d%%", settings_light()) : snprintf(buf, n, "Off"); break;
    case S_SCREEN:  snprintf(buf, n, "%d%%", settings_screen()); break;
    case S_TALK:
        snprintf(buf, n, "%s", !gemini_has_key() ? "Your Mac" : (settings_voice_mac() ? "Your Mac" : "Gemini"));
        break;
    case S_VOICE:
        snprintf(buf, n, "%s", settings_voice_female() ? "Female" : "Male");
        break;
    case S_WIFI:
        if (!net_configured()) {
            snprintf(buf, n, "Click to set up");
        } else if (net_connected()) {
            char ssid[33];
            net_ssid(ssid, sizeof(ssid));
            snprintf(buf, n, "%s", ssid);
        } else {
            snprintf(buf, n, "Connecting");
        }
        break;
    case S_BATTERY:
        snprintf(buf, n, "%d%%%s", bsp_battery_get_percent(), power_on_usb() ? ", on USB" : "");
        break;
    default:        buf[0] = '\0'; break;
    }
}

static void draw(void)
{
    for (int r = 0; r < ROWS; r++) {
        int i = sel - ROWS / 2 + r;
        bool on = i == sel;
        if (i < 0 || i >= S_COUNT) {
            lv_obj_add_flag(row_box[r], LV_OBJ_FLAG_HIDDEN);
            continue;
        }
        lv_obj_clear_flag(row_box[r], LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_style_bg_opa(row_box[r], on ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
        lv_obj_set_style_bg_color(row_box[r], on && editing ? COLOR_AMBER : COLOR_TEXT, 0);
        lv_color_t fg = on ? lv_color_black() : COLOR_TEXT;
        lv_obj_set_style_text_color(row_name[r], fg, 0);
        lv_obj_set_style_text_color(row_value[r], on ? lv_color_black() : COLOR_DIM, 0);
        lv_label_set_text(row_name[r], names[i]);
        char v[40];
        value_of(i, v, sizeof(v));
        if (on && editing) {
            lv_label_set_text_fmt(row_value[r], LV_SYMBOL_LEFT "  %s  " LV_SYMBOL_RIGHT, v);
        } else {
            lv_label_set_text(row_value[r], v);
        }
    }
    lv_label_set_text(hint, editing ? "Turn to change, click to save\n" EXIT_HINT
                            : sel <= S_SCREEN ? "Turn to choose, click to edit\n" EXIT_HINT
                            : sel >= S_RESTART ? "Turn to choose, click to select\n" EXIT_HINT
                            : sel == S_WIFI ? "Turn to choose, click for networks\n" EXIT_HINT
                            : sel == S_TALK || sel == S_VOICE ? "Turn to choose, click to change\n" EXIT_HINT
                                             : "Turn to choose\n" EXIT_HINT);
}

// The next value up or down, or the same one at the end. The value may be
// between two steps.
static int step_in(const int *steps, int count, int current, int dir)
{
    for (int i = 0; i < count; i++) {
        int at = dir > 0 ? i : count - 1 - i;
        if (dir > 0 ? steps[at] > current : steps[at] < current) {
            return steps[at];
        }
    }
    return current;
}

static void preview_done(lv_timer_t *t)
{
    preview_timer = NULL;
    messages_refresh_light();  // back to what the messages want shown
}

static void hear_cb(lv_timer_t *t)
{
    hear_timer = NULL;
    sounds_play_named("Notification");
}

static void change(int dir)
{
    if (sel == S_VOLUME) {
        settings_set_volume(settings_volume() + dir * VOLUME_STEP);
        if (hear_timer) {
            lv_timer_reset(hear_timer);
        } else {
            hear_timer = lv_timer_create(hear_cb, HEAR_MS, NULL);
            lv_timer_set_repeat_count(hear_timer, 1);
        }
    } else if (sel == S_LIGHT) {
        settings_set_light(step_in(lights, sizeof(lights) / sizeof(lights[0]), settings_light(), dir));
        led_show(0xFFFFFF);  // see the new level for a moment
        if (preview_timer) {
            lv_timer_reset(preview_timer);
        } else {
            preview_timer = lv_timer_create(preview_done, 1500, NULL);
            lv_timer_set_repeat_count(preview_timer, 1);
        }
    } else if (sel == S_SCREEN) {
        settings_set_screen(step_in(screens, sizeof(screens) / sizeof(screens[0]), settings_screen(), dir));
    }
}

static void stop_editing(void)
{
    if (editing) {
        editing = false;
        settings_save();
    }
}

static void refresh_cb(lv_timer_t *t)
{
    draw();  // Wi-Fi and battery change on their own
}

static void enter(lv_obj_t *scr)
{
    sel = 0;
    editing = false;
    confirming = S_COUNT;
    notice = NULL;

    lv_obj_t *title = lv_label_create(scr);
    lv_label_set_text(title, "Settings");
    lv_obj_set_style_text_font(title, FONT_TITLE, 0);
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 40);

    for (int r = 0; r < ROWS; r++) {
        lv_obj_t *box = lv_obj_create(scr);
        lv_obj_remove_style_all(box);
        lv_obj_set_size(box, 310, 42);
        lv_obj_set_style_bg_color(box, COLOR_TEXT, 0);
        lv_obj_set_style_radius(box, 21, 0);
        lv_obj_set_style_pad_hor(box, 18, 0);
        lv_obj_clear_flag(box, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
        lv_obj_align(box, LV_ALIGN_CENTER, 0, (r - ROWS / 2) * 50 + 8);
        row_name[r] = lv_label_create(box);
        lv_obj_set_style_text_font(row_name[r], FONT_BODY, 0);
        lv_obj_align(row_name[r], LV_ALIGN_LEFT_MID, 0, 0);
        row_value[r] = lv_label_create(box);
        lv_obj_set_style_text_font(row_value[r], FONT_BODY, 0);
        lv_obj_align(row_value[r], LV_ALIGN_RIGHT_MID, 0, 0);
        row_box[r] = box;
    }

    hint = lv_label_create(scr);
    lv_obj_set_style_text_color(hint, COLOR_DIM, 0);
    lv_obj_set_style_text_align(hint, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(hint, LV_ALIGN_BOTTOM_MID, 0, -30);

    draw();
    refresh_timer = lv_timer_create(refresh_cb, 2000, NULL);
}

static void leave(void)
{
    stop_editing();  // leaving keeps the change too
    lv_timer_del(refresh_timer);
    if (hear_timer) {
        lv_timer_del(hear_timer);
        hear_timer = NULL;
    }
    if (preview_timer) {
        lv_timer_del(preview_timer);
        preview_timer = NULL;
        messages_refresh_light();
    }
}

static void on_input(input_event_t ev)
{
    if (ev == INPUT_ROTATE_RIGHT || ev == INPUT_ROTATE_LEFT) {
        int d = ev == INPUT_ROTATE_RIGHT ? 1 : -1;
        if (editing) {
            change(d);
        } else if (sel + d >= 0 && sel + d < S_COUNT) {
            sel += d;
        }
        confirming = S_COUNT;
        notice = NULL;
        draw();
        return;
    }
    if (ev != INPUT_CLICK) {
        return;
    }
    notice = NULL;
    switch (sel) {
    case S_VOLUME:
    case S_LIGHT:
    case S_SCREEN:
        if (editing) {
            stop_editing();
        } else {
            editing = true;
        }
        break;
    case S_WIFI:
        app_manager_show(&app_wifi);
        return;  // this screen is gone
    case S_VOICE:
        settings_set_voice_female(!settings_voice_female());
        settings_save();
        break;
    case S_TALK:
        if (!gemini_has_key()) {
            notice = "No key: make gemini";
        } else {
            settings_set_voice_mac(!settings_voice_mac());
            settings_save();
        }
        break;
    case S_RESTART:
        if (confirming != S_RESTART) {
            confirming = S_RESTART;
        } else {
            ESP_LOGI(TAG, "Restarting");
            esp_restart();
        }
        break;
    case S_POWER:
        if (confirming != S_POWER) {
            confirming = S_POWER;
        } else if (power_on_usb()) {
            // With USB connected the board keeps power whatever we do.
            confirming = S_COUNT;
            notice = "Unplug USB first";
        } else {
            ESP_LOGI(TAG, "Powering off");
            bsp_lcd_brightness_set(0);
            led_show(0);
            bsp_system_shutdown();
        }
        break;
    default:
        break;
    }
    draw();
}

const app_t app_settings = {
    .name = "Settings",
    .icon = ICON_GEAR,
    .color = 0x9E9E9E,
    .enter = enter,
    .leave = leave,
    .on_input = on_input,
};
