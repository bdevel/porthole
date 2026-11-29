// Animal Pairs: a memory game. Tap a tile to turn it over, or turn the knob to
// choose one and click. Find all the pairs in as few tries as you can. Hold to
// go back to the list. The rules are in pairs.c.

#include <stdio.h>
#include "esp_log.h"
#include "esp_random.h"
#include "sensecap-watcher.h"
#include "app.h"
#include "apps.h"
#include "games.h"
#include "pairs.h"
#include "settings.h"

static const char *TAG = "pairs";

#define COLUMNS   (4)
#define TILE      (66)
#define GAP       (7)
#define MISS_MS   (1100)   // how long a miss stays face up
#define DONE_MS   (1800)   // time to see the finished board

#define BACK      lv_color_hex(0x00695C)
#define PAW       lv_color_hex(0x4DB6AC)
#define FACE_UP   lv_color_hex(0xFFF3D6)
#define FOUND     lv_color_hex(0x9CCC9F)
#define CURSOR    lv_color_hex(0xFFCA28)
#define DARK      lv_color_hex(0x2B211C)

typedef enum { CAT, RABBIT, BEAR, PANDA, FROG, PIG, CHICK, KOALA } animal_t;

static pairs_t p;
static lv_obj_t *tiles[PAIRS_TILES], *count, *panel;
static lv_timer_t *later;  // turns a miss back, or shows the result
static int cursor;

const pairs_t *game_pairs_state(void)
{
    return &p;
}

/* ---------- drawing ---------- */

// An ellipse in the middle of the tile plus x, y, half as wide as rx and tall as ry.
typedef struct {
    lv_draw_ctx_t *ctx;
    int cx, cy;
} pen_t;

static void blob(const pen_t *pen, int x, int y, int rx, int ry, lv_color_t color)
{
    lv_draw_rect_dsc_t r;
    lv_draw_rect_dsc_init(&r);
    r.bg_color = color;
    r.bg_opa = LV_OPA_COVER;
    r.radius = LV_RADIUS_CIRCLE;
    lv_area_t a = { pen->cx + x - rx, pen->cy + y - ry, pen->cx + x + rx, pen->cy + y + ry };
    lv_draw_rect(pen->ctx, &r, &a);
}

// The same on both sides of the face.
static void both(const pen_t *pen, int x, int y, int rx, int ry, lv_color_t color)
{
    blob(pen, -x, y, rx, ry, color);
    blob(pen, x, y, rx, ry, color);
}

static void triangle(const pen_t *pen, int x1, int y1, int x2, int y2, int x3, int y3, lv_color_t color)
{
    lv_draw_rect_dsc_t r;
    lv_draw_rect_dsc_init(&r);
    r.bg_color = color;
    r.bg_opa = LV_OPA_COVER;
    lv_point_t pts[3] = {
        { pen->cx + x1, pen->cy + y1 }, { pen->cx + x2, pen->cy + y2 }, { pen->cx + x3, pen->cy + y3 },
    };
    lv_draw_polygon(pen->ctx, &r, pts, 3);
}

