// Games: turn to choose one and click. A start screen says what the controls
// are. It has a choice of Play or Exit, and so does every game when it is
// paused or over: turn to choose and click, or tap one. Exit goes back to the
// list. A double click goes to the home screen as usual, except while Geode is
// being played.

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "esp_timer.h"
#include "sensecap-watcher.h"
#include "app.h"
#include "apps.h"
#include "games.h"
#include "messages.h"
#include "touch.h"

static const game_t *const games[] = { &game_drive, &game_pairs, &game_sheepdog, &game_hummingbird, &game_geode };
#define GAME_COUNT ((int)(sizeof(games) / sizeof(games[0])))

static lv_obj_t *page, *icon, *name, *about, *best, *dots;
static int sel;
static const game_t *playing;  // NULL while the list or a start screen is showing
static bool ready;             // the start screen is showing

/* ---------- shared by the games ---------- */

bool game_covered(void)
{
    return lv_obj_get_child_cnt(lv_layer_sys()) > 0 || ask_is_open();
}

/* The menu */

#define SETTLE_US (400000)  // anything this soon was meant for the game

static lv_obj_t *row, *choice[2];  // row is NULL when there is no menu
static int choices, chosen;
static int64_t menu_us, settle_us, press_us;

static void choose(int which);

bool game_menu_open(void)
{
    return row != NULL;
}

static void draw_choices(void)
{
    for (int i = 0; i < choices; i++) {
        lv_obj_set_style_bg_color(choice[i], i == chosen ? COLOR_TEXT : lv_color_hex(0x2C3338), 0);
        lv_obj_set_style_text_color(choice[i], i == chosen ? lv_color_black() : COLOR_TEXT, 0);
    }
}

static void choose_async(void *which)
{
    if (row) {
        choose((int)(intptr_t)which);
    }
}

static void choice_tap_cb(lv_event_t *e)
{
    if (esp_timer_get_time() - menu_us > settle_us) {
        lv_async_call(choose_async, lv_event_get_user_data(e));  // as it deletes what was tapped
    }
}

static void row_deleted_cb(lv_event_t *e)
{
    if (lv_event_get_target(e) == row) {
        row = NULL;
    }
}

