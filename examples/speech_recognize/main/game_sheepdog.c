// Sheepdog: turn the knob to run the dog round the edge of the field, or touch
// anywhere for it to run there. Sheep walk away from it, so get behind them and
// send them through the gate before sunset. Tap the dog or press the knob to
// bark, which moves every sheep, turns horses round, hurries cows, wakes pigs
// and sends rabbits away. Chase the wolf off by running or barking near it. The
// dog's collar is red when it is ready to bark. Hold to pause. The rules are in
// herd.c.

#include <math.h>
#include <stdio.h>
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "sensecap-watcher.h"
#include "app.h"
#include "apps.h"
#include "games.h"
#include "herd.h"
#include "settings.h"

static const char *TAG = "sheepdog";

#define CX            (DRV_LCD_H_RES / 2)
#define CY            (DRV_LCD_V_RES / 2)
#define MAX_STEP_S    (0.06f)     // a slow frame slows the game down instead of jumping
#define WOOF_SHOW_US  (700000)
#define DUSK_STEPS    (24)        // how often the sky changes colour, as that redraws everything
#define NOTE_SHOW_US  (2200000)
#define SHEEP_SIZE    (20)        // half of what to redraw for each animal
#define DOG_SIZE      (27)
#define BIG_SIZE      (39)
#define SMALL_SIZE    (21)        // chickens and the rabbit
#define TAP_DOG       (44)        // a tap this close to the dog makes it bark
#define TAP_PX        (14)
#define FACES         (32)        // how many ways an animal can face
#define RAIL_DEG      (14)        // about this far between fence posts

typedef enum { PLAYING, PAUSED, DAY_DONE, OVER } state_t;

static herd_t h;
static state_t state;
static lv_obj_t *field, *clock_label, *clock_shadow, *woof, *note;
static lv_timer_t *timer;
static int64_t last_us, woof_us, note_us;
static bool dog_step;
static int dusk_shown;
static int seconds_shown;

typedef struct {
    int x, y;
    int face;  // out of FACES
} place_t;
static place_t sheep_shown[HERD_MAX], block_shown[HERD_BLOCKS], dog_shown, wolf_shown;
static place_t chicken_shown[HERD_CHICKENS], rabbit_shown;
static bool touching, touch_on_dog;
static lv_point_t touch_from;
static int64_t oink_us;

static int frames;
static int64_t playing_from_us, longest_us;

herd_t *game_sheepdog_state(void)
{
    return &h;
}

/* ---------- drawing ---------- */

// What a scene looks like.
static const struct {
    const char *name;
    uint32_t grass;
    uint32_t canopy;   // trees
} looks[HERD_SCENES] = {
    [SCENE_MEADOW] = { "Meadow", 0x4C9A4F, 0x2E7D32 },
    [SCENE_HAY] = { "Hay field", 0x8FA04A, 0x33691E },
    [SCENE_PIGS] = { "Pig farm", 0x7C9A50, 0x33691E },
    [SCENE_WOODS] = { "Wolf woods", 0x6B7F3A, 0xD9731A },
    [SCENE_COWS] = { "Cow pasture", 0x5FA845, 0x2E7D32 },
    [SCENE_HORSE] = { "Horse field", 0xA39A4C, 0x558B2F },
    [SCENE_POND] = { "Duck pond", 0x4FA06B, 0x1B5E20 },
    [SCENE_SNOW] = { "Snowy field", 0x8DB3C9, 0xE8F4FA },
};

// 0 for daylight, up to DUSK_STEPS at sunset. It starts half way through the day.
static int dusk(void)
{
    float t = 1 - h.left_s / h.day_s;
    return t < 0.5f ? 0 : (int)((t - 0.5f) * 2 * DUSK_STEPS);
}

static lv_color_t grass(void)
{
    lv_color_t day = lv_color_hex(looks[h.scene].grass), gold = lv_color_hex(0x8A7F3A), night = lv_color_hex(0x253A55);
    int mix = dusk() * 510 / DUSK_STEPS;  // the first half goes to gold, the second to night
    return mix <= 255 ? lv_color_mix(gold, day, mix) : lv_color_mix(night, gold, LV_MIN(mix - 255, 255));
}

