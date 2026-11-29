// Night Drive: a side scrolling road at night. Turn the knob to steer up and
// down, and stay clear of everything else. You have three cars. Passing
// something closely is worth a bonus. The dots round the bottom edge and the
// number above them show the speed. Click to pause. The rules are in drive.c.

#include <math.h>
#include <stdio.h>
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "sensecap-watcher.h"
#include "app.h"
#include "apps.h"
#include "drive.h"
#include "games.h"
#include "messages.h"
#include "settings.h"

static const char *TAG = "drive";

#define FRAME_MS      (16)
#define REST_MS       (2)       // left for other tasks every frame, as drawing could use a whole core
#define MAX_STEP_S    (0.06f)   // a slow frame slows the game down instead of jumping
#define CLOSE_SHOW_US (800000)
#define SKYLINE_Y     (DRIVE_ROAD_TOP - 8)
#define BUILDING_W    (46)

// The speed gauge: dots round the bottom edge of the screen.
#define DOTS          (21)
#define DOT_R         (195)      // from the middle of the screen
#define DOT_FROM_DEG  (138)      // lower left, going round to
#define DOT_TO_DEG    (42)       // lower right, where 90 is the bottom
#define GAUGE_MIN     (120.0f)   // the speed that lights no dots
#define MPH(speed)    ((int)((speed) / 4 + 0.5f))  // 100 at top speed

#define SKY        lv_color_hex(0x0B1030)
#define BUILDING   lv_color_hex(0x1E2750)
#define WINDOW     lv_color_hex(0xFFD54F)
#define MOON       lv_color_hex(0xF5F0D0)
#define KERB       lv_color_hex(0x8A90A0)
#define ROAD       lv_color_hex(0x23262E)
#define LANE       lv_color_hex(0xB8BDC8)
#define GROUND     lv_color_hex(0x10301E)
#define BUSH       lv_color_hex(0x1D5233)
#define GLASS      lv_color_hex(0x15202B)
#define TYRE       lv_color_hex(0x08090B)
#define HEADLIGHT  lv_color_hex(0xFFF59D)
#define TAILLIGHT  lv_color_hex(0xFF1744)
#define PLAYER     lv_color_hex(0x00E5FF)

static const uint32_t paint[6] = { 0xFF7043, 0xAB47BC, 0xFFCA28, 0x66BB6A, 0xECEFF1, 0x5C6BC0 };

typedef enum { PLAYING, PAUSED, OVER } state_t;

static drive_t d;
static state_t state;
static lv_obj_t *field, *score, *panel, *bonus, *mph;
static lv_point_t dots[DOTS];
static int mph_shown, city_shown;
static lv_timer_t *timer;
static int score_shown;
static int64_t last_us, close_us;

static int frames;             // drawn since the game started or was resumed, for the log
static int64_t frames_from_us, longest_us;

/* ---------- drawing ---------- */

static void box(lv_draw_ctx_t *ctx, int x, int y, int w, int h, int radius, lv_color_t color)
{
    lv_area_t a = { x, y, x + w - 1, y + h - 1 };
    if (a.y2 < ctx->clip_area->y1 || a.y1 > ctx->clip_area->y2) {
        return;  // LVGL draws the screen in strips, so most things are outside
    }
    lv_draw_rect_dsc_t r;
    lv_draw_rect_dsc_init(&r);
    r.bg_color = color;
    r.bg_opa = LV_OPA_COVER;
    r.radius = radius;
    lv_draw_rect(ctx, &r, &a);
}

// A car or truck from above, driving to the right. y is its middle.
static void draw_car(lv_draw_ctx_t *ctx, int x, int y, int w, int h, lv_color_t color, bool truck)
{
    int top = y - h / 2;
    for (int i = 0; i < 2; i++) {
        int wx = i ? x + w - 20 : x + 8;
        box(ctx, wx, top - 2, 12, h + 4, 2, TYRE);
    }
    if (truck) {
        box(ctx, x, top, w - 30, h, 3, color);                                           // trailer
        box(ctx, x + 6, top + 5, w - 42, h - 10, 0, lv_color_darken(color, LV_OPA_20));  // its roof
        box(ctx, x + w - 27, top + 2, 27, h - 4, 6, COLOR_TEXT);                         // cab
        box(ctx, x + w - 14, top + 6, 7, h - 12, 2, GLASS);
    } else {
        box(ctx, x, top, w, h, 8, color);
        box(ctx, x + 9, top + 4, 7, h - 8, 2, GLASS);       // back window
        box(ctx, x + 35, top + 4, 10, h - 8, 3, GLASS);     // windscreen
    }
    for (int i = 0; i < 2; i++) {
        int ly = i ? top + h - 8 : top + 3;
        box(ctx, x, ly, 3, 5, 0, TAILLIGHT);
        box(ctx, x + w - 4, ly, 4, 5, 0, HEADLIGHT);
    }
}

