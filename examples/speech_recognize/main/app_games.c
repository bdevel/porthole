// Games: turn to choose one, click to play. Each game says how to leave it, and
// a double click goes to the home screen as usual.

#include <string.h>
#include "sensecap-watcher.h"
#include "app.h"
#include "apps.h"
#include "games.h"

static const game_t *const games[] = { &game_drive, &game_pairs };
#define GAME_COUNT ((int)(sizeof(games) / sizeof(games[0])))

static lv_obj_t *page, *icon, *name, *about, *best, *dots;
static int sel;
static const game_t *playing;  // NULL while the list is showing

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