static bool visible(lv_draw_ctx_t *ctx, int x, int y, int half)
{
    return x + half >= ctx->clip_area->x1 && x - half <= ctx->clip_area->x2 &&
           y + half >= ctx->clip_area->y1 && y - half <= ctx->clip_area->y2;
}

// Animals are seen from above and made of circles, so they can face any way.
// Each circle is so far forward (or back) from the middle, and to the side.
typedef struct {
    lv_draw_ctx_t *ctx;
    float x, y, fx, fy;
} body_t;

static body_t body(lv_draw_ctx_t *ctx, const place_t *p)
{
    float a = p->face * 2 * 3.14159265f / FACES;
    return (body_t){ ctx, p->x, p->y, cosf(a), sinf(a) };
}

static void blob(const body_t *b, int forward, int side, int r, lv_color_t color)
{
    int x = (int)lroundf(b->x + forward * b->fx - side * b->fy);
    int y = (int)lroundf(b->y + forward * b->fy + side * b->fx);
    game_box(b->ctx, x - r, y - r, 2 * r, 2 * r, LV_RADIUS_CIRCLE, color);
}

static void blobs(const body_t *b, int forward, int side, int r, lv_color_t color)  // one on each side
{
    blob(b, forward, side, r, color);
    blob(b, forward, -side, r, color);
}

static void draw_sheep(lv_draw_ctx_t *ctx, const place_t *p, bool black)
{
    if (!visible(ctx, p->x, p->y, SHEEP_SIZE)) {
        return;
    }
    body_t b = body(ctx, p);
    lv_color_t wool = lv_color_hex(black ? 0x4B4452 : 0xF7F3E8), face = lv_color_hex(black ? 0x211D26 : 0x3B3440);
    blobs(&b, 9, 7, 3, face);       // ears
    blobs(&b, -6, 5, 7, wool);
    blobs(&b, 3, 5, 7, wool);
    blob(&b, -10, 0, 6, wool);
    blob(&b, 0, 0, 9, wool);
    blob(&b, 12, 0, 6, face);       // head
    blobs(&b, 14, 3, 1, lv_color_white());
    blob(&b, 8, 0, 4, wool);        // a tuft on top
}

static void draw_dog(lv_draw_ctx_t *ctx, const place_t *p)
{
    if (!visible(ctx, p->x, p->y, DOG_SIZE)) {
        return;
    }
    body_t b = body(ctx, p);
    lv_color_t coat = lv_color_hex(0x1C1C22), white = lv_color_white();
    int step = dog_step ? 4 : -4;   // its paws, as it runs
    blob(&b, 8 + step, 8, 3, white);
    blob(&b, 8 - step, -8, 3, white);
    blob(&b, -9 - step, 8, 3, white);
    blob(&b, -9 + step, -8, 3, white);
    blob(&b, -17, 0, 3, coat);      // tail
    blob(&b, -21, 0, 3, white);
    blob(&b, -9, 0, 7, coat);
    blob(&b, -2, 0, 8, coat);
    blob(&b, 5, 0, 7, coat);
    blob(&b, 9, 0, 6, white);       // chest
    blob(&b, 11, 0, 6, h.bark_wait_s > 0 ? COLOR_DIM : COLOR_RED);  // collar
    blobs(&b, 14, 6, 3, coat);      // ears
    blob(&b, 15, 0, 7, coat);
    blob(&b, 19, 0, 4, white);      // face
    blob(&b, 23, 0, 2, coat);
}

static void draw_wolf(lv_draw_ctx_t *ctx, const place_t *p)
{
    if (!visible(ctx, p->x, p->y, BIG_SIZE)) {
        return;
    }
    body_t b = body(ctx, p);
    lv_color_t fur = lv_color_hex(0x78818F), dark = lv_color_hex(0x444C5A), light = lv_color_hex(0xCDD3DC);
    blobs(&b, 8, 8, 3, dark);
    blobs(&b, -10, 8, 3, dark);
    blob(&b, -19, 0, 5, fur);       // tail
    blob(&b, -25, 0, 4, dark);
    blob(&b, -10, 0, 8, fur);
    blob(&b, -1, 0, 9, fur);
    blob(&b, 8, 0, 9, fur);
    blob(&b, -8, 0, 4, dark);       // back
    blob(&b, 1, 0, 5, dark);
    blobs(&b, 14, 8, 4, dark);      // ears
    blobs(&b, 12, 9, 2, dark);
    blob(&b, 18, 0, 8, fur);
    blob(&b, 24, 0, 5, light);
    blob(&b, 28, 0, 2, lv_color_black());
    blobs(&b, 20, 4, 2, lv_color_hex(0xFFD600));
}