static void draw_thing(lv_draw_ctx_t *ctx, const drive_thing_t *t)
{
    int x = (int)t->x, y = (int)t->y, top = y - t->h / 2;
    switch (t->kind) {
    case THING_CAR:
    case THING_TRUCK:
        draw_car(ctx, x, y, t->w, t->h, lv_color_hex(paint[t->color]), t->kind == THING_TRUCK);
        break;
    case THING_CONE:
        box(ctx, x, top + t->h - 4, t->w, 4, 1, lv_color_hex(0xD84315));
        box(ctx, x + 3, top + 11, t->w - 6, 5, 0, lv_color_hex(0xFF6D00));
        box(ctx, x + 4, top + 6, t->w - 8, 5, 0, lv_color_white());
        box(ctx, x + 6, top, t->w - 12, 6, 2, lv_color_hex(0xFF6D00));
        break;
    case THING_BARRIER:
        for (int i = 0; i < 4; i++) {
            box(ctx, x, top + i * t->h / 4, t->w, t->h / 4, 0, i % 2 ? lv_color_white() : COLOR_RED);
        }
        break;
    default:  // a hole
        box(ctx, x, top, t->w, t->h, t->h / 2, lv_color_hex(0x4A4F5C));
        box(ctx, x + 3, top + 3, t->w - 6, t->h - 6, t->h / 2 - 3, lv_color_black());
        break;
    }
}

static uint32_t hash(uint32_t n)
{
    n = (n ^ 61) ^ (n >> 16);
    n *= 9;
    n ^= n >> 4;
    n *= 0x27D4EB2D;
    return n ^ (n >> 15);
}

// How far the city has moved. It is far away, so it moves slowly, and in steps
// of two pixels, so the sky only has to be drawn now and then.
static int city_x(int dist)
{
    return dist / 20 * 2;
}

static void draw_scenery(lv_draw_ctx_t *ctx, int dist)
{
    box(ctx, 0, 0, DRIVE_W, SKYLINE_Y, 0, SKY);
    box(ctx, 286, 44, 30, 30, LV_RADIUS_CIRCLE, MOON);
    for (int i = 0; i < 12; i++) {
        box(ctx, 70 + hash(i) % 280, 14 + hash(i + 50) % 60, 2, 2, 0, COLOR_DIM);  // stars
    }
    int far = city_x(dist);
    for (int n = far / BUILDING_W; n * BUILDING_W - far < DRIVE_W; n++) {
        uint32_t r = hash(n + 1000);
        int x = n * BUILDING_W - far, h = 18 + r % 34, w = BUILDING_W - 4 - (r >> 8) % 10;
        box(ctx, x, SKYLINE_Y - h, w, h, 0, BUILDING);
        for (int k = 0; k < 4; k++) {
            if (r >> (16 + k) & 1) {
                box(ctx, x + 6 + k % 2 * 16, SKYLINE_Y - h + 6 + k / 2 * 10, 4, 4, 0, WINDOW);
            }
        }
    }

    int road_h = DRIVE_ROAD_END - DRIVE_ROAD_TOP;
    box(ctx, 0, SKYLINE_Y, DRIVE_W, 8, 0, KERB);
    box(ctx, 0, DRIVE_ROAD_TOP, DRIVE_W, road_h, 0, ROAD);
    for (int lane = 1; lane < DRIVE_LANES; lane++) {
        for (int x = -(dist % 60); x < DRIVE_W; x += 60) {
            box(ctx, x, DRIVE_ROAD_TOP + lane * DRIVE_LANE_H - 1, 28, 3, 0, LANE);
        }
    }
    box(ctx, 0, DRIVE_ROAD_END, DRIVE_W, 8, 0, KERB);
    box(ctx, 0, DRIVE_ROAD_END + 8, DRIVE_W, DRV_LCD_V_RES - DRIVE_ROAD_END - 8, 0, GROUND);
    for (int n = dist / 90; n * 90 - dist < DRIVE_W; n++) {
        int size = 14 + hash(n) % 12;
        box(ctx, n * 90 - dist, DRIVE_ROAD_END + 14 + hash(n + 7) % 8, size * 2, size, size / 2, BUSH);
    }
}

