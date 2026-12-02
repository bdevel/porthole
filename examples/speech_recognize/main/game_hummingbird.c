// Hummingbird: turn the knob or drag to fly up and down. Put the beak in an open
// flower and the bird hovers there and sips. Emptying flowers one after
// another multiplies their points, but leaving one half full starts the chain
// again. Fly over fences and bushes, under willow branches, and round bees.
// The dots round the bottom edge show the bird's energy, and the drops over a
// flower show its nectar. A bird with more energy flies faster. Streaks show
// which way a gust of wind will push. Get to a flower before the other
// hummingbird empties it. Click to pause. The rules are in nectar.c.

#include <stdio.h>
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "sensecap-watcher.h"
#include "app.h"
#include "apps.h"
#include "games.h"
#include "nectar.h"
#include "settings.h"

static const char *TAG = "hummingbird";

#define MAX_STEP_S    (0.06f)     // a slow frame slows the game down instead of jumping
#define POP_SHOW_US   (900000)
#define FLAPS_FROM    (12)        // wing positions a second, with no energy
#define FLAPS_TO      (34)        // and when full
#define LOOK_S        (25.0f)     // how long each time of day lasts
#define FADE_S        (3.0f)
#define LOOK_STEPS    (12)        // each step of a fade redraws everything
#define BIRD_LEFT     (74)        // what to redraw for the bird, from its middle and its beak
#define BIRD_UP       (28)
#define BIRD_DOWN     (36)
#define LINES_FROM    (95.0f)     // the bird has speed lines behind it from this speed
#define LINES_MAX     (40)
#define STREAKS       (7)         // of wind. LVGL redraws everything if there are over 32 areas
#define BREEZE_STREAKS (2)        // how many there are without a gust
#define STREAK_W      (44)
#define STREAK_H      (16)
#define DRAG          (1.2f)      // the bird moves this much further than the finger

#define STEM       lv_color_hex(0x2E7D32)
#define BUD        lv_color_hex(0x7A9F5A)
#define DROP       lv_color_hex(0xE65100)

static const uint32_t daisy[4] = { 0xFFFFFF, 0xF48FB1, 0xCE93D8, 0xFFAB91 };
static const uint32_t trumpet[4] = { 0xE53935, 0xF4511E, 0xD81B60, 0xAD1457 };

typedef enum { PLAYING, PAUSED, OVER } state_t;

static nectar_t g;
static state_t state;
static lv_obj_t *field, *score, *pop;
static lv_timer_t *timer;
static int64_t last_us, pop_us;
static int score_shown, lit_shown, dist_shown, look_shown, wing, bird_y;
static float wing_s, frame_s;
static lv_area_t flower_shown[NECTAR_FLOWERS], block_shown[NECTAR_BLOCKS], bird_shown;  // x2 is -1 for nowhere
static lv_area_t rival_shown, streak_shown[STREAKS];
static struct {
    bool used;
    float x, y;
    int speed, slope;  // slope is how many pixels it goes down for every 10 across
} streaks[STREAKS];

static int frames;
static int64_t playing_from_us, longest_us;

nectar_t *game_hummingbird_state(void)
{
    return &g;
}

/* ---------- drawing ---------- */

// The time of day changes as you fly, fading from one to the next.
typedef struct {
    uint32_t sky, sun, hill, grass, blade, text;
} look_t;
static const look_t looks[] = {
    { 0x8FD3F0, 0xFFF3B0, 0x7DBF8E, 0x3E8E4A, 0x2F7039, 0x16324A },  // morning
    { 0x5DB7E8, 0xFFE14D, 0x93C763, 0x5B9E3C, 0x3F7A2A, 0x10283C },  // afternoon
    { 0xF7A873, 0xFFE0A3, 0xB5705F, 0x6E7B3D, 0x525E2B, 0x4A1F2B },  // sunset
    { 0x1D2B57, 0xF5F0D0, 0x2B4470, 0x1F4D3C, 0x173A2D, 0xE8EEFF },  // moonlight
};
#define LOOKS ((int)(sizeof(looks) / sizeof(looks[0])))