static void draw_animal(const pen_t *pen, animal_t animal)
{
    lv_color_t white = lv_color_white(), pink = lv_color_hex(0xF48FB1);
    switch (animal) {
    case CAT: {
        lv_color_t fur = lv_color_hex(0xFB8C00);
        for (int s = -1; s <= 1; s += 2) {
            triangle(pen, s * 22, -26, s * 4, -12, s * 22, 2, fur);
            triangle(pen, s * 19, -20, s * 10, -12, s * 19, -6, pink);
        }
        blob(pen, 0, 4, 23, 20, fur);
        both(pen, 9, 0, 3, 5, DARK);
        both(pen, 5, 12, 6, 5, white);
        blob(pen, 0, 8, 3, 2, pink);
        break;
    }
    case RABBIT: {
        lv_color_t fur = lv_color_hex(0xB0A8B9);
        both(pen, 9, -16, 6, 14, fur);
        both(pen, 9, -15, 3, 10, pink);
        blob(pen, 0, 9, 20, 18, fur);
        both(pen, 8, 5, 3, 3, DARK);
        both(pen, 4, 16, 5, 4, white);
        blob(pen, 0, 12, 3, 2, pink);
        break;
    }
    case BEAR: {
        lv_color_t fur = lv_color_hex(0x795548), light = lv_color_hex(0xD7B899);
        both(pen, 17, -15, 9, 9, fur);
        both(pen, 17, -15, 5, 5, light);
        blob(pen, 0, 4, 23, 21, fur);
        both(pen, 9, -2, 3, 3, DARK);
        blob(pen, 0, 11, 11, 9, light);
        blob(pen, 0, 7, 5, 3, DARK);
        break;
    }
    case PANDA:
        both(pen, 18, -16, 8, 8, DARK);
        blob(pen, 0, 4, 24, 21, DARK);  // an outline, as the face is nearly the tile's colour
        blob(pen, 0, 4, 22, 19, white);
        both(pen, 10, 0, 6, 8, DARK);
        both(pen, 9, 0, 2, 2, white);
        blob(pen, 0, 11, 4, 3, DARK);
        break;
    case FROG: {
        lv_color_t skin = lv_color_hex(0x43A047);
        both(pen, 13, -13, 10, 10, skin);
        blob(pen, 0, 6, 25, 18, skin);
        both(pen, 13, -14, 7, 7, white);
        both(pen, 13, -14, 3, 4, DARK);
        blob(pen, 0, 12, 15, 3, lv_color_hex(0x1B5E20));
        both(pen, 3, 3, 1, 1, DARK);
        break;
    }
    case PIG: {
        lv_color_t skin = lv_color_hex(0xF8A5B8), deep = lv_color_hex(0xE57390);
        for (int s = -1; s <= 1; s += 2) {
            triangle(pen, s * 24, -24, s * 4, -14, s * 20, 0, deep);
        }
        blob(pen, 0, 4, 23, 21, skin);
        both(pen, 10, -3, 3, 3, DARK);
        blob(pen, 0, 10, 11, 8, deep);
        both(pen, 4, 10, 2, 3, DARK);
        break;
    }
    case CHICK: {
        lv_color_t down = lv_color_hex(0xFFD600);
        both(pen, 3, -20, 3, 7, down);
        blob(pen, 0, 3, 22, 22, down);
        both(pen, 9, -2, 3, 4, DARK);
        both(pen, 15, 8, 4, 3, lv_color_hex(0xFFAB40));
        triangle(pen, -7, 5, 7, 5, 0, 15, lv_color_hex(0xF4511E));
        break;
    }
    case KOALA: {
        lv_color_t fur = lv_color_hex(0x78909C), light = lv_color_hex(0xCFD8DC);
        both(pen, 20, -8, 11, 12, fur);
        both(pen, 20, -8, 6, 7, light);
        blob(pen, 0, 5, 20, 20, fur);
        both(pen, 9, 0, 3, 3, DARK);
        blob(pen, 0, 8, 5, 9, DARK);
        break;
    }
    }
}

static void tile_draw_cb(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    lv_area_t a;
    lv_obj_get_coords(lv_event_get_target(e), &a);
    pen_t pen = { lv_event_get_draw_ctx(e), (a.x1 + a.x2) / 2, (a.y1 + a.y2) / 2 };
    if (p.up[i]) {
        draw_animal(&pen, (animal_t)p.animal[i]);
        return;
    }
    blob(&pen, 0, 9, 12, 10, PAW);  // a paw print
    both(&pen, 6, -13, 4, 6, PAW);
    both(&pen, 17, -4, 4, 6, PAW);
}

