#include <stdio.h>
#include "esp_log.h"
#include "esp_timer.h"
#include "sensecap-watcher.h"
#include "alarm.h"
#include "app.h"
#include "apps.h"
#include "countdown.h"
#include "radio.h"
#include "settings.h"
#include "screen.h"

static const char *TAG = "screen";

#define OFF_AFTER_MS  (60 * 1000)
#define CHECK_MS      (250)
#define PRESS_US      (1500000)   // longer than a hold takes to be noticed
#define POWER_OFF_MS  (5 * 60 * 1000)
#define WARN_MS       (20 * 1000)

// Everything here runs on the LVGL task.
static bool off;
static int off_after_ms = OFF_AFTER_MS;
static int64_t press_until_us;    // the press that woke it is ignored until it ends, or until then
static int power_off_ms = POWER_OFF_MS;
static bool testing_power, test_powered_off;
static lv_obj_t *warning, *warning_count;  // "Turning off", while it counts down
static uint32_t kept_on_ms;       // lv_tick_get() when something last kept it on

bool screen_is_off(void)
{
    return off;
}

void screen_test_wait(int ms)
{
    off_after_ms = ms ? ms : OFF_AFTER_MS;
}

void screen_test_power(int ms)
{
    lvgl_port_lock(0);
    power_off_ms = ms ? ms : POWER_OFF_MS;
    testing_power = ms != 0;
    lvgl_port_unlock();
}

bool screen_test_powered_off(void)
{
    lvgl_port_lock(0);
    bool was = test_powered_off;
    test_powered_off = false;
    lvgl_port_unlock();
    return was;
}

// A message, a question, hold to talk, the timer or the alarm.
static bool is_covered(void)
{
    return lv_obj_get_child_cnt(lv_layer_top()) > 0 || lv_obj_get_child_cnt(lv_layer_sys()) > (warning != NULL);
}

static bool keeps_power(void)
{
    const app_t *app = app_manager_active();
    return (!testing_power && power_on_usb()) || app == &app_clock || radio_playing() || is_covered() ||
           countdown_running() || countdown_ringing() || alarm_ringing() || alarm_snoozed_until() != 0 ||
           recorder_busy() || sounds_playing() || input_is_pressed() || (app == &app_books && books_reading());
}

static void hide_warning(void)
{
    if (warning) {
        ESP_LOGI(TAG, "Staying on");
        lv_obj_del(warning);
        warning = warning_count = NULL;
    }
}