// Counts up in steps: LOOK_STEPS of fading for each look, then it stays.
static int look_step(void)
{
    float t = g.time_s / LOOK_S;
    float fade = (t - (int)t) * LOOK_S / FADE_S;  // from the one before, 1 and over when done
    return (int)t * LOOK_STEPS + (int)(LV_MIN(fade, 1) * LOOK_STEPS) - (fade >= 1 ? 1 : 0);
}

#define COLOR_OF(part) look_color(looks[look_from].part, looks[look_to].part)
static int look_from, look_to, look_mix;  // mix is 0 to 255

static lv_color_t look_color(uint32_t from, uint32_t to)
{
    return lv_color_mix(lv_color_hex(to), lv_color_hex(from), look_mix);
}

static void set_look(int step)
{
    int n = step / LOOK_STEPS;
    look_to = n % LOOKS;
    look_from = n == 0 ? 0 : (n + LOOKS - 1) % LOOKS;
    look_mix = 255 * (step % LOOK_STEPS) / (LOOK_STEPS - 1);
}

static void ellipse(lv_draw_ctx_t *ctx, int x, int y, int rx, int ry, lv_color_t color)
{
    game_box(ctx, x - rx, y - ry, 2 * rx, 2 * ry, LV_RADIUS_CIRCLE, color);
}

static lv_area_t flower_area(const flower_t *f)
{
    int x = (int)f->x, y = (int)f->y;
    int half = LV_MAX((int)(30 * nectar_scale(f)), 27), up = (int)(22 * nectar_scale(f)) + 24;
    return (lv_area_t){ x - half, y - up, x + half, NECTAR_GROUND };
}

static void draw_flower(lv_draw_ctx_t *ctx, const flower_t *f)
{
    lv_area_t a = flower_area(f);
    if (!_lv_area_is_on(&a, ctx->clip_area)) {
        return;
    }
    int x = (int)f->x, y = (int)f->y, open = (int)(nectar_open(f) * 100), scale = (int)(nectar_scale(f) * 100);
#define SCALED(n) ((n) * scale / 100)
    int stem = LV_MAX(SCALED(4), 3);
    game_box(ctx, x + SCALED(4), y, stem, NECTAR_GROUND - y, 0, STEM);
    ellipse(ctx, x + SCALED(4) + 10, (y + NECTAR_GROUND) / 2, 9, 4, STEM);  // leaves
    ellipse(ctx, x + SCALED(4) - 7, (y + 2 * NECTAR_GROUND) / 3, 9, 4, STEM);

    if (f->kind == FLOWER_TRUMPET) {
        // A bell lying on its side, with its mouth towards the bird.
        lv_color_t c = lv_color_mix(lv_color_hex(trumpet[f->color]), BUD, 55 + open * 2);
        int mouth = SCALED(5 + open * 12 / 100);
        ellipse(ctx, x + SCALED(20), y, SCALED(7), SCALED(6), STEM);
        for (int i = 0; i < 4; i++) {  // gets wider towards the mouth
            int half = SCALED(5) + (mouth - SCALED(5)) * i / 4;
            game_box(ctx, x + SCALED(13 - i * 4), y - half, SCALED(7), 2 * half, SCALED(3), c);
        }
        ellipse(ctx, x, y, SCALED(5), mouth, c);
        ellipse(ctx, x - 1, y, SCALED(3), mouth * 6 / 10, lv_color_hex(0xFFD54F));
    } else {
        bool gold = f->kind == FLOWER_GOLD;
        lv_color_t c = lv_color_mix(lv_color_hex(gold ? 0xFFC400 : daisy[f->color]), BUD, 55 + open * 2);
        static const int8_t spokes[6][2] = { { 100, 0 }, { 50, 87 }, { -50, 87 }, { -100, 0 }, { -50, -87 }, { 50, -87 } };
        int out = SCALED(3 + open * 9 / 100), size = SCALED(5 + open * 4 / 100);
        for (int i = 0; i < 6; i++) {
            ellipse(ctx, x + spokes[i][0] * out / 100, y + spokes[i][1] * out / 100, size, size, c);
        }
        if (open > 0) {
            ellipse(ctx, x, y, SCALED(6), SCALED(6), gold ? lv_color_white() : lv_color_hex(0xFFB300));
        }
        if (gold && open > 0) {  // it sparkles
            for (int i = 0; i < 3; i++) {
                int s = (int)(g.time_s * 5 + i) % 3;
                game_box(ctx, x + SCALED(i * 20 - 22), y + SCALED((i % 2) * 34 - 20), 2 + s, 2 + s, 0, lv_color_white());
            }
        }
    }
    if (open > 0 && f->nectar > 0) {
        int all = nectar_drops(f), drops = (int)(f->nectar * all + 0.99f);
        for (int i = 0; i < drops; i++) {
            game_box(ctx, x - all * 4 + 1 + i * 8, y - SCALED(22) - 13, 6, 8, 3, DROP);
        }
    }
}