static void draw_cow(lv_draw_ctx_t *ctx, const place_t *p)
{
    body_t b = body(ctx, p);
    lv_color_t hide = lv_color_hex(0xFAFAF5), patch = lv_color_hex(0x2A2A2E);
    blob(&b, -26, 2, 2, patch);     // tail
    blob(&b, -11, 0, 13, hide);
    blob(&b, 0, 0, 14, hide);
    blob(&b, 9, 0, 12, hide);
    blob(&b, -12, 6, 6, patch);
    blob(&b, -1, -7, 6, patch);
    blob(&b, 7, 5, 5, patch);
    blobs(&b, 19, 10, 3, patch);    // ears
    blobs(&b, 23, 7, 2, lv_color_hex(0xE0D2A8));  // horns
    blob(&b, 22, 0, 8, hide);
    blob(&b, 22, 4, 3, patch);
    blob(&b, 29, 0, 6, lv_color_hex(0xF4A6B0));   // nose
    blobs(&b, 31, 2, 1, patch);
}

static void draw_horse(lv_draw_ctx_t *ctx, const place_t *p)
{
    body_t b = body(ctx, p);
    lv_color_t hide = lv_color_hex(0x8D5A34), mane = lv_color_hex(0x3A2418);
    blob(&b, -22, 0, 4, mane);      // tail
    blob(&b, -28, 0, 3, mane);
    blob(&b, -11, 0, 11, hide);
    blob(&b, -1, 0, 11, hide);
    blob(&b, 8, 0, 10, hide);
    blob(&b, 16, 0, 7, hide);
    blobs(&b, 23, 5, 2, hide);      // ears
    blob(&b, 23, 0, 6, hide);
    blob(&b, 29, 0, 5, hide);
    blob(&b, 34, 0, 3, lv_color_hex(0xC79A74));
    for (int i = 0; i < 4; i++) {
        blob(&b, 8 + i * 4, 0, 3, mane);
    }
    blob(&b, 27, 0, 2, lv_color_white());
}

static void draw_pig(lv_draw_ctx_t *ctx, const place_t *p, bool asleep)
{
    body_t b = body(ctx, p);
    lv_color_t pink = lv_color_hex(0xF3A0AE), dark = lv_color_hex(0xD9778A), mud = lv_color_hex(0x80583A);
    blob(&b, -17, 1, 2, dark);      // a curly tail
    blob(&b, -19, 4, 2, dark);
    blob(&b, -21, 1, 2, dark);
    blobs(&b, -8, 9, 3, dark);      // feet
    blobs(&b, 6, 9, 3, dark);
    blob(&b, -7, 0, 10, pink);
    blob(&b, 1, 0, 11, pink);
    blob(&b, -8, 5, 4, mud);
    blob(&b, -1, -6, 3, mud);
    blob(&b, 12, 0, 8, pink);
    blobs(&b, 10, 7, 4, dark);      // ears
    blob(&b, 19, 0, 5, dark);       // snout
    blobs(&b, 21, 2, 1, lv_color_hex(0x7A3846));
    if (asleep) {  // a Z, so it is clear why it is not moving
        lv_draw_line_dsc_t line;
        lv_draw_line_dsc_init(&line);
        line.color = lv_color_white();
        line.width = 3;
        lv_point_t z[4] = { { p->x + 15, p->y - 30 }, { p->x + 26, p->y - 30 }, { p->x + 15, p->y - 18 },
                            { p->x + 26, p->y - 18 } };
        for (int i = 0; i < 3; i++) {
            lv_draw_line(ctx, &line, &z[i], &z[i + 1]);
        }
    }
}