static void draw(void)
{
    for (int i = 0; i < PAIRS_TILES; i++) {
        lv_obj_set_style_bg_color(tiles[i], p.found[i] ? FOUND : (p.up[i] ? FACE_UP : BACK), 0);
        lv_obj_set_style_outline_opa(tiles[i], i == cursor && p.pairs_left ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
        lv_obj_invalidate(tiles[i]);
    }
    lv_label_set_text_fmt(count, "%d %s", p.tries, p.tries == 1 ? "try" : "tries");
}

/* ---------- playing ---------- */

static void cancel_later(void)
{
    if (later) {
        lv_timer_del(later);
        later = NULL;
    }
}

static void do_later(lv_timer_cb_t cb, int ms)
{
    cancel_later();
    later = lv_timer_create(cb, ms, NULL);
    lv_timer_set_repeat_count(later, 1);  // it then deletes itself
}

static void hide_cb(lv_timer_t *t)
{
    later = NULL;
    pairs_hide(&p);
    draw();
}

static void result_cb(lv_timer_t *t)
{
    later = NULL;
    int best = settings_pairs_best();
    bool record = best == 0 || p.tries < best;
    if (record) {
        settings_set_pairs_best(p.tries);
        settings_save();
    }
    ESP_LOGI(TAG, "Found them all in %d tries, best %d", p.tries, settings_pairs_best());
    lv_label_set_text_fmt(panel, "%s\n%d tries\nBest %d\n\nClick to play again\nHold for the list",
                          record ? "New best!" : "All found!", p.tries, settings_pairs_best());
    lv_obj_clear_flag(panel, LV_OBJ_FLAG_HIDDEN);
}

static void new_game(void)
{
    cancel_later();
    pairs_start(&p, esp_random());
    cursor = 0;
    lv_obj_add_flag(panel, LV_OBJ_FLAG_HIDDEN);
    draw();
}

static void pick(int tile)
{
    if (p.pairs_left == 0) {
        return;
    }
    cancel_later();
    cursor = tile;
    switch (pairs_pick(&p, tile)) {
    case PAIRS_MISS:
        do_later(hide_cb, MISS_MS);
        break;
    case PAIRS_MATCH:
        cursor = pairs_next(&p, cursor, 1);
        sounds_play_named("Notification");
        break;
    case PAIRS_DONE:
        sounds_play_named("Success");
        do_later(result_cb, DONE_MS);
        break;
    default:
        break;
    }
    draw();
}

static void touch_cb(lv_event_t *e)
{
    if (lv_obj_has_flag(panel, LV_OBJ_FLAG_HIDDEN)) {
        pick((int)(intptr_t)lv_event_get_user_data(e));
    }
}

static void panel_touch_cb(lv_event_t *e)
{
    new_game();
}

static void start(lv_obj_t *parent)
{
    later = NULL;
    const int size = COLUMNS * TILE + (COLUMNS - 1) * GAP, left = (DRV_LCD_H_RES - size) / 2, top = (DRV_LCD_V_RES - size) / 2;
    for (int i = 0; i < PAIRS_TILES; i++) {
        lv_obj_t *t = lv_obj_create(parent);
        lv_obj_remove_style_all(t);
        lv_obj_set_size(t, TILE, TILE);
        lv_obj_set_pos(t, left + i % COLUMNS * (TILE + GAP), top + i / COLUMNS * (TILE + GAP));
        lv_obj_set_style_radius(t, 14, 0);
        lv_obj_set_style_bg_opa(t, LV_OPA_COVER, 0);
        lv_obj_set_style_outline_color(t, CURSOR, 0);
        lv_obj_set_style_outline_width(t, 3, 0);
        lv_obj_clear_flag(t, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_flag(t, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(t, tile_draw_cb, LV_EVENT_DRAW_MAIN_END, (void *)(intptr_t)i);
        lv_obj_add_event_cb(t, touch_cb, LV_EVENT_PRESSED, (void *)(intptr_t)i);
        tiles[i] = t;
    }
    count = lv_label_create(parent);
    lv_obj_set_style_text_font(count, FONT_BODY, 0);
    lv_obj_set_style_text_color(count, COLOR_DIM, 0);
    lv_obj_align(count, LV_ALIGN_TOP_MID, 0, 22);

    panel = lv_label_create(parent);
    lv_obj_set_style_text_font(panel, FONT_BODY, 0);
    lv_obj_set_style_text_align(panel, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_bg_color(panel, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(panel, LV_OPA_80, 0);
    lv_obj_set_style_radius(panel, 24, 0);
    lv_obj_set_style_pad_all(panel, 22, 0);
    lv_obj_center(panel);
    lv_obj_add_flag(panel, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(panel, panel_touch_cb, LV_EVENT_CLICKED, NULL);
    new_game();
}

static void stop(void)
{
    cancel_later();
}

static bool on_input(input_event_t ev)
{
    if (ev == INPUT_LONG_PRESS) {
        return false;
    }
    if (p.pairs_left == 0) {
        if (ev == INPUT_CLICK && !lv_obj_has_flag(panel, LV_OBJ_FLAG_HIDDEN)) {
            new_game();
        }
    } else if (ev == INPUT_ROTATE_RIGHT || ev == INPUT_ROTATE_LEFT) {
        cursor = pairs_next(&p, cursor, ev == INPUT_ROTATE_RIGHT ? 1 : -1);
        draw();
    } else if (ev == INPUT_CLICK) {
        pick(cursor);
    }
    return true;
}

static void best(char *buf, size_t n)
{
    if (settings_pairs_best() > 0) {
        snprintf(buf, n, "Best %d tries", settings_pairs_best());
    }
}

const game_t game_pairs = {
    .name = "Animal Pairs",
    .about = "Find the matching animals",
    .icon = ICON_PAW,
    .color = 0x4DB6AC,
    .best = best,
    .start = start,
    .stop = stop,
    .on_input = on_input,
};