static lv_area_t block_area(const block_t *b)
{
    int x = (int)b->x, y = (int)b->y, w = (int)b->w;
    switch (b->kind) {
    case BLOCK_BEE:    return (lv_area_t){ x - 18, y - 20, x + 16, y + 11 };
    case BLOCK_WILLOW: return (lv_area_t){ x - 3, 0, x + w + 3, y + 4 };
    default:           return (lv_area_t){ x - 4, y - 4, x + w + 4, NECTAR_GROUND };
    }
}

static void draw_block(lv_draw_ctx_t *ctx, const block_t *b)
{
    lv_area_t a = block_area(b);
    if (!_lv_area_is_on(&a, ctx->clip_area)) {
        return;
    }
    const int x = (int)b->x, y = (int)b->y, w = (int)b->w;
    switch (b->kind) {
    case BLOCK_FENCE: {
        lv_color_t rail = lv_color_hex(0xC3CCD6);
        game_box(ctx, x, y + 16, w, 6, 0, rail);
        game_box(ctx, x, NECTAR_GROUND - 26, w, 6, 0, rail);
        for (int i = 0; i * 16 + 10 <= w; i++) {
            game_box(ctx, x + i * 16, y, 10, NECTAR_GROUND - y, 4, lv_color_white());
        }
        break;
    }
    case BLOCK_BUSH: {
        lv_color_t leaf = lv_color_hex(0x2E7D32), light = lv_color_hex(0x43A047);
        game_box(ctx, x + 2, y + 28, w - 4, NECTAR_GROUND - y - 28, 14, leaf);
        ellipse(ctx, x + 24, y + 34, 24, 24, leaf);
        ellipse(ctx, x + w - 24, y + 34, 24, 24, leaf);
        ellipse(ctx, x + w / 2, y + 26, 26, 26, leaf);
        ellipse(ctx, x + w / 2 - 6, y + 18, 11, 11, light);
        ellipse(ctx, x + 20, y + 34, 9, 9, light);
        for (int i = 0; i < 6; i++) {  // berries
            game_box(ctx, x + 12 + (i * 29) % (w - 24), y + 40 + i * 13 % 50, 5, 5, 2, lv_color_hex(0xFF5252));
        }
        break;
    }
    case BLOCK_WILLOW:
        for (int i = 0; i * 10 + 8 <= w; i++) {
            int from_side = LV_MIN(i, 5 - i);  // the middle strands are longest
            int length = y - LV_MAX(2 - from_side, 0) * 14 - (i % 2) * 5;
            lv_color_t c = lv_color_hex(i % 2 ? 0x558B2F : 0x7CB342);
            game_box(ctx, x + i * 10, -8, 8, length + 8, 4, c);
            for (int k = 1; k <= 3; k++) {  // leaves
                game_box(ctx, x + i * 10 + (k + i) % 2 * 6 - 3, length * k / 4, 8, 12, 4, c);
            }
        }
        break;
    default: {  // a bee, flying left
        lv_color_t stripe = lv_color_hex(0x2B2118), wings = lv_color_hex(0xE8F7FF);
        ellipse(ctx, x + (wing ? 0 : 3), y - 12, 5, 7, wings);
        ellipse(ctx, x + (wing ? 8 : 6), y - 10, 4, 6, wings);
        ellipse(ctx, x + 1, y, 13, 9, lv_color_hex(0xFFC107));
        game_box(ctx, x - 1, y - 8, 4, 17, 1, stripe);
        game_box(ctx, x + 6, y - 7, 4, 15, 1, stripe);
        ellipse(ctx, x - 10, y, 6, 6, stripe);
        game_box(ctx, x - 14, y - 3, 3, 3, 1, lv_color_white());
        break;
    }
    }
}

