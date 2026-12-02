// Night Drive: a side scrolling road at night. Turn the knob to steer up and
// down, and stay clear of everything else. You have three cars. Passing
// something closely is worth a bonus, and so are coins. Oil slows the
// car down, and it cannot be steered until it is off it. The dots round the bottom edge and the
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
#include "settings.h"

static const char *TAG = "drive";

#define MAX_STEP_S    (0.06f)   // a slow frame slows the game down instead of jumping
#define BONUS_SHOW_US (800000)
#define UFO_EVERY     (900)     // steps of the city, of which it is in the sky for about 230
#define UFO_FIRST     (400)
#define DRAG          (1.2f)      // the car moves this much further than the finger
#define SKYLINE_Y     (DRIVE_ROAD_TOP - 8)
#define BUILDING_W    (46)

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
static lv_obj_t *field, *score, *bonus, *mph;
static int mph_shown, city_shown;
static lv_timer_t *timer;
static int score_shown;
static int64_t last_us, bonus_us;

static int frames;             // drawn since the game started or was resumed, for the log
static int64_t frames_from_us, longest_us;

/* ---------- drawing ---------- */

// A car or truck from above, driving to the right. y is its middle.
static void draw_car(lv_draw_ctx_t *ctx, int x, int y, int w, int h, lv_color_t color, bool truck)
{
    int top = y - h / 2;
    for (int i = 0; i < 2; i++) {
        int wx = i ? x + w - 20 : x + 8;
        game_box(ctx, wx, top - 2, 12, h + 4, 2, TYRE);
    }
    if (truck) {
        game_box(ctx, x, top, w - 30, h, 3, color);                                           // trailer
        game_box(ctx, x + 6, top + 5, w - 42, h - 10, 0, lv_color_darken(color, LV_OPA_20));  // its roof
        game_box(ctx, x + w - 27, top + 2, 27, h - 4, 6, COLOR_TEXT);                         // cab
        game_box(ctx, x + w - 14, top + 6, 7, h - 12, 2, GLASS);
    } else {
        game_box(ctx, x, top, w, h, 8, color);
        game_box(ctx, x + 9, top + 4, 7, h - 8, 2, GLASS);       // back window
        game_box(ctx, x + 35, top + 4, 10, h - 8, 3, GLASS);     // windscreen
    }
    for (int i = 0; i < 2; i++) {
        int ly = i ? top + h - 8 : top + 3;
        game_box(ctx, x, ly, 3, 5, 0, TAILLIGHT);
        game_box(ctx, x + w - 4, ly, 4, 5, 0, HEADLIGHT);
    }
}

// Dark, with rings of the colors that oil has on a wet road.
static void draw_oil(lv_draw_ctx_t *ctx, int x, int top, int w, int h)
{
    static const struct {
        int8_t x, y, w, h;  // out of 86 by 40
        uint32_t color;
    } parts[] = {
        { 0, 12, 60, 22, 0x07080C }, { 10, 2, 50, 26, 0x07080C }, { 34, 8, 52, 24, 0x07080C },
        { 22, 18, 44, 22, 0x07080C }, { 72, 32, 9, 6, 0x07080C }, { 1, 4, 7, 5, 0x07080C },
        { 14, 8, 50, 22, 0x4A3370 }, { 18, 11, 42, 17, 0x2B5C63 }, { 23, 13, 33, 13, 0x6E5A2E },
        { 27, 15, 26, 9, 0x6B2F55 }, { 31, 17, 18, 5, 0x07080C }, { 62, 15, 16, 8, 0x3A2B5C },
        { 65, 17, 9, 4, 0x2B5C63 }, { 20, 7, 14, 3, 0x9AA0B8 },
    };
    for (unsigned i = 0; i < sizeof(parts) / sizeof(parts[0]); i++) {
        game_box(ctx, x + parts[i].x * w / 86, top + parts[i].y * h / 40, parts[i].w * w / 86, parts[i].h * h / 40,
                 LV_RADIUS_CIRCLE, lv_color_hex(parts[i].color));
    }
}

static void draw_coin(lv_draw_ctx_t *ctx, int x, int y, int r)
{
    static const uint8_t widths[8] = { 100, 92, 70, 40, 16, 40, 70, 92 };  // it spins
    int half = LV_MAX(r * widths[(int)(d.dist / 14) % 8] / 100, 3);
    game_box(ctx, x - half, y - r, 2 * half, 2 * r, LV_RADIUS_CIRCLE, lv_color_hex(0xC98A00));
    if (half > 6) {
        game_box(ctx, x - half + 2, y - r + 2, 2 * half - 4, 2 * r - 4, LV_RADIUS_CIRCLE, lv_color_hex(0xFFD54F));
        game_box(ctx, x - half / 4, y - r / 2, LV_MAX(half / 2, 2), r, 1, lv_color_hex(0xC98A00));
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
        game_box(ctx, x, top + t->h - 4, t->w, 4, 1, lv_color_hex(0xD84315));
        game_box(ctx, x + 3, top + 11, t->w - 6, 5, 0, lv_color_hex(0xFF6D00));
        game_box(ctx, x + 4, top + 6, t->w - 8, 5, 0, lv_color_white());
        game_box(ctx, x + 6, top, t->w - 12, 6, 2, lv_color_hex(0xFF6D00));
        break;
    case THING_BARRIER:
        for (int i = 0; i < 4; i++) {
            game_box(ctx, x, top + i * t->h / 4, t->w, t->h / 4, 0, i % 2 ? lv_color_white() : COLOR_RED);
        }
        break;
    case THING_OIL:
        draw_oil(ctx, x, top, t->w, t->h);
        break;
    case THING_COIN:
        draw_coin(ctx, x + t->w / 2, y, t->w / 2);
        break;
    default:
        break;
    }
}