static void show_warning(int seconds)
{
    if (warning == NULL) {
        ESP_LOGI(TAG, "Turning off soon");
        warning = lv_obj_create(lv_layer_sys());
        lv_obj_remove_style_all(warning);
        lv_obj_set_size(warning, LV_PCT(100), LV_PCT(100));
        lv_obj_set_style_bg_color(warning, COLOR_BG, 0);
        lv_obj_set_style_bg_opa(warning, LV_OPA_COVER, 0);
        lv_obj_add_flag(warning, LV_OBJ_FLAG_CLICKABLE);  // a touch only cancels it

        lv_obj_t *title = lv_label_create(warning);
        lv_label_set_text(title, "Turning off");
        lv_obj_set_style_text_font(title, FONT_TITLE, 0);
        lv_obj_set_style_text_color(title, COLOR_TEXT, 0);
        lv_obj_align(title, LV_ALIGN_CENTER, 0, -80);

        warning_count = lv_label_create(warning);
        lv_obj_set_style_text_font(warning_count, &font_48, 0);
        lv_obj_set_style_text_color(warning_count, COLOR_AMBER, 0);
        lv_obj_align(warning_count, LV_ALIGN_CENTER, 0, -10);

        lv_obj_t *hint = lv_label_create(warning);
        lv_label_set_text(hint, "Touch or turn the knob\nto keep it on");
        lv_obj_set_style_text_font(hint, FONT_BODY, 0);
        lv_obj_set_style_text_color(hint, COLOR_DIM, 0);
        lv_obj_set_style_text_align(hint, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_align(hint, LV_ALIGN_CENTER, 0, 70);
    }
    char buf[8];
    snprintf(buf, sizeof(buf), "%d", seconds);
    lv_label_set_text(warning_count, buf);
}

static void power_off(void)
{
    if (warning) {
        lv_obj_del(warning);
        warning = warning_count = NULL;
    }
    if (testing_power) {
        ESP_LOGI(TAG, "Would power off now (test)");
        test_powered_off = true;
        lv_disp_trig_activity(NULL);
        return;
    }
    ESP_LOGI(TAG, "Powering off after %d minutes without use", power_off_ms / 60000);
    app_manager_go_home();  // so the open app saves what it has
    bsp_lcd_brightness_set(0);
    led_show(0);
    bsp_system_shutdown();
    // Only reached if power came back in the meantime.
    lv_disp_trig_activity(NULL);
    clock_apply_brightness();
}

static void check_power(uint32_t idle_ms)
{
    if (keeps_power()) {
        kept_on_ms = lv_tick_get();
    }
    // A fresh five minutes after whatever kept it on ends.
    uint32_t kept = lv_tick_elaps(kept_on_ms);
    idle_ms = idle_ms < kept ? idle_ms : kept;
    if (idle_ms < (uint32_t)(power_off_ms - WARN_MS)) {
        hide_warning();
    } else if (idle_ms >= (uint32_t)power_off_ms) {
        power_off();
    } else {
        show_warning((power_off_ms - idle_ms + 999) / 1000);
    }
}

static bool may_be_off(void)
{
    const app_t *app = app_manager_active();
    return radio_playing() && !is_covered() && (app == NULL || app == &app_radio);
}

static void wake(void)
{
    ESP_LOGI(TAG, "On");
    off = false;
    lv_disp_trig_activity(NULL);  // another whole minute, whatever woke it
    clock_apply_brightness();     // leaves it alone while the alarm or the timer rings
}

static void check_cb(lv_timer_t *t)
{
    // Touches count as activity by themselves, and app_manager.c adds the knob.
    uint32_t idle_ms = lv_disp_get_inactive_time(NULL);
    check_power(idle_ms);
    bool idle = idle_ms >= (uint32_t)off_after_ms;
    if (off && !(may_be_off() && idle)) {
        wake();
    } else if (!off && may_be_off() && idle) {
        ESP_LOGI(TAG, "Off");
        off = true;
        bsp_lcd_brightness_set(0);
    }
}

static bool input_hook(input_event_t ev)
{
    if (warning) {
        // It only cancels turning off, so a click does not also open something.
        hide_warning();
        lv_disp_trig_activity(NULL);
        press_until_us = ev == INPUT_PRESS_DOWN ? esp_timer_get_time() + PRESS_US : 0;
        return true;
    }
    if (off) {
        wake();
        if (is_covered()) {
            return false;  // it is for what has just appeared
        }
        press_until_us = ev == INPUT_PRESS_DOWN ? esp_timer_get_time() + PRESS_US : 0;
        return true;
    }
    if (press_until_us == 0 || ev == INPUT_ROTATE_LEFT || ev == INPUT_ROTATE_RIGHT) {
        return false;
    }
    if (esp_timer_get_time() > press_until_us || is_covered()) {
        press_until_us = 0;
        return false;
    }
    // Ignore the rest of the press that woke it, up to what it turns out to be.
    if (ev == INPUT_CLICK || ev == INPUT_DOUBLE_CLICK || ev == INPUT_LONG_PRESS) {
        press_until_us = 0;
    }
    return true;
}

void screen_init(void)
{
    lvgl_port_lock(0);
    app_manager_add_input_hook(input_hook);
    lv_timer_create(check_cb, CHECK_MS, NULL);
    lvgl_port_unlock();
}
