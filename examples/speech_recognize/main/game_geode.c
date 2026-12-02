// Geode: fill caves with falling clusters of crystals. Rows that are full
// shatter, and all the crystals settle, which can fill more. Enough rows break
// through to the next cave. It is meant to be calm, so nothing speeds up and
// there is no way to lose. The rules are in geode.c.
//
//   knob    turn to move, press to rotate, hold for a moment to fall faster,
//           keep holding to pause
//   screen  drag left or right to move, tap to rotate, swipe down to drop,
//           swipe up to pause
//
// Two quick presses rotate twice here, and only go home while its menu is open.

#include <math.h>
#include <stdio.h>
#include <string.h>
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "sensecap-watcher.h"
#include "app.h"
#include "apps.h"
#include "games.h"
#include "geode.h"
#include "settings.h"

static const char *TAG = "geode";

#define W             (DRV_LCD_H_RES)
#define H             (DRV_LCD_V_RES)
#define CELL          (20)
#define LEFT          ((W - GEODE_COLS * CELL) / 2)
#define TOP           ((H - GEODE_ROWS * CELL) / 2)
#define RIM           (15)        // how thick the crystals round the cave are
#define RIM_FADE      (11)        // and how far they fade into the dark
#define FACET         (11)        // the size of the crystals in the rock
#define NEXT_X        (358)       // the middle of the next cluster
#define NEXT_Y        (190)
#define NEXT_SIZE     (GEODE_BOX * CELL)
#define SIDE_X        (-155)      // the middle of the numbers on the left, from the middle of the screen

#define MAX_STEP_S    (0.06f)     // a slow frame slows the game down instead of jumping
#define FAST_US       (200000)    // a press this long makes it fall faster instead of rotating
#define PAUSE_US      (2000000)   // and this long pauses
#define KEEP_US       (700000)    // double clicks this soon after the game stops were meant to rotate
#define DRAG_PX       (20)        // for each column
#define SWIPE_PX      (45)
#define TAP_PX        (14)

// What a cell can show besides a crystal's color.
enum { SHOW_BEAM = 100, SHOW_FLASH, SHOW_SPARK /* and the 3 after it */, SHOW_NOTHING = 254 };

// The air is one color that the screen can show exactly. It has too few dark
// shades to fade from one to another without stripes.
static const struct {
    const char *name;
    uint32_t rock, air;
} caves[GEODE_CAVES] = {
    { "Amethyst", 0x7A4BC0, 0x100818 }, { "Emerald", 0x1F8A57, 0x001408 }, { "Amber", 0xC07E2C, 0x180C00 },
    { "Sapphire", 0x3568C8, 0x000C20 }, { "Ruby", 0xB8364F, 0x180408 }, { "Moonstone", 0x8494AE, 0x080C10 },
};

// The spark, then the crystals.
static const uint32_t colors[GEODE_COLORS + 1] = {
    0, 0xFFF3B0, 0x29B6F6, 0xF0407F, 0xFFCA28, 0x5CC466, 0xB267E6, 0xFF7A45, 0x26D3C8, 0xF2F4F8,
};

typedef enum { PLAYING, PAUSED, THROUGH } state_t;

typedef struct {
    lv_color_t color[GEODE_COLORS + 1][CELL][CELL];
    bool solid[GEODE_COLORS + 1][CELL][CELL];
} gems_t;

static geode_t g;
static state_t state;
static lv_color_t *pixels;   // the whole screen, under the labels
static gems_t *gems;
static lv_img_dsc_t picture;
static lv_obj_t *field, *score_label, *cave_label, *rows_label;
static lv_timer_t *timer;
static uint8_t shown[GEODE_ROWS][GEODE_COLS];
static int next_shown, score_shown, cave_shown, rows_shown;
static int64_t last_us, stopped_us;

