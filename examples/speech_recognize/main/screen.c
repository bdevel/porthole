#include "esp_log.h"
#include "esp_timer.h"
#include "sensecap-watcher.h"
#include "app.h"
#include "apps.h"
#include "radio.h"
#include "screen.h"

static const char *TAG = "screen";

#define OFF_AFTER_MS  (60 * 1000)
#define CHECK_MS      (250)
#define PRESS_US      (1500000)   // longer than a hold takes to be noticed

// Everything here runs on the LVGL task.
static bool off;
static int off_after_ms = OFF_AFTER_MS;
static int64_t press_until_us;    // the press that woke it is ignored until it ends, or until then

bool screen_is_off(void)
{
    return off;
}

void screen_test_wait(int ms)
{
    off_after_ms = ms ? ms : OFF_AFTER_MS;
}

// A message, a question, hold to talk, the timer or the alarm.
static bool is_covered(void)
{
    return lv_obj_get_child_cnt(lv_layer_top()) > 0 || lv_obj_get_child_cnt(lv_layer_sys()) > 0;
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
    bool idle = lv_disp_get_inactive_time(NULL) >= (uint32_t)off_after_ms;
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
