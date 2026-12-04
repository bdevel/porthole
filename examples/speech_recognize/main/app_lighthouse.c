// Lighthouse: a first look at the island the story screen saver will show.
// For now it only shows sample scenes, standing still.
//
//   turn   another scene
//   click  closer or further away

#include <stdio.h>
#include "app.h"
#include "apps.h"
#include "isle.h"

#define CAPTION_MS (2500)

typedef struct {
    const char *name;
    void (*set)(isle_t *s);
} sample_t;

static void gull(isle_t *s, float x, float y, bool flying, int flap, int facing)
{
    s->gulls[s->gull_count++] = (isle_gull_t){ x, y, flying, flap, facing };
}

static void morning(isle_t *s)
{
    s->minute = 7 * 60 + 10, s->pose = KEEPER_SWEEP, s->keeper_x = 166, s->smoke = true, s->seed = 1;
    gull(s, 335, 252, false, 0, -1);
    s->boat = BOAT_SAIL, s->boat_x = 345;
}

static void midday(isle_t *s)
{
    s->minute = 12 * 60 + 30, s->pose = KEEPER_FISH, s->keeper_x = 292, s->keeper_y = 262, s->seed = 2, s->cloud_shift = 40;
    s->boat = BOAT_FISHING, s->boat_x = 345;
    gull(s, 200, 110, true, 0, 1);
    gull(s, 232, 124, true, 2, 1);
    s->fish_x = 140, s->fish_phase = 4;
}

static void sunset(isle_t *s)
{
    s->minute = 18 * 60 + 55, s->pose = KEEPER_SIT, s->keeper_x = 322, s->keeper_y = 262, s->seed = 3, s->cloud_shift = 90;
    s->boat = BOAT_FERRY, s->boat_x = 250;
    gull(s, 280, 170, true, 1, -1);
}

static void night(isle_t *s)
{
    s->minute = 22 * 60 + 30, s->pose = KEEPER_LANTERN, s->keeper_x = 172, s->keeper_facing = -1, s->seed = 4, s->cloud_shift = 140;
    s->boat = BOAT_FISHING, s->boat_x = 345;
}

static void winter(isle_t *s)
{
    s->minute = 15 * 60 + 40, s->winter = true, s->pose = KEEPER_WAVE, s->keeper_x = 172, s->smoke = true, s->seed = 5;
    s->cloud_shift = 20;
    gull(s, 335, 252, false, 0, -1);
}

static void bottle(isle_t *s)
{
    s->minute = 9 * 60 + 5, s->pose = KEEPER_STAND, s->keeper_x = 100, s->keeper_y = 258, s->keeper_facing = -1;
    s->bottle = true, s->seed = 6, s->cloud_shift = 55;
}

static void letter(isle_t *s)
{
    s->minute = 9 * 60 + 20, s->pose = KEEPER_READ, s->keeper_x = 88, s->keeper_y = 258, s->seed = 6, s->cloud_shift = 60;
    s->whale_x = 300;
    gull(s, 120, 70, true, 0, -1);
}

static const sample_t samples[] = {
    { "Morning", morning }, { "Midday", midday }, { "Sunset", sunset }, { "Night", night },
    { "Winter", winter },   { "A bottle", bottle }, { "A letter, and a whale", letter },
};
#define SAMPLES ((int)(sizeof(samples) / sizeof(samples[0])))

static int shown;
static bool close_up = true;
static isle_t scene;
static lv_obj_t *field, *caption;
static lv_timer_t *caption_timer;

static void draw_cb(lv_event_t *e)
{
    if (lv_event_get_code(e) == LV_EVENT_COVER_CHECK) {
        lv_event_set_cover_res(e, LV_COVER_RES_COVER);
        return;
    }
    isle_draw(lv_event_get_draw_ctx(e), &scene);
}

static void hide_caption(lv_timer_t *t)
{
    lv_obj_add_flag(caption, LV_OBJ_FLAG_HIDDEN);
    caption_timer = NULL;
}

static void show(void)
{
    isle_init(&scene);
    samples[shown].set(&scene);
    scene.zoom = close_up ? 1.3f : 1;
    lv_obj_invalidate(field);
    lv_label_set_text_fmt(caption, "%s\n%s, %d of %d", samples[shown].name, close_up ? "close" : "wide", shown + 1, SAMPLES);
    lv_obj_clear_flag(caption, LV_OBJ_FLAG_HIDDEN);
    if (caption_timer) {
        lv_timer_reset(caption_timer);
    } else {
        caption_timer = lv_timer_create(hide_caption, CAPTION_MS, NULL);
        lv_timer_set_repeat_count(caption_timer, 1);
    }
}

static void enter(lv_obj_t *scr)
{
    field = lv_obj_create(scr);
    lv_obj_remove_style_all(field);
    lv_obj_set_size(field, LV_PCT(100), LV_PCT(100));
    lv_obj_add_event_cb(field, draw_cb, LV_EVENT_DRAW_MAIN, NULL);
    lv_obj_add_event_cb(field, draw_cb, LV_EVENT_COVER_CHECK, NULL);
    caption = lv_label_create(scr);
    lv_obj_set_style_text_font(caption, FONT_BODY, 0);
    lv_obj_set_style_text_color(caption, lv_color_white(), 0);
    lv_obj_set_style_text_align(caption, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_bg_color(caption, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(caption, LV_OPA_50, 0);
    lv_obj_set_style_radius(caption, 12, 0);
    lv_obj_set_style_pad_hor(caption, 12, 0);
    lv_obj_set_style_pad_ver(caption, 4, 0);
    lv_obj_align(caption, LV_ALIGN_BOTTOM_MID, 0, -40);
    caption_timer = NULL;
    show();
}

static void leave(void)
{
    if (caption_timer) {
        lv_timer_del(caption_timer);
        caption_timer = NULL;
    }
}

static void on_input(input_event_t ev)
{
    if (ev == INPUT_ROTATE_RIGHT || ev == INPUT_ROTATE_LEFT) {
        shown = (shown + (ev == INPUT_ROTATE_RIGHT ? 1 : SAMPLES - 1)) % SAMPLES;
        show();
    } else if (ev == INPUT_CLICK) {
        close_up = !close_up;
        show();
    }
}

const app_t app_lighthouse = {
    .name = "Lighthouse",
    .icon = ICON_LIGHTHOUSE,
    .color = 0xE53935,
    .enter = enter,
    .leave = leave,
    .on_input = on_input,
};