static lv_area_t bird_area(int y)
{
    return (lv_area_t){ NECTAR_BIRD_X - BIRD_LEFT, y - BIRD_UP, NECTAR_BEAK_X + 2, y + BIRD_DOWN };
}

static void draw_bird(lv_draw_ctx_t *ctx)
{
    lv_area_t a = bird_area(bird_y);
    if (!_lv_area_is_on(&a, ctx->clip_area) || (int)(g.safe_s * 8) % 2) {  // blinks after a bump
        return;
    }
    const int x = NECTAR_BIRD_X, y = bird_y;
    lv_color_t back = lv_color_hex(0x00897B), dark = lv_color_hex(0x004D40), wings = lv_color_hex(0xD8F3FF);
    ellipse(ctx, x - 20, y + 24, 8, 4, dark);                       // tail
    ellipse(ctx, x - 15, y + 28, 5, 6, dark);
    ellipse(ctx, x - 6, y + 14, 15, 11, back);                      // body
    ellipse(ctx, x, y + 17, 9, 8, lv_color_hex(0xECEFF1));          // front
    ellipse(ctx, x + 9, y + 7, 7, 6, lv_color_hex(0xE91E63));       // throat
    ellipse(ctx, x + 9, y, 10, 9, back);                            // head
    game_box(ctx, x + 17, y - 1, NECTAR_BEAK_X - x - 17, 3, 1, COLOR_OF(text));  // so it shows up at night too
    ellipse(ctx, x + 12, y - 2, 3, 3, lv_color_black());
    game_box(ctx, x + 12, y - 4, 2, 2, 0, lv_color_white());
    if (wing == 0) {
        ellipse(ctx, x - 9, y - 8, 7, 17, wings);                   // up
    } else if (wing == 2) {
        ellipse(ctx, x - 9, y + 20, 6, 14, wings);                  // down
    } else {
        ellipse(ctx, x - 14, y + 7, 14, 5, wings);                  // level
    }
}

// Behind the bird, and longer the faster it goes.
static void draw_lines(lv_draw_ctx_t *ctx)
{
    int length = (int)LV_MIN((g.speed - LINES_FROM) * 0.6f, LINES_MAX);
    if (length < 5) {
        return;
    }
    lv_color_t c = lv_color_mix(lv_color_white(), COLOR_OF(sky), 190);
    for (int i = 0; i < 3; i++) {
        int shift = ((int)g.dist / 6 + i * 5) % 9;  // so that they flicker past
        int w = length - (i == 1 ? 0 : length / 3);
        game_box(ctx, NECTAR_BIRD_X - 28 - shift / 2 - w, bird_y + 2 + i * 11, w, 2, 1, c);
    }
}

static lv_area_t rival_area(void)
{
    int x = (int)g.rival.x, y = (int)g.rival.y;
    return (lv_area_t){ x - 2, y - BIRD_UP, x + 70, y + BIRD_DOWN };
}