// How far the city has moved. It is far away, so it moves slowly, and in steps
// of two pixels, so the sky only has to be drawn now and then.
static int city_x(int dist)
{
    return dist / 20 * 2;
}

static void draw_scenery(lv_draw_ctx_t *ctx, int dist)
{
    game_box(ctx, 0, 0, DRIVE_W, SKYLINE_Y, 0, SKY);
    game_box(ctx, 286, 44, 30, 30, LV_RADIUS_CIRCLE, MOON);
    for (int i = 0; i < 12; i++) {
        game_box(ctx, 70 + game_hash(i) % 280, 14 + game_hash(i + 50) % 60, 2, 2, 0, COLOR_DIM);  // stars
    }
    int far = city_x(dist);
    for (int n = far / BUILDING_W; n * BUILDING_W - far < DRIVE_W; n++) {
        uint32_t r = game_hash(n + 1000);
        int x = n * BUILDING_W - far, h = 18 + r % 34, w = BUILDING_W - 4 - (r >> 8) % 10;
        game_box(ctx, x, SKYLINE_Y - h, w, h, 0, BUILDING);
        for (int k = 0; k < 4; k++) {
            if (r >> (16 + k) & 1) {
                game_box(ctx, x + 6 + k % 2 * 16, SKYLINE_Y - h + 6 + k / 2 * 10, 4, 4, 0, WINDOW);
            }
        }
    }

    // Now and then a flying saucer goes over the city, as smoothly as the city moves.
    int step = dist / 20, ufo = (step + UFO_EVERY - UFO_FIRST) % UFO_EVERY * 2 - 44;
    if (step >= UFO_FIRST && ufo < DRIVE_W) {
        int uy = 80 + (int)(sinf(step * 0.12f) * 5);
        game_box(ctx, ufo + 12, uy - 9, 20, 16, 8, lv_color_hex(0x8FE3D0));
        game_box(ctx, ufo, uy, 44, 12, 6, lv_color_hex(0x8E95A8));
        for (int i = 0; i < 4; i++) {
            game_box(ctx, ufo + 6 + i * 9, uy + 4, 4, 4, 0, lv_color_hex((step / 3 + i) % 2 ? 0xFF5252 : 0xFFEB3B));
        }
    }

    int road_h = DRIVE_ROAD_END - DRIVE_ROAD_TOP;
    game_box(ctx, 0, SKYLINE_Y, DRIVE_W, 8, 0, KERB);
    game_box(ctx, 0, DRIVE_ROAD_TOP, DRIVE_W, road_h, 0, ROAD);
    for (int lane = 1; lane < DRIVE_LANES; lane++) {
        for (int x = -(dist % 60); x < DRIVE_W; x += 60) {
            game_box(ctx, x, DRIVE_ROAD_TOP + lane * DRIVE_LANE_H - 1, 28, 3, 0, LANE);
        }
    }
    game_box(ctx, 0, DRIVE_ROAD_END, DRIVE_W, 8, 0, KERB);
    game_box(ctx, 0, DRIVE_ROAD_END + 8, DRIVE_W, DRV_LCD_V_RES - DRIVE_ROAD_END - 8, 0, GROUND);
    for (int n = dist / 90; n * 90 - dist < DRIVE_W; n++) {
        int size = 14 + game_hash(n) % 12;
        game_box(ctx, n * 90 - dist, DRIVE_ROAD_END + 14 + game_hash(n + 7) % 8, size * 2, size, size / 2, BUSH);
    }
}