static void draw_chicken(lv_draw_ctx_t *ctx, const place_t *p, int i)
{
    if (!visible(ctx, p->x, p->y, SMALL_SIZE)) {
        return;
    }
    static const uint32_t feathers[HERD_CHICKENS] = { 0xFFFFFF, 0xC4692E, 0xF2D08A, 0x4A3A3A };
    static const uint32_t wings[HERD_CHICKENS] = { 0xD9D9D9, 0x8F4319, 0xC79E52, 0x2B2020 };
    lv_color_t body_color = lv_color_hex(feathers[i]), wing = lv_color_hex(wings[i]);
    body_t b = body(ctx, p);
    bool flying = h.chickens[i].fly_s > 0;
    if (flying) {
        // Its shadow, and wings that flap as it goes.
        game_box(ctx, p->x + 3, p->y + 8, 12, 9, LV_RADIUS_CIRCLE, lv_color_darken(grass(), LV_OPA_30));
        int out = (int)(h.chickens[i].fly_s * 14) & 1 ? 12 : 7;
        blobs(&b, -2, out, 4, wing);
        blobs(&b, 0, out - 5, 5, wing);
    }
    blob(&b, -9, 0, 4, wing);       // tail
    blob(&b, -2, 0, 7, body_color);
    if (!flying) {
        blobs(&b, -3, 5, 3, wing);
    }
    blob(&b, 10, 0, 2, lv_color_hex(0xFFA000));  // beak
    blob(&b, 5, 0, 4, body_color);
    blob(&b, 4, 0, 2, lv_color_hex(0xE53935));   // comb
    blob(&b, 7, 0, 1, lv_color_hex(0xE53935));
}

static void draw_rabbit(lv_draw_ctx_t *ctx, const place_t *p)
{
    if (!visible(ctx, p->x, p->y, SMALL_SIZE)) {
        return;
    }
    body_t b = body(ctx, p);
    bool snow = h.scene == SCENE_SNOW;
    lv_color_t fur = lv_color_hex(snow ? 0xFFFFFF : 0xA07B55), dark = lv_color_hex(snow ? 0x9FB4C2 : 0x6B4C31);
    blobs(&b, -7, 6, 4, dark);      // back legs
    blob(&b, -5, 0, 9, fur);
    blob(&b, -14, 0, 4, lv_color_hex(0xFFF8EE));  // a fluffy tail
    for (int i = 0; i < 3; i++) {   // long ears, lying back
        blobs(&b, 5 - i * 4, 4, 3, dark);
        blobs(&b, 5 - i * 4, 4, 1, lv_color_hex(0xF2A9B4));
    }
    blob(&b, 8, 0, 6, fur);
    blob(&b, 14, 0, 1, lv_color_hex(0xF2A9B4));
    blobs(&b, 10, 4, 1, lv_color_black());
}

