#pragma once

#include <stdbool.h>
#include "lvgl.h"
#include "icons.h"

// Knob input, delivered to the active app on the LVGL task (LVGL is locked).
typedef enum {
    INPUT_ROTATE_LEFT,   // counter-clockwise
    INPUT_ROTATE_RIGHT,  // clockwise
    INPUT_PRESS_DOWN,
    INPUT_PRESS_UP,
    INPUT_CLICK,         // a single click, sent once the double click window has passed
    INPUT_DOUBLE_CLICK,  // returns to the home screen, see app_manager_keep_double_click()
    INPUT_LONG_PRESS,    // held for about a second (the press still ends with PRESS_UP)
} input_event_t;

typedef struct {
    const char *name;
    icon_t icon;
    uint32_t color;  // 0xRRGGBB, a plain number so apps can be const
    // Build the app's screen under parent. Called each time the app opens.
    void (*enter)(lv_obj_t *parent);
    // Stop any work. The screen is deleted after this returns.
    void (*leave)(void);
    void (*on_input)(input_event_t ev);
    // Optional: a count shown next to the name on the home screen.
    int (*badge)(void);
} app_t;

// Starts the knob, the home screen and the app list. Call after bsp_lvgl_init().
void app_manager_start(const app_t *const *apps, int count);

// True while the knob is held down. Safe from any task.
bool input_is_pressed(void);

// Opens an app by its index in the list, as if it were picked on the home screen.
void app_manager_open(int index);
void app_manager_go_home(void);

// Sends a knob event as if the knob had been used. For self tests.
void app_manager_inject(input_event_t ev);

// The calls below must be made with LVGL locked (or from the LVGL task).

// Every knob event goes to the hooks first, in the order they were added. A
// hook returns true to keep the event from everything after it.
void app_manager_add_input_hook(bool (*hook)(input_event_t ev));
// While this is on, a double click goes to the open app instead of to the home
// screen. Only for while pressing twice quickly is part of something, and there
// must be another way out. It turns itself off when another screen opens.
void app_manager_keep_double_click(bool keep);
// Opens app if it is not already open.
void app_manager_show(const app_t *app);
// The open app, or NULL on the home screen.
const app_t *app_manager_active(void);
// The time, if it is known, the battery and the Wi-Fi, such as
// "3:42 PM  (battery) 85%  (Wi-Fi)". There is a cross after the Wi-Fi if it is
// not connected, and no Wi-Fi if it is not set up.
void app_status_text(char *buf, size_t n);
// A label that shows that and keeps itself up to date. One at a time.
lv_obj_t *app_status_create(lv_obj_t *parent);
// Redraws the home screen, for example after a badge count changed.
void app_manager_refresh_home(void);

// The colours every screen uses.
#define COLOR_BG     lv_color_black()
#define COLOR_TEXT   lv_color_hex(0xEEEEEE)
#define COLOR_DIM    lv_color_hex(0x9E9E9E)
#define COLOR_TRACK  lv_color_hex(0x262626)
#define COLOR_RED    lv_color_hex(0xE53935)
#define COLOR_GREEN  lv_color_hex(0x43A047)
#define COLOR_BLUE   lv_color_hex(0x1E88E5)
#define COLOR_AMBER  lv_color_hex(0xFFB300)

#define EXIT_HINT    "Double click to exit"  // goes with the other hints in each app

// Montserrat, with accented letters and curly punctuation. Set up by
// fonts_init(), which must run before anything is drawn.
extern lv_font_t font_body, font_title, font_36, font_48;
void fonts_init(void);
#define FONT_TITLE (&font_title)   // 28 px
#define FONT_BODY  (&font_body)    // 20 px