// Like the bird, but purple and facing the other way.
static void draw_rival(lv_draw_ctx_t *ctx)
{
    lv_area_t a = rival_area();
    if (g.rival.state == RIVAL_AWAY || !_lv_area_is_on(&a, ctx->clip_area)) {
        return;
    }
    const int x = (int)g.rival.x + NECTAR_BEAK_X - NECTAR_BIRD_X, y = (int)g.rival.y;
    lv_color_t back = lv_color_hex(0x6A1B9A), dark = lv_color_hex(0x38006B), wings = lv_color_hex(0xF3DDFF);
    ellipse(ctx, x + 20, y + 24, 8, 4, dark);
    ellipse(ctx, x + 15, y + 28, 5, 6, dark);
    ellipse(ctx, x + 6, y + 14, 15, 11, back);
    ellipse(ctx, x, y + 17, 9, 8, lv_color_hex(0xE1D5EC));
    ellipse(ctx, x - 9, y + 7, 7, 6, lv_color_hex(0xFF8F00));
    ellipse(ctx, x - 9, y, 10, 9, back);
    game_box(ctx, x - (NECTAR_BEAK_X - NECTAR_BIRD_X), y - 1, NECTAR_BEAK_X - NECTAR_BIRD_X - 17, 3, 1, COLOR_OF(text));
    ellipse(ctx, x - 12, y - 2, 3, 3, lv_color_black());
    game_box(ctx, x - 14, y - 4, 2, 2, 0, lv_color_white());
    game_box(ctx, x - 17, y - 7, 9, 2, 1, lv_color_black());  // a cheeky eyebrow
    if (wing == 0) {
        ellipse(ctx, x + 9, y - 8, 7, 17, wings);
    } else if (wing == 2) {
        ellipse(ctx, x + 9, y + 20, 6, 14, wings);
    } else {
        ellipse(ctx, x + 14, y + 7, 14, 5, wings);
    }
}

static lv_area_t streak_area(int i)
{
    int x = (int)streaks[i].x, y = (int)streaks[i].y;
    return (lv_area_t){ x - 1, y - STREAK_H, x + STREAK_W, y + STREAK_H };
}

// A puff of wind: a line that tilts the way it is blowing, with a curl in front
// and a shorter line under it.
static void draw_streak(lv_draw_ctx_t *ctx, int i)
{
    lv_area_t a = streak_area(i);
    if (!streaks[i].used || !_lv_area_is_on(&a, ctx->clip_area)) {
        return;
    }
    const int x = (int)streaks[i].x, y = (int)streaks[i].y, slope = streaks[i].slope;
    lv_color_t c = lv_color_mix(lv_color_white(), COLOR_OF(sky), slope ? 220 : 130);
    for (int k = 0; k < 8; k++) {  // it goes left, so the front is lower when it blows down
        int down = (20 - k * 5) * slope / 10;
        game_box(ctx, x + k * 5, y + down, 6, 3, 1, c);
        if (k > 2 && k < 7) {
            game_box(ctx, x + k * 5, y + down + 6, 6, 2, 1, c);
        }
    }
    int front = y + 20 * slope / 10;
    game_box(ctx, x, front - 6, 3, 7, 1, c);
    game_box(ctx, x + 2, front - 8, 5, 3, 1, c);
}

static int lit_dots(void)
{
    return g.energy > 0 ? LV_MAX((int)(g.energy * GAME_DOTS / NECTAR_FULL + 0.5f), 1) : 0;
}