static void draw_gauge(lv_draw_ctx_t *ctx)
{
    static const uint32_t colors[3] = { 0x00E676, 0xFFCA28, 0xFF3D00 };
    int lit = (int)((d.speed - GAUGE_MIN) * GAME_DOTS / (DRIVE_TOP_SPEED - GAUGE_MIN) + 0.5f);
    game_gauge(ctx, lit, colors, 0x2A4A38);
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
    for (int over = 0; over < 2; over++) {  // oil is under everything else
        for (int i = 0; i < DRIVE_THINGS; i++) {
            if (d.things[i].used && over == (d.things[i].kind != THING_OIL)) {
                draw_thing(ctx, &d.things[i]);
            }
        }
    }
    // Blinks while it cannot crash.
    if (d.safe_s <= 0 || (int)(d.safe_s * 8) % 2 == 0) {
        int wobble = d.slipping ? (int)(sinf(d.dist / 9) * 3) : 0;
        draw_car(ctx, DRIVE_CAR_X, (int)d.y + wobble, DRIVE_CAR_W, DRIVE_CAR_H, PLAYER, false);
    }
    for (int i = 0; i < d.lives; i++) {
        game_box(ctx, DRIVE_W / 2 - 40 + i * 30, 374, 20, 10, 4, PLAYER);
        game_box(ctx, DRIVE_W / 2 - 40 + i * 30 + 11, 376, 4, 6, 1, GLASS);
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

static void set_state(state_t s)
{
    if (state == PLAYING) {
        log_rate();
    }
    state = s;
    bonus_us = 0;
    lv_obj_add_flag(bonus, LV_OBJ_FLAG_HIDDEN);
    if (s == PLAYING) {
        last_us = frames_from_us = esp_timer_get_time();
        frames = 0;
        longest_us = 0;
    } else if (s == PAUSED) {
        game_menu("Play", "Paused");
    } else {
        int points = drive_score(&d);
        bool record = points > settings_drive_best();
        if (record) {
            settings_set_drive_best(points);
            settings_save();
        }
        game_menu("Play again", "%s\n%d\nBest %d", record ? "New best!" : "Game over", points,
                  settings_drive_best());
        ESP_LOGI(TAG, "Game over with %d points, best %d", points, settings_drive_best());
    }
}

static void new_game(void)
{
    drive_start(&d, esp_random());
    score_shown = mph_shown = city_shown = -1;
    set_state(PLAYING);
}

static void go_on(void)
{
    if (state == PAUSED) {
        set_state(PLAYING);
    } else if (state == OVER) {
        new_game();
    }
}

static void drag(int dy)
{
    if (state == PLAYING) {
        drive_drag(&d, dy * DRAG);
    }
}

static void show_bonus(const char *what, int points)
{
    bonus_us = esp_timer_get_time();
    lv_label_set_text_fmt(bonus, "%s +%d", what, points);
    lv_obj_clear_flag(bonus, LV_OBJ_FLAG_HIDDEN);
}

static void frame_cb(lv_timer_t *t)
{
    if (state != PLAYING) {
        return;
    }
    if (game_covered()) {
        set_state(PAUSED);
        return;
    }
    int64_t now = esp_timer_get_time();
    longest_us = LV_MAX(longest_us, now - last_us);
    float dt = LV_MIN((now - last_us) / 1e6f, MAX_STEP_S);
    last_us = now;
    int events = drive_step(&d, dt);

    if (events & DRIVE_CRASHED) {
        sounds_play_now("Crash");
    } else if (events & DRIVE_SLIPPED) {
        sounds_play_named("Slip");
    }
    if (events & DRIVE_COIN) {
        show_bonus("Coin!", DRIVE_COIN_BONUS);
        sounds_play_named("Coin");
    } else if (events & DRIVE_CLOSE) {
        show_bonus("Close!", DRIVE_CLOSE_BONUS);
    } else if (bonus_us && now - bonus_us > BONUS_SHOW_US) {
        bonus_us = 0;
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
    vTaskDelay(pdMS_TO_TICKS(GAME_REST_MS));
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
    lv_obj_clear_flag(field, LV_OBJ_FLAG_SCROLLABLE);
    game_touch(field, drag);
    lv_obj_add_event_cb(field, draw_cb, LV_EVENT_DRAW_MAIN, NULL);
    lv_obj_add_event_cb(field, draw_cb, LV_EVENT_COVER_CHECK, NULL);

    score = lv_label_create(parent);
    lv_obj_set_style_text_font(score, FONT_TITLE, 0);
    lv_obj_align(score, LV_ALIGN_TOP_MID, 0, 22);

    bonus = lv_label_create(parent);
    lv_obj_set_style_text_font(bonus, FONT_BODY, 0);
    lv_obj_set_style_text_color(bonus, WINDOW, 0);
    lv_obj_align(bonus, LV_ALIGN_TOP_MID, 0, 56);

    mph = lv_label_create(parent);
    lv_obj_set_style_text_font(mph, FONT_BODY, 0);
    lv_obj_align(mph, LV_ALIGN_TOP_MID, 0, 344);

    new_game();
    timer = lv_timer_create(frame_cb, GAME_FRAME_MS, NULL);
}

static void stop(void)
{
    if (state == PLAYING) {
        log_rate();
    }
    lv_timer_del(timer);
}

static void on_input(input_event_t ev)
{
    if (ev == INPUT_ROTATE_RIGHT || ev == INPUT_ROTATE_LEFT) {
        drive_steer(&d, ev == INPUT_ROTATE_RIGHT ? 1 : -1);
    } else if (ev == INPUT_CLICK) {
        set_state(PAUSED);
    }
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
    .how = "Turn to steer up and down,\nor drag anywhere.\nGrab coins. Oil is slippery.\nPassing close scores extra.\nClick to pause.",
    .icon = ICON_CAR,
    .color = 0x00E5FF,
    .best = best,
    .start = start,
    .stop = stop,
    .on_input = on_input,
    .go_on = go_on,
};
