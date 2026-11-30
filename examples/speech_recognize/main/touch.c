#include "esp_timer.h"
#include "sensecap-watcher.h"
#include "touch.h"

// The touch chip only answers with a position when it has a new one. The
// driver takes "nothing new" for "finger lifted", which broke every stroke into
// dots. In a drawing of 900 of these gaps, nearly all were under 30 ms and real
// lifts were over 120 ms, so a lift only counts after this long.
#define LIFT_US (60000)

static void (*driver_read)(lv_indev_drv_t *drv, lv_indev_data_t *data);

static volatile bool testing;
static lv_point_t test_point;

void touch_test_press(int x, int y)
{
    test_point = (lv_point_t){ x, y };
    testing = true;
}

void touch_test_lift(void)
{
    testing = false;
}

static void steady_read(lv_indev_drv_t *drv, lv_indev_data_t *data)
{
    if (testing) {
        data->state = LV_INDEV_STATE_PRESSED;
        data->point = test_point;
        return;
    }
    static lv_point_t last;
    static int64_t last_us;
    static bool down;
    driver_read(drv, data);
    int64_t now = esp_timer_get_time();
    if (data->state == LV_INDEV_STATE_PRESSED) {
        down = true;
        last = data->point;
        last_us = now;
    } else if (down && now - last_us < LIFT_US) {
        data->state = LV_INDEV_STATE_PRESSED;
        data->point = last;
    } else {
        down = false;
    }
}

static lv_indev_t *touchscreen(void)
{
    for (lv_indev_t *i = lv_indev_get_next(NULL); i; i = lv_indev_get_next(i)) {
        if (lv_indev_get_type(i) == LV_INDEV_TYPE_POINTER) {
            return i;
        }
    }
    return NULL;
}

void touch_init(void)
{
    lvgl_port_lock(0);
    lv_indev_t *t = touchscreen();
    if (t && driver_read == NULL) {
        driver_read = t->driver->read_cb;
        t->driver->read_cb = steady_read;
    }
    lvgl_port_unlock();
}

void touch_set_period(int ms)
{
    lv_indev_t *t = touchscreen();
    if (t && t->driver->read_timer) {
        lv_timer_set_period(t->driver->read_timer, ms);
    }
}