static void draw_gauge(lv_draw_ctx_t *ctx)
{
    int lit = (int)((d.speed - GAUGE_MIN) * DOTS / (DRIVE_TOP_SPEED - GAUGE_MIN) + 0.5f);
    for (int i = 0; i < DOTS; i++) {
        uint32_t color = i < DOTS * 5 / 10 ? 0x00E676 : (i < DOTS * 8 / 10 ? 0xFFCA28 : 0xFF3D00);
        lv_color_t c = lv_color_hex(i < lit ? color : 0x2A4A38);
        box(ctx, dots[i].x - 5, dots[i].y - 3, 10, 6, 0, c);  // looks round, and is much quicker than a circle
        box(ctx, dots[i].x - 3, dots[i].y - 5, 6, 10, 0, c);
    }
}

static void draw_cb(lv_event_t *e)
{
    if (lv_event_get_code(e) == LV_EVENT_COVER_CHECK) {
        lv_event_set_cover_res(e, LV_COVER_RES_COVER);  // nothing behind needs drawing
        return;
    }
    lv_draw_ctx_t *ctx = lv_event_get_draw_ctx(e);
    if (ctx->clip_area->y1 <= DRIVE_ROAD_TOP && ctx->clip_area->y2 >= DRIVE_ROAD_TOP) {
        frames++;  // only one strip has the top of the road
    }
    draw_scenery(ctx, (int)d.dist);
    for (int i = 0; i < DRIVE_THINGS; i++) {
        if (d.things[i].used) {
            draw_thing(ctx, &d.things[i]);
        }
    }
    // Blinks while it cannot crash.
    if (d.safe_s <= 0 || (int)(d.safe_s * 8) % 2 == 0) {
        draw_car(ctx, DRIVE_CAR_X, (int)d.y, DRIVE_CAR_W, DRIVE_CAR_H, PLAYER, false);
    }
    for (int i = 0; i < d.lives; i++) {
        box(ctx, DRIVE_W / 2 - 40 + i * 30, 374, 20, 10, 4, PLAYER);
        box(ctx, DRIVE_W / 2 - 40 + i * 30 + 11, 376, 4, 6, 1, GLASS);
    }
    draw_gauge(ctx);
}

/* ---------- playing ---------- */

static void log_rate(void)
{
    int64_t us = esp_timer_get_time() - frames_from_us;
    if (frames > 0 && us > 0) {
        ESP_LOGI(TAG, "%d frames in %d ms, %d a second, longest gap %d ms", frames, (int)(us / 1000),
                 (int)(frames * 1000000LL / us), (int)(longest_us / 1000));
    }
}

