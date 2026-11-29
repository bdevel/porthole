#pragma once

#include "app.h"
#include "herd.h"
#include "nectar.h"
#include "pairs.h"

// A game in the Games app. To add one, write a game_t and list it in
// app_games.c. Everything runs on the LVGL task.
typedef struct {
    const char *name;
    const char *about;
    icon_t icon;
    uint32_t color;
    void (*best)(char *buf, size_t n);  // such as "Best 120", leaves buf alone if there is none
    void (*start)(lv_obj_t *parent);  // parent is empty, black and the size of the screen
    void (*stop)(void);               // parent is cleared after this
    // Every knob event except a double click. Return false to go back to the list.
    bool (*on_input)(input_event_t ev);
} game_t;

extern const game_t game_drive;
extern const game_t game_pairs;
extern const game_t game_sheepdog;
extern const game_t game_hummingbird;

// Shared by the games. The screen is refreshed this often while one is open.
#define GAME_FRAME_MS (16)
#define GAME_REST_MS  (2)   // games that redraw a lot leave this for other tasks every frame
#define GAME_DOTS     (21)
bool game_covered(void);                  // the alarm, the timer or a question is over the game
lv_obj_t *game_panel(lv_obj_t *parent);   // a hidden label for messages in the middle of the screen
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