// The last choice is always Exit.
static void add_choices(lv_obj_t *parent, const char *go)
{
    row = lv_obj_create(parent);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_column(row, 14, 0);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(row, row_deleted_cb, LV_EVENT_DELETE, NULL);
    const char *names[2] = { go ? go : "Exit", "Exit" };
    choices = go ? 2 : 1;
    chosen = 0;
    for (int i = 0; i < choices; i++) {
        int which = go ? i : 1;
        lv_obj_t *c = lv_label_create(row);
        lv_label_set_text(c, names[i]);
        lv_obj_set_style_text_font(c, FONT_BODY, 0);
        lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(c, 22, 0);
        lv_obj_set_style_pad_hor(c, 20, 0);
        lv_obj_set_style_pad_ver(c, 10, 0);
        lv_obj_set_ext_click_area(c, 6);
        lv_obj_add_flag(c, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(c, choice_tap_cb, LV_EVENT_SHORT_CLICKED, (void *)(intptr_t)which);
        choice[i] = c;
    }
    draw_choices();
    menu_us = esp_timer_get_time();
    settle_us = 0;
}

void game_menu(const char *go, const char *text, ...)
{
    if (row) {
        lv_obj_del(lv_obj_get_parent(row));
    }
    char s[160];
    va_list args;
    va_start(args, text);
    vsnprintf(s, sizeof(s), text, args);
    va_end(args);
    lv_obj_t *box = lv_obj_create(page);
    lv_obj_remove_style_all(box);
    lv_obj_set_size(box, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(box, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(box, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_bg_color(box, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(box, LV_OPA_80, 0);
    lv_obj_set_style_radius(box, 28, 0);
    lv_obj_set_style_pad_all(box, 22, 0);
    lv_obj_set_style_pad_row(box, 18, 0);
    lv_obj_clear_flag(box, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_center(box);
    lv_obj_t *l = lv_label_create(box);
    lv_obj_set_style_text_font(l, FONT_BODY, 0);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text(l, s);
    add_choices(box, go);
    settle_us = SETTLE_US;
}

static void menu_input(input_event_t ev)
{
    if (esp_timer_get_time() - menu_us < settle_us) {
        return;
    }
    if (ev == INPUT_ROTATE_RIGHT || ev == INPUT_ROTATE_LEFT) {
        chosen = LV_CLAMP(0, chosen + (ev == INPUT_ROTATE_RIGHT ? 1 : -1), choices - 1);
        draw_choices();
    } else if (ev == INPUT_CLICK && press_us > menu_us + settle_us) {  // a click comes some time after its press
        choose(choices == 1 ? 1 : chosen);
    }
}

/* Touch */

static void (*touch_drag)(int dy);

static void game_touch_cb(lv_event_t *e)
{
    static int last_y;
    lv_indev_t *indev = lv_indev_get_act();
    if (indev == NULL) {
        return;
    }
    lv_point_t p;
    lv_indev_get_point(indev, &p);
    if (lv_event_get_code(e) == LV_EVENT_PRESSING && p.y != last_y) {
        touch_drag(p.y - last_y);
    }
    last_y = p.y;
}

void game_touch(lv_obj_t *field, void (*drag)(int dy))
{
    touch_drag = drag;
    lv_obj_add_flag(field, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_PRESS_LOCK);
    lv_obj_clear_flag(field, LV_OBJ_FLAG_SCROLL_CHAIN | LV_OBJ_FLAG_GESTURE_BUBBLE);
    lv_obj_add_event_cb(field, game_touch_cb, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(field, game_touch_cb, LV_EVENT_PRESSING, NULL);
}

/* Drawing */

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

static void play(void)
{
    ready = false;
    lv_obj_clean(page);
    playing = games[sel];
    playing->start(page);
    touch_set_period(GAME_FRAME_MS);
    lv_timer_set_period(_lv_disp_get_refr_timer(NULL), GAME_FRAME_MS);  // smoother than the usual
}

static void show_start(void)
{
    const game_t *g = games[sel];
    ready = true;
    lv_obj_clean(page);
    lv_obj_t *small = icon_obj_create(page, 76, g->icon, lv_color_hex(g->color));
    lv_obj_align(small, LV_ALIGN_CENTER, 0, -140);
    lv_label_set_text(text(FONT_TITLE, lv_color_hex(g->color), -86), g->name);
    lv_obj_t *how = text(FONT_BODY, COLOR_TEXT, 8);
    lv_obj_set_style_text_align(how, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_line_space(how, 5, 0);
    lv_label_set_text(how, g->how);
    add_choices(page, "Play");
    lv_obj_align(row, LV_ALIGN_CENTER, 0, 128);
}

static void show_list(void)
{
    ready = false;
    lv_obj_clean(page);
    icon = icon_obj_create(page, 150, ICON_GAMES, COLOR_TEXT);
    lv_obj_align(icon, LV_ALIGN_CENTER, 0, -70);
    name = text(FONT_TITLE, COLOR_TEXT, 25);
    about = text(FONT_BODY, COLOR_DIM, 62);
    best = text(FONT_BODY, COLOR_TEXT, 94);
    dots = text(LV_FONT_DEFAULT, COLOR_DIM, 122);
    lv_obj_t *hint = text(LV_FONT_DEFAULT, COLOR_DIM, 157);
    lv_obj_set_style_text_align(hint, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text(hint, GAME_COUNT > 1 ? "Turn to choose, click to play\n" EXIT_HINT : "Click to play\n" EXIT_HINT);
    draw_list();
}

static void enter(lv_obj_t *scr)
{
    playing = NULL;
    ready = false;
    page = lv_obj_create(scr);
    lv_obj_remove_style_all(page);
    lv_obj_set_size(page, LV_PCT(100), LV_PCT(100));
    lv_obj_clear_flag(page, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    show_list();
}

static void leave(void)
{
    ready = false;
    if (playing) {
        playing->stop();
        playing = NULL;
        touch_set_period(TOUCH_NORMAL_MS);
        lv_timer_set_period(_lv_disp_get_refr_timer(NULL), LV_DISP_DEF_REFR_PERIOD);
    }
}

static void choose(int which)
{
    if (which == 1) {
        leave();
        show_list();
    } else if (ready) {
        play();
    } else if (playing) {
        lv_obj_del(lv_obj_get_parent(row));
        playing->go_on();
    }
}

static void on_input(input_event_t ev)
{
    if (ev == INPUT_PRESS_DOWN) {
        press_us = esp_timer_get_time();
    }
    if (row) {
        menu_input(ev);
    } else if (playing) {
        playing->on_input(ev);
    } else if (ev == INPUT_ROTATE_RIGHT || ev == INPUT_ROTATE_LEFT) {
        sel = (sel + (ev == INPUT_ROTATE_RIGHT ? 1 : GAME_COUNT - 1)) % GAME_COUNT;
        draw_list();
    } else if (ev == INPUT_CLICK) {
        show_start();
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