static void draw_cb(lv_event_t *e)
{
    if (lv_event_get_code(e) == LV_EVENT_COVER_CHECK) {
        lv_event_set_cover_res(e, LV_COVER_RES_COVER);
        return;
    }
    lv_draw_ctx_t *ctx = lv_event_get_draw_ctx(e);
    game_box(ctx, 0, 0, DRV_LCD_H_RES, NECTAR_GROUND, 0, COLOR_OF(sky));
    bool night = (look_mix > 127 ? look_to : look_from) == LOOKS - 1;
    for (int i = 0; night && i < 24; i++) {  // stars
        uint32_t r = game_hash(i + 900);
        game_box(ctx, 30 + r % 350, 16 + (r >> 12) % 200, 2, 2, 0, lv_color_white());
    }
    ellipse(ctx, 318, 78, 24, 24, COLOR_OF(sun));
    ellipse(ctx, 90, 350, 150, 70, COLOR_OF(hill));
    ellipse(ctx, 320, 356, 170, 96, COLOR_OF(hill));
    game_box(ctx, 0, NECTAR_GROUND, DRV_LCD_H_RES, DRV_LCD_V_RES - NECTAR_GROUND, 0, COLOR_OF(grass));
    int dist = dist_shown;
    for (int n = dist / 26; n * 26 - dist < DRV_LCD_H_RES; n++) {
        uint32_t r = game_hash(n);
        game_box(ctx, n * 26 - dist + r % 12, NECTAR_GROUND + 4 + (r >> 8) % 40, 3, 8 + (r >> 16) % 8, 1, COLOR_OF(blade));
    }
    for (int i = 0; i < NECTAR_FLOWERS; i++) {
        if (g.flowers[i].used) {
            draw_flower(ctx, &g.flowers[i]);
        }
    }
    for (int i = 0; i < NECTAR_BLOCKS; i++) {
        if (g.blocks[i].used) {
            draw_block(ctx, &g.blocks[i]);
        }
    }
    for (int i = 0; i < STREAKS; i++) {
        draw_streak(ctx, i);
    }
    draw_rival(ctx);
    draw_lines(ctx);
    draw_bird(ctx);
    static const uint32_t colors[3] = { 0xFF3D00, 0xFFCA28, 0xB2FF59 };
    game_gauge(ctx, lit_dots(), colors, 0x2A5E35);
}

// Redraws where something was and where it is now. was->x2 is -1 for nowhere.
static void redraw(lv_area_t *was, bool used, lv_area_t now)
{
    used = used && now.x1 < DRV_LCD_H_RES && now.x2 >= 0;
    lv_area_t both = used ? now : *was;
    if (used && was->x2 >= 0) {
        if (_lv_area_is_on(&now, was)) {
            _lv_area_join(&both, &now, was);
        } else {
            lv_obj_invalidate_area(field, was);  // something new in the same place in the list
        }
    }
    if (used || was->x2 >= 0) {
        lv_obj_invalidate_area(field, &both);
    }
    *was = now;
    if (!used) {
        was->x2 = -1;
    }
}

static void move_streaks(void)
{
    bool gust = g.gust_s > 0;
    int want = gust ? STREAKS : (nectar_breeze(&g) > 0 ? BREEZE_STREAKS : 0);
    for (int i = 0; i < STREAKS; i++) {
        if (streaks[i].used) {
            streaks[i].x -= (streaks[i].speed + g.speed) * frame_s;
            streaks[i].y += streaks[i].speed * streaks[i].slope / 10.0f * frame_s;
            streaks[i].used = streaks[i].x > -STREAK_W;
        } else if (i < want && esp_random() % 12 == 0) {
            streaks[i].used = true;
            streaks[i].slope = gust ? 3 * g.gust_dir : 0;
            streaks[i].speed = gust ? 320 + esp_random() % 120 : 70 + esp_random() % 60;
            streaks[i].x = DRV_LCD_H_RES;
            // Starts higher or lower, so that it crosses the middle.
            streaks[i].y = 90 + esp_random() % 190 - (gust ? 45 * g.gust_dir : 0);
        }
        redraw(&streak_shown[i], streaks[i].used, streak_area(i));
    }
}