// Hay and ponds are under the animals, trees are over them.
static void draw_block(lv_draw_ctx_t *ctx, int i, bool over)
{
    const herd_block_t *k = &h.blocks[i];
    const place_t *p = &block_shown[i];
    if (!visible(ctx, p->x, p->y, BIG_SIZE) || over != (k->kind >= HERD_COW || k->kind == HERD_TREE)) {
        return;
    }
    body_t b = body(ctx, p);
    int r = (int)k->r;
    switch (k->kind) {
    case HERD_HAY:  // a round bale on its end, rolled up
        game_box(ctx, p->x - r + 3, p->y - r + 4, 2 * r, 2 * r, LV_RADIUS_CIRCLE, lv_color_darken(grass(), LV_OPA_40));
        for (int ring = 0; r - ring * 3 > 1; ring++) {
            blob(&b, ring % 2, 0, r - ring * 3, lv_color_hex(ring % 2 ? 0xE8C860 : 0xB58D33));
        }
        for (int s = 0; s < 7; s++) {  // loose straw
            float a = s * 0.9f + i;
            int d = r - 2 + s % 3 * 2;
            game_box(ctx, p->x + (int)(cosf(a) * d), p->y + (int)(sinf(a) * d), 4, 2, 0, lv_color_hex(0xF2DB8C));
        }
        break;
    case HERD_TREE: {
        lv_color_t leaves = lv_color_hex(looks[h.scene].canopy);
        lv_color_t shade = lv_color_darken(leaves, LV_OPA_30);
        blob(&b, 8, 0, r - 3, shade);
        blob(&b, -4, 7, r - 3, shade);
        blob(&b, -4, -7, r - 3, shade);
        blob(&b, 3, 5, r - 6, leaves);
        blob(&b, 3, -5, r - 6, leaves);
        blob(&b, -6, 0, r - 6, leaves);
        break;
    }
    case HERD_POND: {
        blob(&b, 0, 0, r, lv_color_hex(0x8FA86A));
        blob(&b, 0, 0, r - 4, lv_color_hex(0x3D8FC4));
        blob(&b, -5, -6, r / 3, lv_color_hex(0x6FB6DE));
        for (int d = 0; d < 2; d++) {  // ducks
            int f = d ? -8 : 7, s = d ? 9 : -2;
            blob(&b, f, s, 5, d ? lv_color_hex(0xFFD54F) : lv_color_white());
            blob(&b, f + 6, s, 3, d ? lv_color_hex(0xFFD54F) : lv_color_hex(0x2E7D32));
            blob(&b, f + 9, s, 1, lv_color_hex(0xFF8F00));
        }
        break;
    }
    case HERD_COW:
        draw_cow(ctx, p);
        break;
    case HERD_HORSE:
        draw_horse(ctx, p);
        break;
    case HERD_PIG:
        draw_pig(ctx, p, k->pig == PIG_NAPS);
        break;
    }
}

static lv_point_t on_fence(float angle)
{
    return (lv_point_t){ CX + (int)(cosf(angle) * HERD_PEN_R), CY + (int)(sinf(angle) * HERD_PEN_R) };
}

static void draw_pen(lv_draw_ctx_t *ctx)
{
    const int r = (int)HERD_PEN_R;
    if (!visible(ctx, CX, CY, r + 8)) {
        return;
    }
    game_box(ctx, CX - r, CY - r, 2 * r, 2 * r, LV_RADIUS_CIRCLE, lv_color_hex(0xC9A850));
    lv_draw_line_dsc_t line;
    lv_draw_line_dsc_init(&line);
    line.color = lv_color_hex(0x7A4E2D);
    line.width = 4;
    float from = h.gate + h.gate_half, span = 2 * 3.14159265f - 2 * h.gate_half;
    int rails = LV_MAX((int)(span * 180 / 3.14159265f / RAIL_DEG), 2);
    lv_point_t last = on_fence(from);
    for (int i = 1; i <= rails; i++) {
        lv_point_t next = on_fence(from + span * i / rails);
        lv_draw_line(ctx, &line, &last, &next);
        if (i < rails) {
            game_box(ctx, next.x - 4, next.y - 4, 8, 8, 3, line.color);
        }
        last = next;
    }
    lv_point_t sides[2] = { on_fence(from), on_fence(from + span) };
    for (int i = 0; i < 2; i++) {
        game_box(ctx, sides[i].x - 6, sides[i].y - 6, 12, 12, 4, lv_color_hex(0xFFF3D6));
    }
}

static void draw_cb(lv_event_t *e)
{
    if (lv_event_get_code(e) == LV_EVENT_COVER_CHECK) {
        lv_event_set_cover_res(e, LV_COVER_RES_COVER);
        return;
    }
    lv_draw_ctx_t *ctx = lv_event_get_draw_ctx(e);
    game_box(ctx, 0, 0, DRV_LCD_H_RES, DRV_LCD_V_RES, 0, grass());
    for (int i = 0; i < h.block_count; i++) {
        draw_block(ctx, i, false);
    }
    draw_pen(ctx);
    for (int i = 0; i < h.count; i++) {
        draw_sheep(ctx, &sheep_shown[i], h.sheep[i].black);
    }
    if (herd_wolf_visible(&h)) {
        draw_wolf(ctx, &wolf_shown);
    }
    if (herd_rabbit_visible(&h)) {
        draw_rabbit(ctx, &rabbit_shown);
    }
    for (int i = 0; i < h.block_count; i++) {
        draw_block(ctx, i, true);
    }
    draw_dog(ctx, &dog_shown);
    for (int i = 0; i < h.chicken_count; i++) {
        draw_chicken(ctx, &chicken_shown[i], i);
    }
}