static bool pressing, hurried;    // the knob, and whether this press made it fall faster
static int64_t press_us;
static bool touching, touch_used;
static lv_point_t touch_from;
static int touch_cols;

geode_t *game_geode_state(void)
{
    return &g;
}

/* ---------- drawing ---------- */

// level is a percentage: 0 is black, 100 is the color and 200 is white.
static lv_color_t shade(uint32_t rgb, int level)
{
    int c[3] = { (rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF };
    level = LV_CLAMP(0, level, 200);
    for (int i = 0; i < 3; i++) {
        c[i] = level <= 100 ? c[i] * level / 100 : c[i] + (255 - c[i]) * (level - 100) / 100;
    }
    return lv_color_make(c[0], c[1], c[2]);
}

// Crystals cut in three ways and lit from the top left, seen from above.
static void cut_gems(void)
{
    static const int facets[8] = { 66, 50, 46, 58, 92, 128, 142, 98 };  // clockwise from the right
    for (int c = 1; c <= GEODE_COLORS; c++) {
        for (int y = 0; y < CELL; y++) {
            for (int x = 0; x < CELL; x++) {
                float fx = (x - (CELL - 1) / 2.0f) / (CELL / 2.0f), fy = (y - (CELL - 1) / 2.0f) / (CELL / 2.0f);
                float a = fabsf(fx), b = fabsf(fy), r;  // r is 1 at the edge
                switch (c % 3) {
                case 0:  r = fmaxf(fmaxf(a, b), (a + b) / 1.45f); break;        // eight sides
                case 1:  r = sqrtf(fx * fx + fy * fy); break;                   // round
                default: r = fmaxf(b, (a + b * 0.55f) / 1.04f); break;          // six sides
                }
                gems->solid[c][y][x] = r < 0.97f;
                int facet = (int)((atan2f(fy, fx) + 6.2832f) / 0.7854f + 0.5f) % 8;
                int level = r < 0.48f ? 118 : facets[facet];
                if (r > 0.80f) {
                    level -= 24;  // a darker edge, so that crystals stand apart
                }
                if ((x == 5 && (y == 4 || y == 5)) || (x == 6 && y == 4)) {
                    level = 185;  // a glint
                }
                gems->color[c][y][x] = shade(colors[c], level);
            }
        }
    }
}

static bool is_open(int x, int y)
{
    int col = x - LEFT, row = y - TOP;
    return col >= 0 && row >= 0 && col < GEODE_COLS * CELL && row < GEODE_ROWS * CELL &&
           g.cells[row / CELL][col / CELL] != GEODE_ROCK;
}

// Rock made of small crystals, which are bright where they meet the cave.
static lv_color_t rock_at(int x, int y, int level)
{
    int u = x % FACET, v = y % FACET, tile = x / FACET + y / FACET * 64;
    bool half = game_hash(tile) & 1 ? u > v : u + v > FACET;
    int light = 34 + (int)(game_hash(tile * 2 + half + 5000) % 58);
    if (is_open(x - 2, y) || is_open(x + 2, y) || is_open(x, y - 2) || is_open(x, y + 2)) {
        light += 62;
    } else if (game_hash(x * 7919 + y) % 500 == 0) {
        light = 180;  // it glitters
    }
    return shade(caves[(g.cave - 1) % GEODE_CAVES].rock, light * level / 100);
}

static lv_color_t air(void)
{
    return lv_color_hex(caves[(g.cave - 1) % GEODE_CAVES].air);
}

static void paint_cave(void)
{
    int64_t t0 = esp_timer_get_time();
    const int right = LEFT + GEODE_COLS * CELL, bottom = TOP + GEODE_ROWS * CELL;
    for (int y = 0; y < H; y++) {
        for (int x = 0; x < W; x++) {
            lv_color_t c = lv_color_black();
            if (is_open(x, y)) {
                c = air();
            } else {
                int dx = LV_MAX(LV_MAX(LEFT - x, x - right + 1), 0), dy = LV_MAX(LV_MAX(TOP - y, y - bottom + 1), 0);
                int d = LV_MAX(dx, dy) + LV_MIN(dx, dy) / 2;  // near enough, and quick
                if (d < RIM + RIM_FADE) {
                    c = rock_at(x, y, d < RIM ? 100 : (RIM + RIM_FADE - d) * 100 / RIM_FADE);
                }
            }
            pixels[y * W + x] = c;
        }
    }
    memset(shown, 0, sizeof(shown));  // open cells are empty, and rock is already drawn
    for (int row = 0; row < GEODE_ROWS; row++) {
        for (int col = 0; col < GEODE_COLS; col++) {
            if (g.cells[row][col] == GEODE_ROCK) {
                shown[row][col] = GEODE_ROCK;
            }
        }
    }
    next_shown = -1;
    lv_obj_invalidate(field);
    ESP_LOGI(TAG, "Drew cave %d in %d ms", g.cave, (int)((esp_timer_get_time() - t0) / 1000));
}

// Draws a crystal, or whatever else a cell shows, over what is behind it.
static void paint_at(int left, int top, uint8_t what, lv_color_t behind)
{
    for (int y = 0; y < CELL; y++) {
        for (int x = 0; x < CELL; x++) {
            lv_color_t c = behind;
            if (what >= SHOW_SPARK && what < SHOW_SPARK + 4) {
                // A star with four points, which twinkles.
                float fx = fabsf(x - (CELL - 1) / 2.0f) / (CELL / 2.0f), fy = fabsf(y - (CELL - 1) / 2.0f) / (CELL / 2.0f);
                static const float sizes[4] = { 1.0f, 0.86f, 0.72f, 0.86f };
                float size = sizes[what - SHOW_SPARK];
                float glow = fmaxf(1.1f - (sqrtf(fx) + sqrtf(fy)) / size, 0) * 2.6f + fmaxf(0.55f - (fx * fx + fy * fy), 0);
                c = lv_color_mix(lv_color_hex(colors[GEODE_SPARK]), behind, (uint8_t)(fminf(glow, 1) * 255));
            } else if (what == SHOW_FLASH) {
                c = gems->solid[3][y][x] ? lv_color_white() : behind;
            } else if (what >= 1 && what <= GEODE_COLORS && gems->solid[what][y][x]) {
                c = gems->color[what][y][x];
            }
            pixels[(top + y) * W + left + x] = c;
        }
    }
}

static uint8_t spark_look(void)
{
    return SHOW_SPARK + (uint8_t)(esp_timer_get_time() / 110000 % 4);
}

static void show_next(void)
{
    bool spark = g.next.color == GEODE_SPARK;
    int look = g.clusters * 256 + (spark ? spark_look() : 0);
    if (look == next_shown) {
        return;
    }
    next_shown = look;
    const int left = NEXT_X - NEXT_SIZE / 2, top = NEXT_Y - NEXT_SIZE / 2;
    for (int y = top; y < top + NEXT_SIZE; y++) {
        for (int x = left; x < left + NEXT_SIZE; x++) {
            pixels[y * W + x] = lv_color_black();
        }
    }
    lv_area_t a = { left, top, left + NEXT_SIZE - 1, top + NEXT_SIZE - 1 };
    lv_obj_invalidate_area(field, &a);

    int8_t x[GEODE_MOST], y[GEODE_MOST];
    int n = geode_shape(&g.next, 0, x, y), min_x = 9, max_x = 0, min_y = 9, max_y = 0;
    for (int i = 0; i < n; i++) {
        min_x = LV_MIN(min_x, x[i]);
        max_x = LV_MAX(max_x, x[i]);
        min_y = LV_MIN(min_y, y[i]);
        max_y = LV_MAX(max_y, y[i]);
    }
    for (int i = 0; i < n; i++) {  // in the middle, whatever its shape
        paint_at(NEXT_X - (max_x - min_x + 1) * CELL / 2 + (x[i] - min_x) * CELL,
                 NEXT_Y - (max_y - min_y + 1) * CELL / 2 + (y[i] - min_y) * CELL,
                 spark ? spark_look() : g.next.color, lv_color_black());
    }
}

static void show_number(lv_obj_t *label, int *was, int now)
{
    if (*was != now) {
        *was = now;
        lv_label_set_text_fmt(label, "%d", now);
    }
}

// Draws only the cells that have changed.
static void show(void)
{
    uint8_t want[GEODE_ROWS][GEODE_COLS];
    memcpy(want, g.cells, sizeof(want));
    if (g.state == GEODE_SHATTER && (int)(g.state_s * 14) % 2 == 0) {
        for (int row = 0; row < GEODE_ROWS; row++) {
            for (int col = 0; col < GEODE_COLS; col++) {
                want[row][col] = g.marked[row][col] ? SHOW_FLASH : want[row][col];
            }
        }
    }
    for (int row = 0; row < GEODE_ROWS; row++) {
        for (int col = 0; col < GEODE_COLS; col++) {
            want[row][col] = want[row][col] == GEODE_SPARK ? spark_look() : want[row][col];
        }
    }
    if (g.state == GEODE_FALLING) {
        int8_t x[GEODE_MOST], y[GEODE_MOST];
        int n = geode_shape(&g.now, g.turn, x, y), down = geode_landing(&g);
        for (int i = 0; i < n; i++) {  // a faint beam of light, to where it will land
            for (int row = g.y + y[i]; row <= g.y + y[i] + down; row++) {
                want[row][g.x + x[i]] = SHOW_BEAM;
            }
        }
        for (int i = 0; i < n; i++) {
            want[g.y + y[i]][g.x + x[i]] = g.now.color == GEODE_SPARK ? spark_look() : g.now.color;
        }
    }
    // One area for each column that changed. LVGL redraws the whole screen if
    // there are more than 32, and moving the beam changes more cells than that.
    for (int col = 0; col < GEODE_COLS; col++) {
        int first = -1, last = 0;
        for (int row = 0; row < GEODE_ROWS; row++) {
            if (want[row][col] != shown[row][col] && want[row][col] != GEODE_ROCK) {
                first = first < 0 ? row : first;
                last = row;
                shown[row][col] = want[row][col];
                lv_color_t behind = air();
                if (want[row][col] == SHOW_BEAM) {
                    behind = lv_color_mix(lv_color_hex(caves[(g.cave - 1) % GEODE_CAVES].rock), behind, 60);
                }
                paint_at(LEFT + col * CELL, TOP + row * CELL, want[row][col], behind);
            }
        }
        if (first >= 0) {
            lv_area_t a = { LEFT + col * CELL, TOP + first * CELL, LEFT + (col + 1) * CELL - 1,
                            TOP + (last + 1) * CELL - 1 };
            lv_obj_invalidate_area(field, &a);
        }
    }
    show_next();
    show_number(score_label, &score_shown, g.score);
    show_number(cave_label, &cave_shown, g.cave);
    show_number(rows_label, &rows_shown, LV_MAX(g.rows_left, 0));
}

/* ---------- playing ---------- */

static const char *cave_name(int cave)
{
    return caves[(cave - 1) % GEODE_CAVES].name;
}

static void save_best(void)
{
    if (g.score > settings_geode_best()) {
        settings_set_geode_best(g.score);
        settings_save();
    }
}

static void set_state(state_t s)
{
    state = s;
    pressing = hurried = touching = false;
    geode_fast(&g, false);
    if (s == PLAYING) {
        // Pressing twice quickly is part of playing, so it must not go home.
        // frame_cb() allows it again a moment after the game stops.
        app_manager_keep_double_click(true);
        last_us = esp_timer_get_time();
        return;
    }
    stopped_us = esp_timer_get_time();
    save_best();  // there is no end, so whenever it stops
    if (s == PAUSED) {
        game_menu("Play", "Paused");
    } else {
        game_menu("Next cave", "You broke through!\n+%d\n\nNext is %s", g.cave_bonus, cave_name(g.cave + 1));
        ESP_LOGI(TAG, "Through cave %d, score %d, best %d", g.cave, g.score, settings_geode_best());
    }
}

static void open_cave(void)
{
    paint_cave();
    show();
    set_state(PLAYING);
}

static void new_game(void)
{
    geode_start(&g, esp_random());
    open_cave();
}

static void go_on(void)
{
    if (state == THROUGH) {
        geode_next_cave(&g);
        open_cave();
    } else {
        set_state(PLAYING);
    }
}

static void handle(int events)
{
    if (events & GEODE_SHATTERED) {
        sounds_play_named("Crystal");
    } else if (events & GEODE_SPARKED) {
        sounds_play_named("Spark");
    } else if (events & GEODE_GAVE_WAY) {
        sounds_play_named("Settle");
    }
    if (events & GEODE_FOUND) {
        sounds_play_named("Success");
        set_state(THROUGH);
    }
}

static void frame_cb(lv_timer_t *t)
{
    int64_t now = esp_timer_get_time();
    if (state != PLAYING) {
        if (now - stopped_us > KEEP_US) {
            app_manager_keep_double_click(false);
        }
        return;
    }
    if (game_covered()) {
        set_state(PAUSED);
        return;
    }
    if (pressing && !hurried && now - press_us > FAST_US) {
        hurried = true;
        geode_fast(&g, true);
    }
    if (pressing && now - press_us > PAUSE_US) {
        set_state(PAUSED);
        return;
    }
    float dt = LV_MIN((now - last_us) / 1e6f, MAX_STEP_S);
    last_us = now;
    int events = geode_step(&g, dt);
    show();
    handle(events);
}

static void touch_cb(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    lv_indev_t *indev = lv_indev_get_act();
    if (indev == NULL) {
        return;
    }
    lv_point_t p;
    lv_indev_get_point(indev, &p);
    if (code == LV_EVENT_PRESSED) {
        touching = true;
        touch_used = false;
        touch_from = p;
        touch_cols = 0;
        return;
    }
    if (!touching) {
        return;  // the game stopped or started during this touch
    }
    int dx = p.x - touch_from.x, dy = p.y - touch_from.y;
    if (code == LV_EVENT_PRESSING) {
        if (state == PLAYING && (touch_used || LV_ABS(dx) > LV_ABS(dy))) {
            for (int want = dx / DRAG_PX; touch_cols != want;) {
                int by = want > touch_cols ? 1 : -1;
                geode_move(&g, by);
                touch_cols += by;
                touch_used = true;
            }
        }
        return;
    }
    touching = false;
    if (code != LV_EVENT_RELEASED || touch_used) {
        return;
    }
    bool tap = LV_ABS(dx) < TAP_PX && LV_ABS(dy) < TAP_PX;
    if (state != PLAYING) {
        return;
    }
    if (dy > SWIPE_PX) {
        geode_drop(&g);
    } else if (dy < -SWIPE_PX) {
        set_state(PAUSED);
    } else if (tap) {
        geode_rotate(&g);
    }
}

static lv_obj_t *text(lv_obj_t *parent, const lv_font_t *font, lv_color_t color, int x, int y, const char *s)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, color, 0);
    lv_label_set_text(l, s);
    lv_obj_align(l, LV_ALIGN_CENTER, x, y);
    return l;
}

