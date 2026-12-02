// Draw: finger painting, and a way to see how good the touchscreen is. The top
// line shows where it sees your finger and how many new positions a second it
// reports while you move.
//
//   touch to draw, turn for brush size, click for the next colour,
//   hold for a menu (Save to Photos, Clear, Cancel)

#include <stdio.h>
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "sensecap-watcher.h"
#include "app.h"
#include "apps.h"
#include "jpeg_util.h"
#include "menu.h"
#include "touch.h"

static const char *TAG = "draw";

#define W          (DRV_LCD_H_RES)
#define H          (DRV_LCD_V_RES)
#define QUALITY    (90)
#define FAST_MS    (10)   // how often to read the touchscreen while drawing

static const struct {
    uint32_t rgb;
    const char *name;
} colors[] = {
    { 0xFFFFFF, "White" }, { 0xFF1744, "Red" }, { 0xFF9100, "Orange" }, { 0xFFEA00, "Yellow" },
    { 0x00E676, "Green" }, { 0x2979FF, "Blue" }, { 0xD500F9, "Purple" }, { 0x000000, "Eraser" },
};
#define COLOR_COUNT ((int)(sizeof(colors) / sizeof(colors[0])))

static lv_color_t *pixels;  // kept, so the drawing is still there next time
static lv_img_dsc_t dsc;
static lv_obj_t *screen, *img, *info, *hint;

enum { SAVE, CLEAR, CANCEL, MENU_COUNT };
static const char *const menu_items[MENU_COUNT] = { "Save to Photos", "Clear", "Cancel" };
static int color, brush = 6;

/* Touch statistics */
static bool down;
static lv_point_t last;
static int points, strokes;       // new positions in this stroke, and strokes so far
static int64_t stroke_start_us, last_point_us, longest_gap_us;

static void dot(int cx, int cy, lv_color_t c)
{
    for (int y = LV_MAX(cy - brush, 0); y <= LV_MIN(cy + brush, H - 1); y++) {
        for (int x = LV_MAX(cx - brush, 0); x <= LV_MIN(cx + brush, W - 1); x++) {
            if ((x - cx) * (x - cx) + (y - cy) * (y - cy) <= brush * brush) {
                pixels[y * W + x] = c;
            }
        }
    }
}

// A line of dots close enough together to look solid.
static void line(lv_point_t a, lv_point_t b)
{
    int dx = b.x - a.x, dy = b.y - a.y;
    int steps = LV_MAX(LV_MAX(LV_ABS(dx), LV_ABS(dy)) / LV_MAX(brush / 2, 1), 1);
    lv_color_t c = lv_color_hex(colors[color].rgb);
    for (int i = 0; i <= steps; i++) {
        dot(a.x + dx * i / steps, a.y + dy * i / steps, c);
    }
    lv_area_t area = { LV_MIN(a.x, b.x) - brush, LV_MIN(a.y, b.y) - brush,
                       LV_MAX(a.x, b.x) + brush, LV_MAX(a.y, b.y) + brush };
    lv_obj_invalidate_area(img, &area);
}

static int rate(void)
{
    int64_t us = last_point_us - stroke_start_us;
    return points > 1 && us > 0 ? (int)((points - 1) * 1000000LL / us) : 0;
}

static void touch_cb(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    lv_indev_t *indev = lv_indev_get_act();
    if (indev == NULL) {
        return;
    }
    int64_t now = esp_timer_get_time();
    lv_point_t p;
    lv_indev_get_point(indev, &p);

    if (code == LV_EVENT_PRESSED && menu_is_open()) {
        return;  // down stays false, so the rest of this touch does nothing too
    } else if (code == LV_EVENT_PRESSED) {
        lv_obj_add_flag(hint, LV_OBJ_FLAG_HIDDEN);
        down = true;
        points = 1;
        stroke_start_us = last_point_us = now;
        longest_gap_us = 0;
        last = p;
        line(p, p);
    } else if (code == LV_EVENT_PRESSING && down && (p.x != last.x || p.y != last.y)) {
        points++;
        longest_gap_us = LV_MAX(longest_gap_us, now - last_point_us);
        last_point_us = now;
        line(last, p);
        last = p;
    } else if ((code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) && down) {
        down = false;
        strokes++;
        ESP_LOGI(TAG, "Stroke %d: %d points in %d ms, %d a second, longest gap %d ms", strokes, points,
                 (int)((now - stroke_start_us) / 1000), rate(), (int)(longest_gap_us / 1000));
    } else {
        return;
    }
    lv_obj_set_style_text_color(info, COLOR_TEXT, 0);
    lv_label_set_text_fmt(info, "%d, %d\n%d a second", (int)p.x, (int)p.y, rate());
}