static void show(void)
{
    for (int i = 0; i < NECTAR_FLOWERS; i++) {
        redraw(&flower_shown[i], g.flowers[i].used, flower_area(&g.flowers[i]));
    }
    for (int i = 0; i < NECTAR_BLOCKS; i++) {
        redraw(&block_shown[i], g.blocks[i].used, block_area(&g.blocks[i]));
    }
    // It bobs a little while it hovers, so it never looks frozen, and flaps
    // faster the more energy it has.
    bird_y = (int)(g.y + 0.5f) + (g.sipping >= 0 && (int)(g.time_s * 5) % 2 ? 1 : 0);
    wing_s += frame_s * (FLAPS_FROM + (FLAPS_TO - FLAPS_FROM) * g.energy / NECTAR_FULL);
    wing = (int)wing_s % 4;
    wing = wing == 3 ? 1 : wing;  // up, level, down, level
    redraw(&bird_shown, true, bird_area(bird_y));
    redraw(&rival_shown, g.rival.state != RIVAL_AWAY, rival_area());
    move_streaks();

    if ((int)g.dist != dist_shown || lit_dots() != lit_shown) {
        dist_shown = (int)g.dist;
        lit_shown = lit_dots();
        lv_area_t ground = { 0, NECTAR_GROUND, DRV_LCD_H_RES - 1, DRV_LCD_V_RES - 1 };
        lv_obj_invalidate_area(field, &ground);
    }
    if (g.score != score_shown) {
        score_shown = g.score;
        lv_label_set_text_fmt(score, "%d", g.score);
    }
    if (look_step() != look_shown) {
        look_shown = look_step();
        set_look(look_shown);
        lv_obj_set_style_text_color(score, COLOR_OF(text), 0);
        lv_obj_invalidate(field);
    }
}

/* ---------- playing ---------- */

static void set_state(state_t s)
{
    int64_t now = esp_timer_get_time();
    if (state == PLAYING && frames > 0) {
        ESP_LOGI(TAG, "%d steps a second, longest gap %d ms", (int)(frames * 1000000LL / LV_MAX(now - playing_from_us, 1)),
                 (int)(longest_us / 1000));
    }
    state = s;
    if (s == PLAYING) {
        last_us = playing_from_us = now;
        longest_us = frames = 0;
        return;
    }
    lv_obj_add_flag(pop, LV_OBJ_FLAG_HIDDEN);
    if (s == PAUSED) {
        game_menu("Play", "Paused");
    } else {
        bool record = g.score > settings_nectar_best();
        if (record) {
            settings_set_nectar_best(g.score);
            settings_save();
        }
        game_menu("Play again", "%s\nYour bird is back\nin its nest\n\nScore %d, best %d",
                  record ? "Nap time. New best!" : "Nap time", g.score, settings_nectar_best());
        ESP_LOGI(TAG, "Nap time after %d s, score %d, best %d", (int)g.time_s, g.score, settings_nectar_best());
    }
}

static void new_game(void)
{
    nectar_start(&g, esp_random());
    for (int i = 0; i < NECTAR_FLOWERS; i++) {
        flower_shown[i].x2 = -1;
    }
    for (int i = 0; i < NECTAR_BLOCKS; i++) {
        block_shown[i].x2 = -1;
    }
    for (int i = 0; i < STREAKS; i++) {
        streaks[i].used = false;
        streak_shown[i].x2 = -1;
    }
    bird_shown.x2 = rival_shown.x2 = -1;
    score_shown = look_shown = -1;
    frame_s = 0;
    pop_us = 0;
    show();
    lv_obj_invalidate(field);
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
        nectar_drag(&g, dy * DRAG);
    }
}

