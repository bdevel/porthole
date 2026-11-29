// Sheepdog: turn the knob to run the dog round the edge of the field. Sheep
// walk away from it, so get behind them and send them through the gate before
// sunset. Tap the screen or press the knob to bark, which moves every sheep,
// turns horses round and hurries cows. Chase the wolf off by running or
// barking near it. The dog's collar is red when it is ready to bark. Hold to
// pause. The rules are in herd.c.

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
#define IGNORE_US     (700000)    // a click this soon after the game stops was meant as a bark
#define DUSK_STEPS    (24)        // how often the sky changes colour, as that redraws everything
#define NOTE_SHOW_US  (2200000)
#define SHEEP_SIZE    (20)        // half of what to redraw for each animal
#define DOG_SIZE      (27)
#define BIG_SIZE      (39)
#define FACES         (32)        // how many ways an animal can face
#define RAIL_DEG      (14)        // about this far between fence posts

typedef enum { PLAYING, PAUSED, DAY_DONE, OVER } state_t;

static herd_t h;
static state_t state;
static lv_obj_t *field, *info, *panel, *woof, *note;
static lv_timer_t *timer;
static int64_t last_us, woof_us, note_us, stopped_us;
static bool dog_step;
static int dusk_shown;
static int info_home, info_seconds;

typedef struct {
    int x, y;
    int face;  // out of FACES
} place_t;
static place_t sheep_shown[HERD_MAX], block_shown[HERD_BLOCKS], dog_shown, wolf_shown;

static int frames;
static int64_t playing_from_us, longest_us;

herd_t *game_sheepdog_state(void)
{
    return &h;
}

/* ---------- drawing ---------- */

