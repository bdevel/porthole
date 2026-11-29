#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "esp_log.h"
#include "iot_button.h"
#include "iot_knob.h"
#include "sensecap-watcher.h"
#include "app.h"

static const char *TAG = "apps";

static const app_t *const *apps;
static int app_count;
static int selected;
static const app_t *active;  // NULL on the home screen

static QueueHandle_t input_q;
static bool (*input_hook)(input_event_t ev);
static volatile bool pressed;

// Home screen widgets
static lv_obj_t *home_icon, *home_prev, *home_next, *home_name, *home_dots;

/* ---------- input ---------- */

static void post(input_event_t ev)
{
    xQueueSend(input_q, &ev, 0);
}

static void on_press_down(void *h, void *d) { pressed = true; post(INPUT_PRESS_DOWN); }
static void on_press_up(void *h, void *d)   { pressed = false; post(INPUT_PRESS_UP); }
static void on_click(void *h, void *d)      { post(INPUT_CLICK); }
static void on_double(void *h, void *d)     { post(INPUT_DOUBLE_CLICK); }
static void on_long(void *h, void *d)       { post(INPUT_LONG_PRESS); }
static void on_left(void *h, void *d)       { post(INPUT_ROTATE_LEFT); }
static void on_right(void *h, void *d)      { post(INPUT_ROTATE_RIGHT); }

bool input_is_pressed(void)
{
    return pressed;
}

static void input_init(void)
{
    input_q = xQueueCreate(16, sizeof(input_event_t));

    const button_config_t btn_cfg = {
        .type = BUTTON_TYPE_CUSTOM,
        .long_press_time = 1000,
        .short_press_time = 250,  // also the double click window
        .custom_button_config = {
            .active_level = 0,
            .button_custom_init = bsp_knob_btn_init,
            .button_custom_deinit = bsp_knob_btn_deinit,
            .button_custom_get_key_value = bsp_knob_btn_get_key_value,
        },
    };
    button_handle_t btn = iot_button_create(&btn_cfg);
    iot_button_register_cb(btn, BUTTON_PRESS_DOWN, on_press_down, NULL);
    iot_button_register_cb(btn, BUTTON_PRESS_UP, on_press_up, NULL);
    iot_button_register_cb(btn, BUTTON_SINGLE_CLICK, on_click, NULL);
    iot_button_register_cb(btn, BUTTON_DOUBLE_CLICK, on_double, NULL);
    iot_button_register_cb(btn, BUTTON_LONG_PRESS_START, on_long, NULL);

    const knob_config_t knob_cfg = {
        .default_direction = 0,
        .gpio_encoder_a = BSP_KNOB_A,
        .gpio_encoder_b = BSP_KNOB_B,
    };
    knob_handle_t knob = iot_knob_create(&knob_cfg);
    iot_knob_register_cb(knob, KNOB_LEFT, on_left, NULL);
    iot_knob_register_cb(knob, KNOB_RIGHT, on_right, NULL);
}

/* ---------- home screen ---------- */

static void home_refresh(void)
{
    const app_t *cur = apps[selected];
    const app_t *prev = apps[(selected + app_count - 1) % app_count];
    const app_t *next = apps[(selected + 1) % app_count];
    icon_obj_set(home_icon, cur->icon, lv_color_hex(cur->color), 100);
    icon_obj_set(home_prev, prev->icon, COLOR_DIM, 100);
    icon_obj_set(home_next, next->icon, COLOR_DIM, 100);
    int badge = cur->badge ? cur->badge() : 0;
    if (badge > 0) {
        lv_label_set_text_fmt(home_name, "%s (%d)", cur->name, badge);
    } else {
        lv_label_set_text(home_name, cur->name);
    }

    char dots[32] = "";
    for (int i = 0; i < app_count && i < 8; i++) {
        strcat(dots, i == selected ? LV_SYMBOL_BULLET " " : "- ");
    }
    lv_label_set_text(home_dots, dots);
}

static lv_obj_t *new_screen(void)
{
    lv_obj_t *scr = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(scr, COLOR_BG, 0);
    lv_obj_set_style_text_color(scr, COLOR_TEXT, 0);
    lv_obj_clear_flag(scr, LV_OBJ_FLAG_SCROLLABLE);
    return scr;
}

static void show_screen(lv_obj_t *scr)
{
    lv_obj_t *old = lv_scr_act();
    lv_scr_load(scr);
    if (old && old != scr) {
        lv_obj_del(old);
    }
}