static void show_brush(void)
{
    bool eraser = colors[color].rgb == 0;
    lv_obj_set_style_text_color(info, eraser ? COLOR_DIM : lv_color_hex(colors[color].rgb), 0);
    lv_label_set_text_fmt(info, "%s\nsize %d", colors[color].name, brush);
}

static void save(void)
{
    char name[PHOTO_NAME_LEN];
    size_t len = 0;
    int64_t t0 = esp_timer_get_time();
    uint8_t *jpg = sdcard_ok ? jpeg_encode_rgb565((const uint8_t *)pixels, W, H, QUALITY, &len) : NULL;
    int encode_ms = (int)((esp_timer_get_time() - t0) / 1000);
    bool ok = jpg && photos_save(jpg, len, name);
    heap_caps_free(jpg);
    ESP_LOGI(TAG, "Save %s: %d ms to encode, %d ms in all", ok ? "worked" : "FAILED", encode_ms,
             (int)((esp_timer_get_time() - t0) / 1000));
    lv_obj_set_style_text_color(info, ok ? COLOR_GREEN : COLOR_RED, 0);
    if (ok) {
        lv_label_set_text_fmt(info, "Saved\n%s", name);
    } else {
        lv_label_set_text(info, sdcard_ok ? "Could not\nsave" : "No SD card");
    }
}

static void enter(lv_obj_t *scr)
{
    screen = scr;
    info = lv_label_create(scr);
    if (pixels == NULL) {
        pixels = heap_caps_calloc(W * H, sizeof(lv_color_t), MALLOC_CAP_SPIRAM);  // black
    }
    if (pixels == NULL) {
        lv_label_set_text(info, "Out of memory");
        lv_obj_center(info);
        return;
    }
    dsc = (lv_img_dsc_t){ .header.cf = LV_IMG_CF_TRUE_COLOR, .header.w = W, .header.h = H,
                          .data_size = W * H * sizeof(lv_color_t), .data = (const uint8_t *)pixels };
    img = lv_img_create(scr);
    lv_img_set_src(img, &dsc);
    lv_obj_set_pos(img, 0, 0);
    lv_obj_add_flag(img, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_PRESS_LOCK);
    lv_obj_clear_flag(img, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_SCROLL_CHAIN | LV_OBJ_FLAG_GESTURE_BUBBLE);
    lv_obj_add_event_cb(img, touch_cb, LV_EVENT_ALL, NULL);

    lv_obj_move_foreground(info);
    lv_obj_set_style_text_align(info, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(info, LV_ALIGN_TOP_MID, 0, 18);
    hint = lv_label_create(scr);
    lv_obj_set_style_text_align(hint, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(hint, FONT_BODY, 0);
    lv_obj_set_style_text_color(hint, COLOR_DIM, 0);
    lv_label_set_text(hint, "Touch to draw\nTurn for size, click for colour\nHold to save or clear\n" EXIT_HINT);
    lv_obj_center(hint);
    down = false;
    strokes = 0;
    show_brush();
    touch_set_period(FAST_MS);
}

static void leave(void)
{
    touch_set_period(TOUCH_NORMAL_MS);
}

static void on_input(input_event_t ev)
{
    if (pixels == NULL) {
        return;
    }
    if (menu_is_open()) {
        int picked = menu_input(ev);
        if (picked == SAVE) {
            save();
        } else if (picked == CLEAR) {
            memset(pixels, 0, W * H * sizeof(lv_color_t));
            lv_obj_invalidate(img);
        }
        return;
    }
    if (ev == INPUT_ROTATE_RIGHT || ev == INPUT_ROTATE_LEFT) {
        brush = LV_CLAMP(1, brush + (ev == INPUT_ROTATE_RIGHT ? 1 : -1), 40);
        show_brush();
    } else if (ev == INPUT_CLICK) {
        color = (color + 1) % COLOR_COUNT;
        show_brush();
    } else if (ev == INPUT_LONG_PRESS) {
        down = false;  // if a finger is still drawing, it stops here
        menu_open(screen, "Drawing", menu_items, MENU_COUNT, SAVE, CLEAR);
    }
}

const app_t app_draw = {
    .name = "Draw",
    .icon = ICON_DRAW,
    .color = 0x00E676,
    .enter = enter,
    .leave = leave,
    .on_input = on_input,
};