static void tell(const char *text)
{
    pop_us = esp_timer_get_time();
    lv_label_set_text(pop, text);
    lv_obj_clear_flag(pop, LV_OBJ_FLAG_HIDDEN);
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
    frames++;
    frame_s = dt;
    int events = nectar_step(&g, dt);
    if (events & NECTAR_BUMPED) {
        pop_us = now;
        lv_label_set_text(pop, "Bump!");
        lv_obj_clear_flag(pop, LV_OBJ_FLAG_HIDDEN);
        sounds_play_named("Bonk");
    } else if (events & NECTAR_EMPTIED) {
        pop_us = now;
        if (g.chain > 1) {
            lv_label_set_text_fmt(pop, "+%d  %d in a row", g.last_points, g.chain);
        } else {
            lv_label_set_text_fmt(pop, "+%d", g.last_points);
        }
        lv_obj_clear_flag(pop, LV_OBJ_FLAG_HIDDEN);
        sounds_play_named(esp_random() & 1 ? "Chirp" : "Tweet");
    } else if (events & NECTAR_SHOOED) {
        lv_label_set_text_fmt(pop, "You got there first! +%d", NECTAR_SHOO_POINTS);
        pop_us = now;
        lv_obj_clear_flag(pop, LV_OBJ_FLAG_HIDDEN);
        sounds_play_now("Chitter");
    } else if (events & NECTAR_STOLEN) {
        tell("It drank it all!");
    } else if (events & NECTAR_RIVAL) {
        tell("Here comes a rival!");
        sounds_play_named("Chitter");
    } else if (events & NECTAR_GUST) {
        tell(g.gust_dir > 0 ? "Wind, blowing down" : "Wind, blowing up");
    } else if (pop_us && now - pop_us > POP_SHOW_US) {
        pop_us = 0;
        lv_obj_add_flag(pop, LV_OBJ_FLAG_HIDDEN);
    }
    show();
    vTaskDelay(pdMS_TO_TICKS(GAME_REST_MS));
    if (events & NECTAR_TIRED) {
        sounds_play_named("Chime");
        set_state(OVER);
    }
}

static lv_obj_t *label(lv_obj_t *parent, const lv_font_t *font, int y)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_align(l, LV_ALIGN_TOP_MID, 0, y);
    return l;
}

static void start(lv_obj_t *parent)
{
    state = PAUSED;
    frames = 0;
    field = lv_obj_create(parent);
    lv_obj_remove_style_all(field);
    lv_obj_set_size(field, DRV_LCD_H_RES, DRV_LCD_V_RES);
    lv_obj_clear_flag(field, LV_OBJ_FLAG_SCROLLABLE);
    game_touch(field, drag);
    lv_obj_add_event_cb(field, draw_cb, LV_EVENT_DRAW_MAIN, NULL);
    lv_obj_add_event_cb(field, draw_cb, LV_EVENT_COVER_CHECK, NULL);
    score = label(parent, FONT_TITLE, 20);
    pop = label(parent, FONT_BODY, 354);
    lv_obj_set_style_text_color(pop, lv_color_white(), 0);
    lv_obj_add_flag(pop, LV_OBJ_FLAG_HIDDEN);
    new_game();
    timer = lv_timer_create(frame_cb, GAME_FRAME_MS, NULL);
}

static void stop(void)
{
    lv_timer_del(timer);
}

static void on_input(input_event_t ev)
{
    if (ev == INPUT_ROTATE_RIGHT || ev == INPUT_ROTATE_LEFT) {
        nectar_move(&g, ev == INPUT_ROTATE_RIGHT ? 1 : -1);
    } else if (ev == INPUT_CLICK) {
        set_state(PAUSED);
    }
}

static void best(char *buf, size_t n)
{
    if (settings_nectar_best() > 0) {
        snprintf(buf, n, "Best %d", settings_nectar_best());
    }
}

const game_t game_hummingbird = {
    .name = "Hummingbird",
    .about = "Sip before the flowers close",
    .how = "Turn to fly up and down,\nor drag anywhere.\nPut the beak in a flower to sip.\nBeat your rival to it.\nClick to pause.",
    .icon = ICON_FLOWER,
    .color = 0xF48FB1,
    .best = best,
    .start = start,
    .stop = stop,
    .on_input = on_input,
    .go_on = go_on,
};