// What a scene looks like. Things on the ground are flowers, leaves, snow...
static const struct {
    const char *name;
    uint32_t grass;
    uint32_t specks[3];
    uint32_t canopy;   // trees
} looks[HERD_SCENES] = {
    [SCENE_MEADOW] = { "Meadow", 0x4C9A4F, { 0xFFFFFF, 0xFFE082, 0xF8BBD0 }, 0x2E7D32 },
    [SCENE_ROCKS] = { "Rocky hill", 0x7A9A58, { 0x5F7A45, 0x9DB07A, 0xC5CBB0 }, 0x33691E },
    [SCENE_WOODS] = { "Wolf woods", 0x6B7F3A, { 0xE65100, 0xFFB300, 0xBF360C }, 0xD9731A },
    [SCENE_COWS] = { "Cow pasture", 0x5FA845, { 0xFFEB3B, 0x3F7F2D, 0xFFFFFF }, 0x2E7D32 },
    [SCENE_HORSE] = { "Horse field", 0xA39A4C, { 0x7F7636, 0xD8CE85, 0xE57373 }, 0x558B2F },
    [SCENE_POND] = { "Duck pond", 0x4FA06B, { 0xB39DDB, 0xFFFFFF, 0x2F7A4B }, 0x1B5E20 },
    [SCENE_SNOW] = { "Snowy field", 0x8DB3C9, { 0xFFFFFF, 0xFFFFFF, 0xC9E3F0 }, 0xE8F4FA },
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

// Rocks and ponds are under the animals, trees are over them.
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
    case HERD_ROCK:
        blob(&b, 2, 3, r, lv_color_hex(0x5B6068));
        blob(&b, 0, 0, r - 1, lv_color_hex(0x8B919B));
        blob(&b, -4, -4, r / 2, lv_color_hex(0xB2B8C1));
        if (h.scene == SCENE_SNOW) {
            blob(&b, -2, -2, r * 2 / 3, lv_color_white());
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
    for (uint32_t i = 0; i < 60; i++) {
        uint32_t r = game_hash(i + 300 + h.day * 100);
        int size = 3 + (r >> 28) % 2;
        game_box(ctx, 30 + r % 350, 30 + (r >> 12) % 350, size, size, 0, lv_color_hex(looks[h.scene].specks[i % 3]));
    }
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
    for (int i = 0; i < h.block_count; i++) {
        draw_block(ctx, i, true);
    }
    draw_dog(ctx, &dog_shown);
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
    static bool ready_shown, wolf_was;
    float x, y;
    for (int i = 0; i < h.count; i++) {
        move_to(&sheep_shown[i], h.sheep[i].x, h.sheep[i].y, h.sheep[i].face, SHEEP_SIZE, false);
    }
    for (int i = 0; i < h.block_count; i++) {
        move_to(&block_shown[i], h.blocks[i].x, h.blocks[i].y, h.blocks[i].face, BIG_SIZE, false);
    }
    bool wolf = herd_wolf_visible(&h);
    if (wolf || wolf_was) {
        move_to(&wolf_shown, h.wolf.x, h.wolf.y, h.wolf.face, BIG_SIZE, wolf != wolf_was);
    }
    wolf_was = wolf;
    herd_dog_xy(&h, &x, &y);
    bool ready = h.bark_wait_s <= 0;
    dog_step = (int)floorf(h.dog * 10) & 1;
    move_to(&dog_shown, x, y, h.dog_face, DOG_SIZE, ready != ready_shown);
    ready_shown = ready;

    int s = (int)ceilf(h.left_s);
    if (h.home != info_home || s != info_seconds) {
        info_home = h.home;
        info_seconds = s;
        lv_label_set_text_fmt(info, "Day %d    %d of %d    %d:%02d", h.day, h.home, h.count, s / 60, s % 60);
    }
    if (dusk() != dusk_shown) {
        dusk_shown = dusk();
        lv_obj_invalidate(field);
    }
}

// A line of news under the day and the time.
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
    if (s == PLAYING) {
        lv_obj_add_flag(panel, LV_OBJ_FLAG_HIDDEN);
        last_us = playing_from_us = now;
        longest_us = frames = 0;
        return;
    }
    stopped_us = now;
    lv_obj_add_flag(woof, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(note, LV_OBJ_FLAG_HIDDEN);
    if (s == PAUSED) {
        lv_label_set_text(panel, "Paused\n\nClick to go on\nHold for the list");
    } else if (s == DAY_DONE) {
        lv_label_set_text_fmt(panel, "All %d are home!\n+%d for time\nScore %d\n\nClick for day %d", h.count,
                              h.time_bonus, h.score, h.day + 1);
        ESP_LOGI(TAG, "Day %d done with %d s left, score %d", h.day, h.time_bonus, h.score);
    } else {
        bool record = h.score > settings_herd_best();
        if (record) {
            settings_set_herd_best(h.score);
            settings_save();
        }
        lv_label_set_text_fmt(panel, "%s\nThe last ones walk\nhome by moonlight\n\nScore %d, best %d\n\nClick to play again\nHold for the list",
                              record ? "Sunset. New best!" : "Sunset", h.score, settings_herd_best());
        ESP_LOGI(TAG, "Sunset on day %d, score %d, best %d", h.day, h.score, settings_herd_best());
    }
    lv_obj_clear_flag(panel, LV_OBJ_FLAG_HIDDEN);
}

static void begin_day(void)
{
    info_seconds = -1;
    dusk_shown = -1;  // redraws everything
    show();
    set_state(PLAYING);
    tell(looks[h.scene].name, 0xFFFFFF);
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
    sounds_play_named("Woof");
    float x, y;
    herd_dog_xy(&h, &x, &y);
    woof_us = esp_timer_get_time();
    lv_obj_align(woof, LV_ALIGN_CENTER, (int)(x * 0.72f), (int)(y * 0.72f));
    lv_obj_clear_flag(woof, LV_OBJ_FLAG_HIDDEN);
}

static void touch_cb(lv_event_t *e)
{
    bark();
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
    }
    if (events & HERD_ALL_HOME) {
        sounds_play_named("Success");
        set_state(DAY_DONE);
    } else if (events & HERD_SUNSET) {
        sounds_play_named("Chime");
        set_state(OVER);
    } else if (events & HERD_ONE_HOME) {
        sounds_play_named("Baa");
    }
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
    lv_obj_add_event_cb(field, touch_cb, LV_EVENT_PRESSED, NULL);

    info = banner(parent, 44);
    note = banner(parent, 78);
    woof = lv_label_create(parent);
    lv_obj_set_style_text_font(woof, FONT_BODY, 0);
    lv_obj_set_style_text_color(woof, lv_color_white(), 0);
    lv_label_set_text(woof, "Woof!");
    lv_obj_add_flag(woof, LV_OBJ_FLAG_HIDDEN);
    panel = game_panel(parent);

    new_game();
    timer = lv_timer_create(frame_cb, GAME_FRAME_MS, NULL);
}

static void stop(void)
{
    lv_timer_del(timer);
}

static bool on_input(input_event_t ev)
{
    if (state == PLAYING) {
        if (ev == INPUT_ROTATE_RIGHT || ev == INPUT_ROTATE_LEFT) {
            herd_turn(&h, ev == INPUT_ROTATE_RIGHT ? 1 : -1);
        } else if (ev == INPUT_PRESS_DOWN) {
            bark();  // not on the click, which only comes once it cannot be a double click
        } else if (ev == INPUT_LONG_PRESS) {
            set_state(PAUSED);
        }
    } else if (ev == INPUT_LONG_PRESS) {
        return false;
    } else if (ev == INPUT_CLICK && esp_timer_get_time() - stopped_us > IGNORE_US) {
        if (state == PAUSED) {
            set_state(PLAYING);
        } else if (state == DAY_DONE) {
            herd_next_day(&h);
            begin_day();
        } else {
            new_game();
        }
    }
    return true;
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
    .icon = ICON_SHEEP,
    .color = 0xF7F3E8,
    .best = best,
    .start = start,
    .stop = stop,
    .on_input = on_input,
};