// Redraws only where an animal was and where it is now.
static void move_to(place_t *p, float x, float y, float face, int size, bool force)
{
    int f = (int)lroundf(face * FACES / (2 * 3.14159265f)) % FACES;
    place_t now = { CX + (int)lroundf(x), CY + (int)lroundf(y), f < 0 ? f + FACES : f };
    if (!force && now.x == p->x && now.y == p->y && now.face == p->face) {
        return;
    }
    lv_area_t was = { p->x - size, p->y - size, p->x + size, p->y + size };
    lv_area_t is = { now.x - size, now.y - size, now.x + size, now.y + size };
    if (LV_ABS(now.x - p->x) < size && LV_ABS(now.y - p->y) < size) {
        _lv_area_join(&is, &is, &was);
    } else {
        lv_obj_invalidate_area(field, &was);  // it jumped, for a new day
    }
    *p = now;
    lv_obj_invalidate_area(field, &is);
}

static void show(void)
{
    static bool ready_shown, wolf_was, rabbit_was, flying[HERD_CHICKENS], asleep[HERD_BLOCKS];
    float x, y;
    for (int i = 0; i < h.count; i++) {
        move_to(&sheep_shown[i], h.sheep[i].x, h.sheep[i].y, h.sheep[i].face, SHEEP_SIZE, false);
    }
    for (int i = 0; i < h.block_count; i++) {
        bool nap = h.blocks[i].kind == HERD_PIG && h.blocks[i].pig == PIG_NAPS;
        move_to(&block_shown[i], h.blocks[i].x, h.blocks[i].y, h.blocks[i].face, BIG_SIZE, nap != asleep[i]);
        asleep[i] = nap;
    }
    for (int i = 0; i < h.chicken_count; i++) {
        const herd_chicken_t *c = &h.chickens[i];
        move_to(&chicken_shown[i], c->x, c->y, c->face, SMALL_SIZE, flying[i] != (c->fly_s > 0));
        flying[i] = c->fly_s > 0;
    }
    bool rabbit = herd_rabbit_visible(&h);
    if (rabbit || rabbit_was) {
        move_to(&rabbit_shown, h.rabbit.x, h.rabbit.y, h.rabbit.face, SMALL_SIZE, rabbit != rabbit_was);
    }
    rabbit_was = rabbit;
    bool wolf = herd_wolf_visible(&h);
    if (wolf || wolf_was) {
        move_to(&wolf_shown, h.wolf.x, h.wolf.y, h.wolf.face, BIG_SIZE, wolf != wolf_was);
    }
    wolf_was = wolf;
    herd_dog_xy(&h, &x, &y);
    bool ready = h.bark_wait_s <= 0;
    bool step = (int)floorf(h.dog * 10 + h.dog_ring / 18) & 1;
    bool changed = ready != ready_shown || step != dog_step;  // its paws can move when it has not
    dog_step = step;
    move_to(&dog_shown, x, y, h.dog_face, DOG_SIZE, changed);
    ready_shown = ready;

    int s = (int)ceilf(h.left_s);
    if (s != seconds_shown) {
        seconds_shown = s;
        lv_label_set_text_fmt(clock_shadow, "%d:%02d", s / 60, s % 60);
        lv_label_set_text_fmt(clock_label, "%d:%02d", s / 60, s % 60);
    }
    if (dusk() != dusk_shown) {
        dusk_shown = dusk();
        lv_obj_invalidate(field);
    }
}