static void start(lv_obj_t *parent)
{
    state = PAUSED;
    timer = NULL;
    pixels = heap_caps_malloc(W * H * sizeof(lv_color_t), MALLOC_CAP_SPIRAM);
    gems = heap_caps_malloc(sizeof(gems_t), MALLOC_CAP_SPIRAM);
    if (pixels == NULL || gems == NULL) {
        game_menu(NULL, "Not enough memory");
        return;
    }
    cut_gems();
    picture = (lv_img_dsc_t){ .header.cf = LV_IMG_CF_TRUE_COLOR, .header.w = W, .header.h = H,
                              .data_size = W * H * sizeof(lv_color_t), .data = (const uint8_t *)pixels };
    lv_img_cache_invalidate_src(&picture);
    field = lv_img_create(parent);
    lv_img_set_src(field, &picture);
    lv_obj_set_pos(field, 0, 0);
    lv_obj_add_flag(field, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_PRESS_LOCK);
    lv_obj_clear_flag(field, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_SCROLL_CHAIN | LV_OBJ_FLAG_GESTURE_BUBBLE);
    lv_obj_add_event_cb(field, touch_cb, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(field, touch_cb, LV_EVENT_PRESSING, NULL);
    lv_obj_add_event_cb(field, touch_cb, LV_EVENT_RELEASED, NULL);
    lv_obj_add_event_cb(field, touch_cb, LV_EVENT_PRESS_LOST, NULL);

    text(parent, LV_FONT_DEFAULT, COLOR_DIM, SIDE_X, -86, "Score");
    score_label = text(parent, FONT_BODY, COLOR_TEXT, SIDE_X, -66, "");
    text(parent, LV_FONT_DEFAULT, COLOR_DIM, SIDE_X, -24, "Cave");
    cave_label = text(parent, FONT_TITLE, COLOR_TEXT, SIDE_X, 0, "");
    text(parent, LV_FONT_DEFAULT, COLOR_DIM, SIDE_X, 46, "Rows left");
    rows_label = text(parent, FONT_TITLE, COLOR_TEXT, SIDE_X, 70, "");
    text(parent, LV_FONT_DEFAULT, COLOR_DIM, NEXT_X - W / 2, NEXT_Y - H / 2 - 44, "Next");
    score_shown = cave_shown = rows_shown = -1;


    new_game();
    timer = lv_timer_create(frame_cb, GAME_FRAME_MS, NULL);
}

static void stop(void)
{
    if (timer) {
        lv_timer_del(timer);
        save_best();
    }
    app_manager_keep_double_click(false);
    // The screen may still be drawn before the picture is deleted.
    if (pixels && gems) {
        lv_obj_del(field);
        lv_img_cache_invalidate_src(&picture);
    }
    heap_caps_free(pixels);
    heap_caps_free(gems);
    pixels = NULL;
    gems = NULL;
}

static void on_input(input_event_t ev)
{
    if (timer == NULL || state != PLAYING) {
        return;
    }
    if (ev == INPUT_ROTATE_RIGHT || ev == INPUT_ROTATE_LEFT) {
        geode_move(&g, ev == INPUT_ROTATE_RIGHT ? 1 : -1);
    } else if (ev == INPUT_PRESS_DOWN) {
        pressing = true;
        hurried = false;
        press_us = esp_timer_get_time();
    } else if (ev == INPUT_PRESS_UP && pressing) {
        pressing = false;
        geode_fast(&g, false);
        if (!hurried) {
            geode_rotate(&g);
        }
    }
}

static void best(char *buf, size_t n)
{
    if (settings_geode_best() > 0) {
        snprintf(buf, n, "Best %d", settings_geode_best());
    }
}

const game_t game_geode = {
    .name = "Geode",
    .about = "A calm game of falling crystals",
    .how = "Turn to move, press to rotate.\nHold to fall faster.\nKeep holding to pause.\n"
           "Or drag, tap and swipe down.\nThere is no way to lose.",
    .icon = ICON_GEM,
    .color = 0xB267E6,
    .best = best,
    .start = start,
    .stop = stop,
    .on_input = on_input,
    .go_on = go_on,
};
