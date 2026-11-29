// Games: turn to choose one, click to play. Each game says how to leave it, and
// a double click goes to the home screen as usual.

#include <math.h>
#include <string.h>
#include "sensecap-watcher.h"
#include "app.h"
#include "apps.h"
#include "games.h"
#include "messages.h"

static const game_t *const games[] = { &game_drive, &game_pairs, &game_sheepdog, &game_hummingbird };
#define GAME_COUNT ((int)(sizeof(games) / sizeof(games[0])))

static lv_obj_t *page, *icon, *name, *about, *best, *dots;
static int sel;
static const game_t *playing;  // NULL while the list is showing

/* ---------- shared by the games ---------- */

bool game_covered(void)
{
    return lv_obj_get_child_cnt(lv_layer_sys()) > 0 || ask_is_open();
}

lv_obj_t *game_panel(lv_obj_t *parent)
{
    lv_obj_t *p = lv_label_create(parent);
    lv_obj_set_style_text_font(p, FONT_BODY, 0);
    lv_obj_set_style_text_align(p, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_bg_color(p, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(p, LV_OPA_80, 0);
    lv_obj_set_style_radius(p, 24, 0);
    lv_obj_set_style_pad_all(p, 22, 0);
    lv_obj_align(p, LV_ALIGN_CENTER, 0, 10);
    lv_obj_add_flag(p, LV_OBJ_FLAG_HIDDEN);
    return p;
}

void game_box(lv_draw_ctx_t *ctx, int x, int y, int w, int h, int radius, lv_color_t color)
{
    lv_area_t a = { x, y, x + w - 1, y + h - 1 };
    const lv_area_t *clip = ctx->clip_area;
    if (a.y2 < clip->y1 || a.y1 > clip->y2 || a.x2 < clip->x1 || a.x1 > clip->x2) {
        return;  // LVGL draws in strips, so most things are outside
    }
    lv_draw_rect_dsc_t r;
    lv_draw_rect_dsc_init(&r);
    r.bg_color = color;
    r.bg_opa = LV_OPA_COVER;
    r.radius = radius;
    lv_draw_rect(ctx, &r, &a);
}

#define DOT_R         (195)      // from the middle of the screen
#define DOT_FROM_DEG  (138)      // lower left, going round to
#define DOT_TO_DEG    (42)       // lower right, where 90 is the bottom

void game_gauge(lv_draw_ctx_t *ctx, int lit, const uint32_t colors[3], uint32_t off)
{
    static lv_point_t dots[GAME_DOTS];
    for (int i = 0; dots[0].x == 0 && i < GAME_DOTS; i++) {  // from the last to the first, which is set when all are
        int n = GAME_DOTS - 1 - i;
        float a = (DOT_FROM_DEG + (float)(DOT_TO_DEG - DOT_FROM_DEG) * n / (GAME_DOTS - 1)) * 3.14159265f / 180;
        dots[n] = (lv_point_t){ DRV_LCD_H_RES / 2 + (int)(cosf(a) * DOT_R), DRV_LCD_V_RES / 2 + (int)(sinf(a) * DOT_R) };
    }
    for (int i = 0; i < GAME_DOTS; i++) {
        uint32_t color = colors[i < GAME_DOTS * 5 / 10 ? 0 : (i < GAME_DOTS * 8 / 10 ? 1 : 2)];
        lv_color_t c = lv_color_hex(i < lit ? color : off);
        game_box(ctx, dots[i].x - 5, dots[i].y - 3, 10, 6, 0, c);  // looks round, and is much quicker than a circle
        game_box(ctx, dots[i].x - 3, dots[i].y - 5, 6, 10, 0, c);
    }
}

uint32_t game_hash(uint32_t n)
{
    n = (n ^ 61) ^ (n >> 16);
    n *= 9;
    n ^= n >> 4;
    n *= 0x27D4EB2D;
    return n ^ (n >> 15);
}

/* ---------- the list ---------- */

static lv_obj_t *text(const lv_font_t *font, lv_color_t color, int y)
{
    lv_obj_t *l = lv_label_create(page);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, color, 0);
    lv_obj_align(l, LV_ALIGN_CENTER, 0, y);
    return l;
}

static void draw_list(void)
{
    const game_t *g = games[sel];
    lv_label_set_text(name, g->name);
    lv_label_set_text(about, g->about);
    char b[32] = "", d[32] = "";
    g->best(b, sizeof(b));
    lv_label_set_text(best, b);
    lv_obj_set_style_text_color(best, lv_color_hex(g->color), 0);
    icon_obj_set(icon, g->icon, lv_color_hex(g->color), 100);
    for (int i = 0; i < GAME_COUNT && i < 10; i++) {
        strcat(d, i == sel ? LV_SYMBOL_BULLET " " : "- ");
    }
    lv_label_set_text(dots, d);
}

static void show_list(void)
{
    lv_obj_clean(page);
    icon = icon_obj_create(page, 150, ICON_GAMES, COLOR_TEXT);
    lv_obj_align(icon, LV_ALIGN_CENTER, 0, -70);
    name = text(FONT_TITLE, COLOR_TEXT, 25);
    about = text(FONT_BODY, COLOR_DIM, 62);
    best = text(FONT_BODY, COLOR_TEXT, 94);
    dots = text(LV_FONT_DEFAULT, COLOR_DIM, 122);
    lv_obj_t *hint = text(LV_FONT_DEFAULT, COLOR_DIM, 148);
    lv_label_set_text(hint, GAME_COUNT > 1 ? "Turn to choose, click to play" : "Click to play");
    draw_list();
}

static void enter(lv_obj_t *scr)
{
    playing = NULL;
    page = lv_obj_create(scr);
    lv_obj_remove_style_all(page);
    lv_obj_set_size(page, LV_PCT(100), LV_PCT(100));
    lv_obj_clear_flag(page, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    show_list();
}

static void leave(void)
{
    if (playing) {
        playing->stop();
        playing = NULL;
        lv_timer_set_period(_lv_disp_get_refr_timer(NULL), LV_DISP_DEF_REFR_PERIOD);
    }
}

static void on_input(input_event_t ev)
{
    if (playing) {
        if (!playing->on_input(ev)) {
            leave();
            show_list();
        }
    } else if (ev == INPUT_ROTATE_RIGHT || ev == INPUT_ROTATE_LEFT) {
        sel = (sel + (ev == INPUT_ROTATE_RIGHT ? 1 : GAME_COUNT - 1)) % GAME_COUNT;
        draw_list();
    } else if (ev == INPUT_CLICK) {
        lv_obj_clean(page);
        playing = games[sel];
        playing->start(page);
        lv_timer_set_period(_lv_disp_get_refr_timer(NULL), GAME_FRAME_MS);  // smoother than the usual
    }
}

const app_t app_games = {
    .name = "Games",
    .icon = ICON_GAMES,
    .color = 0x00E5FF,
    .enter = enter,
    .leave = leave,
    .on_input = on_input,
};