// A line of news at the top.
static void tell(const char *text, uint32_t color)
{
    note_us = esp_timer_get_time();
    lv_label_set_text(note, text);
    lv_obj_set_style_text_color(note, lv_color_hex(color), 0);
    lv_obj_clear_flag(note, LV_OBJ_FLAG_HIDDEN);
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
    touching = false;
    if (s == PLAYING) {
        last_us = playing_from_us = now;
        longest_us = frames = 0;
        return;
    }
    lv_obj_add_flag(woof, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(note, LV_OBJ_FLAG_HIDDEN);
    if (s == PAUSED) {
        game_menu("Play", "Paused");
    } else if (s == DAY_DONE) {
        game_menu("Next day", "All %d are home!\n+%d for time\nScore %d", h.count, h.time_bonus, h.score);
        ESP_LOGI(TAG, "Day %d done with %d s left, score %d", h.day, h.time_bonus, h.score);
    } else {
        bool record = h.score > settings_herd_best();
        if (record) {
            settings_set_herd_best(h.score);
            settings_save();
        }
        game_menu("Play again", "%s\nThe last ones walk\nhome by moonlight\n\nScore %d, best %d",
                  record ? "Sunset. New best!" : "Sunset", h.score, settings_herd_best());
        ESP_LOGI(TAG, "Sunset on day %d, score %d, best %d", h.day, h.score, settings_herd_best());
    }
}

static void begin_day(void)
{
    char text[32];
    seconds_shown = -1;
    dusk_shown = -1;  // redraws everything
    show();
    set_state(PLAYING);
    snprintf(text, sizeof(text), "Day %d, %s", h.day, looks[h.scene].name);
    tell(text, 0xFFFFFF);
}

static void new_game(void)
{
    herd_start(&h, esp_random());
    begin_day();
}

void game_sheepdog_test_day(int day)
{
    herd_set_day(&h, day);
    begin_day();
}

static void bark(void)
{
    if (state != PLAYING || !herd_bark(&h)) {
        return;
    }
    sounds_play_now("Woof");
    float x, y;
    herd_dog_xy(&h, &x, &y);
    woof_us = esp_timer_get_time();
    lv_obj_align(woof, LV_ALIGN_CENTER, (int)(x * 0.72f), (int)(y * 0.72f));
    lv_obj_clear_flag(woof, LV_OBJ_FLAG_HIDDEN);
}

static void go_on(void)
{
    if (state == PAUSED) {
        set_state(PLAYING);
    } else if (state == DAY_DONE) {
        herd_next_day(&h);
        begin_day();
    } else if (state == OVER) {
        new_game();
    }
}

// Touch the field and the dog runs there, or follows a drag. Tap the dog and it
// barks.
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
        touch_from = p;
        touch_on_dog = LV_ABS(p.x - dog_shown.x) < TAP_DOG && LV_ABS(p.y - dog_shown.y) < TAP_DOG;
    }
    if (!touching) {
        return;  // the game stopped or started during this touch
    }
    bool moved = LV_ABS(p.x - touch_from.x) > TAP_PX || LV_ABS(p.y - touch_from.y) > TAP_PX;
    touch_on_dog = touch_on_dog && !moved;
    if (code == LV_EVENT_RELEASED || code == LV_EVENT_PRESS_LOST) {
        touching = false;
        if (code == LV_EVENT_RELEASED && touch_on_dog) {
            bark();
        }
    } else if (state == PLAYING && !touch_on_dog) {
        herd_go(&h, p.x - CX, p.y - CY);
    }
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
    int events = herd_step(&h, dt);
    show();
    if (now - woof_us > WOOF_SHOW_US) {
        lv_obj_add_flag(woof, LV_OBJ_FLAG_HIDDEN);
    }
    if (now - note_us > NOTE_SHOW_US) {
        lv_obj_add_flag(note, LV_OBJ_FLAG_HIDDEN);
    }
    if (events & HERD_WOLF_HERE) {
        tell("A wolf! Chase it off", 0xFFD600);
        sounds_play_named("Howl");
    } else if (events & HERD_WOLF_GONE) {
        char text[32];
        snprintf(text, sizeof(text), "Good dog! +%d", HERD_WOLF_POINTS);
        tell(text, 0xFFFFFF);
    } else if (events & HERD_GOT_OUT) {
        tell(h.got_out == 1 ? "One got out!" : "Two got out!", 0xFFD600);
        sounds_play_named("Baa");
    } else if (events & HERD_RABBIT_HERE) {
        tell("A rabbit! Quick, bark", 0xFFD600);
    } else if (events & HERD_CHASE) {
        tell("After that rabbit!", 0xFFD600);
    } else if (events & HERD_RABBIT_GONE) {
        char text[32];
        snprintf(text, sizeof(text), "Off it hops! +%d", HERD_RABBIT_POINTS);
        tell(text, 0xFFFFFF);
    } else if (events & HERD_NAP) {
        tell("A pig is napping in the gate", 0xFFD600);
    }
    if ((events & HERD_OINK) && now - oink_us > 800000) {
        oink_us = now;
        sounds_play_named("Oink");
    } else if (events & HERD_CLUCK) {
        sounds_play_named("Cluck");
    }
    if (events & HERD_ALL_HOME) {
        sounds_play_named("Success");
        set_state(DAY_DONE);
    } else if (events & HERD_SUNSET) {
        sounds_play_named("Chime");
        set_state(OVER);
    } else if (events & HERD_ONE_HOME) {
        sounds_play_named(esp_random() & 1 ? "Baa" : "Lamb");
    }
}