static void show_panel(const char *text)
{
    lv_label_set_text(panel, text);
    if (text[0]) {
        lv_obj_clear_flag(panel, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(panel, LV_OBJ_FLAG_HIDDEN);
    }
}

static void set_state(state_t s)
{
    if (state == PLAYING) {
        log_rate();
    }
    state = s;
    close_us = 0;
    lv_obj_add_flag(bonus, LV_OBJ_FLAG_HIDDEN);
    if (s == PLAYING) {
        show_panel("");
        last_us = frames_from_us = esp_timer_get_time();
        frames = 0;
        longest_us = 0;
    } else if (s == PAUSED) {
        show_panel("Paused\n\nClick to go on\nHold for the list");
    } else {
        int points = drive_score(&d);
        bool record = points > settings_drive_best();
        char text[96];
        if (record) {
            settings_set_drive_best(points);
            settings_save();
        }
        snprintf(text, sizeof(text), "%s\n%d\nBest %d\n\nClick to play again\nHold for the list",
                 record ? "New best!" : "Game over", points, settings_drive_best());
        show_panel(text);
        ESP_LOGI(TAG, "Game over with %d points, best %d", points, settings_drive_best());
    }
}

static void new_game(void)
{
    drive_start(&d, esp_random());
    score_shown = mph_shown = city_shown = -1;
    set_state(PLAYING);
}

static void frame_cb(lv_timer_t *t)
{
    if (state != PLAYING) {
        return;
    }
    if (lv_obj_get_child_cnt(lv_layer_sys()) > 0 || ask_is_open()) {
        set_state(PAUSED);  // the alarm, the timer or a question has covered the game
        return;
    }
    int64_t now = esp_timer_get_time();
    longest_us = LV_MAX(longest_us, now - last_us);
    float dt = LV_MIN((now - last_us) / 1e6f, MAX_STEP_S);
    last_us = now;
    int events = drive_step(&d, dt);

    if (events & DRIVE_CRASHED) {
        sounds_play_named("Crash");
    }
    if (events & DRIVE_CLOSE) {
        close_us = now;
        lv_obj_clear_flag(bonus, LV_OBJ_FLAG_HIDDEN);
    } else if (close_us && now - close_us > CLOSE_SHOW_US) {
        close_us = 0;
        lv_obj_add_flag(bonus, LV_OBJ_FLAG_HIDDEN);
    }
    int points = drive_score(&d);
    if (points != score_shown) {
        score_shown = points;
        lv_label_set_text_fmt(score, "%d", points);
    }
    if (MPH(d.speed) != mph_shown) {
        mph_shown = MPH(d.speed);
        lv_label_set_text_fmt(mph, "%d mph", mph_shown);
    }
    if (city_x((int)d.dist) != city_shown) {
        city_shown = city_x((int)d.dist);
        lv_obj_invalidate(field);
    } else {
        lv_area_t moving = { 0, SKYLINE_Y, DRV_LCD_H_RES - 1, DRV_LCD_V_RES - 1 };
        lv_obj_invalidate_area(field, &moving);
    }
    vTaskDelay(pdMS_TO_TICKS(REST_MS));
    if (d.lives <= 0) {
        set_state(OVER);
    }
}

static void start(lv_obj_t *parent)
{
    state = PAUSED;
    field = lv_obj_create(parent);
    lv_obj_remove_style_all(field);
    lv_obj_set_size(field, DRV_LCD_H_RES, DRV_LCD_V_RES);
    lv_obj_clear_flag(field, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(field, draw_cb, LV_EVENT_DRAW_MAIN, NULL);
    lv_obj_add_event_cb(field, draw_cb, LV_EVENT_COVER_CHECK, NULL);

    score = lv_label_create(parent);
    lv_obj_set_style_text_font(score, FONT_TITLE, 0);
    lv_obj_align(score, LV_ALIGN_TOP_MID, 0, 22);

    bonus = lv_label_create(parent);
    lv_obj_set_style_text_font(bonus, FONT_BODY, 0);
    lv_obj_set_style_text_color(bonus, WINDOW, 0);
    lv_label_set_text_fmt(bonus, "Close! +%d", DRIVE_CLOSE_BONUS);
    lv_obj_align(bonus, LV_ALIGN_TOP_MID, 0, 56);

    mph = lv_label_create(parent);
    lv_obj_set_style_text_font(mph, FONT_BODY, 0);
    lv_obj_align(mph, LV_ALIGN_TOP_MID, 0, 344);
    for (int i = 0; i < DOTS; i++) {
        float a = (DOT_FROM_DEG + (float)(DOT_TO_DEG - DOT_FROM_DEG) * i / (DOTS - 1)) * 3.14159265f / 180;
        dots[i] = (lv_point_t){ DRV_LCD_H_RES / 2 + (int)(cosf(a) * DOT_R), DRV_LCD_V_RES / 2 + (int)(sinf(a) * DOT_R) };
    }

    panel = lv_label_create(parent);
    lv_obj_set_style_text_font(panel, FONT_BODY, 0);
    lv_obj_set_style_text_align(panel, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_bg_color(panel, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(panel, LV_OPA_80, 0);
    lv_obj_set_style_radius(panel, 24, 0);
    lv_obj_set_style_pad_all(panel, 22, 0);
    lv_obj_align(panel, LV_ALIGN_CENTER, 0, 16);

    new_game();
    timer = lv_timer_create(frame_cb, FRAME_MS, NULL);
    lv_timer_set_period(_lv_disp_get_refr_timer(NULL), FRAME_MS);  // smoother than the usual
}

static void stop(void)
{
    if (state == PLAYING) {
        log_rate();
    }
    lv_timer_del(timer);
    lv_timer_set_period(_lv_disp_get_refr_timer(NULL), LV_DISP_DEF_REFR_PERIOD);
}

static bool on_input(input_event_t ev)
{
    if (state == PLAYING) {
        if (ev == INPUT_ROTATE_RIGHT || ev == INPUT_ROTATE_LEFT) {
            drive_steer(&d, ev == INPUT_ROTATE_RIGHT ? 1 : -1);
        } else if (ev == INPUT_CLICK) {
            set_state(PAUSED);
        }
    } else if (ev == INPUT_LONG_PRESS) {
        return false;
    } else if (ev == INPUT_CLICK && state == PAUSED) {
        set_state(PLAYING);
    } else if (ev == INPUT_CLICK) {
        new_game();
    }
    return true;
}

static void best(char *buf, size_t n)
{
    if (settings_drive_best() > 0) {
        snprintf(buf, n, "Best %d", settings_drive_best());
    }
}

const game_t game_drive = {
    .name = "Night Drive",
    .about = "Steer clear of everything",
    .icon = ICON_CAR,
    .color = 0x00E5FF,
    .best = best,
    .start = start,
    .stop = stop,
    .on_input = on_input,
};