static void go_home(void)
{
    if (active && active->leave) {
        active->leave();
    }
    active = NULL;

    lv_obj_t *scr = new_screen();

    lv_obj_t *title = lv_label_create(scr);
    lv_label_set_text(title, "Watcher");
    lv_obj_set_style_text_color(title, COLOR_DIM, 0);
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 50);

    home_icon = icon_obj_create(scr, 170, ICON_STOP, COLOR_TEXT);
    lv_obj_align(home_icon, LV_ALIGN_CENTER, 0, -25);
    home_prev = icon_obj_create(scr, 70, ICON_STOP, COLOR_DIM);
    lv_obj_align(home_prev, LV_ALIGN_CENTER, -150, -25);
    home_next = icon_obj_create(scr, 70, ICON_STOP, COLOR_DIM);
    lv_obj_align(home_next, LV_ALIGN_CENTER, 150, -25);

    home_name = lv_label_create(scr);
    lv_obj_set_style_text_font(home_name, FONT_TITLE, 0);
    lv_obj_align(home_name, LV_ALIGN_CENTER, 0, 90);

    home_dots = lv_label_create(scr);
    lv_obj_set_style_text_color(home_dots, COLOR_DIM, 0);
    lv_obj_align(home_dots, LV_ALIGN_CENTER, 0, 130);

    lv_obj_t *hint = lv_label_create(scr);
    lv_label_set_text(hint, "Turn to choose, click to open");
    lv_obj_set_style_text_color(hint, COLOR_DIM, 0);
    lv_obj_align(hint, LV_ALIGN_BOTTOM_MID, 0, -50);

    show_screen(scr);
    home_refresh();
}

static void open_app(const app_t *app)
{
    if (active && active->leave) {
        active->leave();
    }
    ESP_LOGI(TAG, "Opening %s", app->name);
    lv_obj_t *scr = new_screen();
    active = app;
    app->enter(scr);
    show_screen(scr);
}

static void home_input(input_event_t ev)
{
    switch (ev) {
    case INPUT_ROTATE_LEFT:
        selected = (selected + app_count - 1) % app_count;
        home_refresh();
        break;
    case INPUT_ROTATE_RIGHT:
        selected = (selected + 1) % app_count;
        home_refresh();
        break;
    case INPUT_CLICK:
        open_app(apps[selected]);
        break;
    default:
        break;
    }
}

// Runs on the LVGL task, so apps can touch LVGL objects without locking.
static void dispatch_cb(lv_timer_t *t)
{
    input_event_t ev;
    while (xQueueReceive(input_q, &ev, 0) == pdTRUE) {
        if (input_hook && input_hook(ev)) {
            continue;  // an overlay such as a question took it
        }
        if (active == NULL) {
            home_input(ev);
        } else if (ev == INPUT_DOUBLE_CLICK) {
            ESP_LOGI(TAG, "Back to home");
            go_home();
        } else if (active->on_input) {
            active->on_input(ev);
        }
    }
}

void app_manager_start(const app_t *const *list, int count)
{
    apps = list;
    app_count = count;
    input_init();

    lvgl_port_lock(0);
    go_home();
    lv_timer_create(dispatch_cb, 20, NULL);
    lvgl_port_unlock();
}

void app_manager_open(int index)
{
    if (index < 0 || index >= app_count) {
        return;
    }
    lvgl_port_lock(0);
    selected = index;
    open_app(apps[index]);
    lvgl_port_unlock();
}

void app_manager_go_home(void)
{
    lvgl_port_lock(0);
    go_home();
    lvgl_port_unlock();
}

void app_manager_inject(input_event_t ev)
{
    if (ev == INPUT_PRESS_DOWN) {
        pressed = true;  // so a test can hold the knob, as the recorder needs
    } else if (ev == INPUT_PRESS_UP) {
        pressed = false;
    }
    post(ev);
}

void app_manager_set_input_hook(bool (*hook)(input_event_t ev))
{
    input_hook = hook;
}

void app_manager_show(const app_t *app)
{
    for (int i = 0; i < app_count; i++) {
        if (apps[i] == app) {
            selected = i;
        }
    }
    if (active != app) {
        open_app(app);
    }
}

const app_t *app_manager_active(void)
{
    return active;
}

void app_manager_refresh_home(void)
{
    if (active == NULL && home_name) {
        home_refresh();
    }
}