// How long is left, at the bottom. The shadow keeps it clear of grass and snow.
static lv_obj_t *clock_text(lv_obj_t *parent, int offset, lv_color_t color)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, FONT_TITLE, 0);
    lv_obj_set_style_text_color(l, color, 0);
    lv_obj_align(l, LV_ALIGN_BOTTOM_MID, offset, -16 + offset);
    return l;
}

// Text on a dark background, as white sheep walk under it.
static lv_obj_t *banner(lv_obj_t *parent, int y)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, FONT_BODY, 0);
    lv_obj_set_style_text_color(l, lv_color_white(), 0);
    lv_obj_set_style_bg_color(l, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(l, LV_OPA_60, 0);
    lv_obj_set_style_radius(l, 14, 0);
    lv_obj_set_style_pad_hor(l, 12, 0);
    lv_obj_set_style_pad_ver(l, 3, 0);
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
    lv_obj_add_flag(field, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(field, draw_cb, LV_EVENT_DRAW_MAIN, NULL);
    lv_obj_add_event_cb(field, draw_cb, LV_EVENT_COVER_CHECK, NULL);
    lv_obj_add_flag(field, LV_OBJ_FLAG_PRESS_LOCK);
    lv_obj_clear_flag(field, LV_OBJ_FLAG_SCROLL_CHAIN | LV_OBJ_FLAG_GESTURE_BUBBLE);
    lv_obj_add_event_cb(field, touch_cb, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(field, touch_cb, LV_EVENT_PRESSING, NULL);
    lv_obj_add_event_cb(field, touch_cb, LV_EVENT_RELEASED, NULL);
    lv_obj_add_event_cb(field, touch_cb, LV_EVENT_PRESS_LOST, NULL);

    clock_shadow = clock_text(parent, 2, lv_color_hex(0x1A2A1C));
    clock_label = clock_text(parent, 0, lv_color_white());
    note = banner(parent, 44);
    woof = lv_label_create(parent);
    lv_obj_set_style_text_font(woof, FONT_BODY, 0);
    lv_obj_set_style_text_color(woof, lv_color_white(), 0);
    lv_label_set_text(woof, "Woof!");
    lv_obj_add_flag(woof, LV_OBJ_FLAG_HIDDEN);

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
        herd_turn(&h, ev == INPUT_ROTATE_RIGHT ? 1 : -1);
    } else if (ev == INPUT_PRESS_DOWN) {
        bark();  // not on the click, which only comes once it cannot be a double click
    } else if (ev == INPUT_LONG_PRESS) {
        set_state(PAUSED);
    }
}

static void best(char *buf, size_t n)
{
    if (settings_herd_best() > 0) {
        snprintf(buf, n, "Best %d", settings_herd_best());
    }
}

const game_t game_sheepdog = {
    .name = "Sheepdog",
    .about = "Get them home by sunset",
    .how = "Turn to run round the edge,\nor touch where to run.\nPress, or tap the dog, to bark.\nHold to pause.",
    .icon = ICON_SHEEP,
    .color = 0xF7F3E8,
    .best = best,
    .start = start,
    .stop = stop,
    .on_input = on_input,
    .go_on = go_on,
};
