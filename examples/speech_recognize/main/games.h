#pragma once

#include "app.h"
#include "geode.h"
#include "herd.h"
#include "nectar.h"
#include "pairs.h"

// A game in the Games app. To add one, write a game_t and list it in
// app_games.c. Everything runs on the LVGL task.
typedef struct {
    const char *name;
    const char *about;
    const char *how;  // what the controls do, shown before it starts
    icon_t icon;
    uint32_t color;
    void (*best)(char *buf, size_t n);  // such as "Best 120", leaves buf alone if there is none
    void (*start)(lv_obj_t *parent);  // parent is empty, black and the size of the screen
    void (*stop)(void);               // parent is cleared after this
    // Every knob event, unless game_menu() is open. A double click only comes
    // after app_manager_keep_double_click(true).
    void (*on_input)(input_event_t ev);
    void (*go_on)(void);              // the first choice in game_menu(), which has closed
} game_t;

extern const game_t game_drive;
extern const game_t game_pairs;
extern const game_t game_sheepdog;
extern const game_t game_hummingbird;
extern const game_t game_geode;

// Shared by the games. The screen is refreshed this often while one is open.
#define GAME_FRAME_MS (16)
#define GAME_REST_MS  (2)   // games that redraw a lot leave this for other tasks every frame
#define GAME_DOTS     (21)
bool game_covered(void);                  // the alarm, the timer or a question is over the game
// Shows some text over the game, and a choice of go (such as "Play") or Exit.
// Turn to choose and click, or tap one. There is only Exit if go is NULL. It
// ignores turns and clicks that were meant for the game.
void game_menu(const char *go, const char *text, ...) LV_FORMAT_ATTRIBUTE(2, 3);
bool game_menu_open(void);
// For games that only move up and down. drag gets how far the finger moved, in
// pixels, wherever it is.
void game_touch(lv_obj_t *field, void (*drag)(int dy));
void game_box(lv_draw_ctx_t *ctx, int x, int y, int w, int h, int radius, lv_color_t color);
// Dots round the bottom edge of the screen, lit from the left. colors are for
// the first half, the next part and the last part.
void game_gauge(lv_draw_ctx_t *ctx, int lit, const uint32_t colors[3], uint32_t off);
uint32_t game_hash(uint32_t n);           // the same jumbled number every time, for scenery

// For self tests.
const pairs_t *game_pairs_state(void);
herd_t *game_sheepdog_state(void);
void game_sheepdog_test_day(int day);
nectar_t *game_hummingbird_state(void);
geode_t *game_geode_state(void);

