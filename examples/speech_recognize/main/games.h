#pragma once

#include "app.h"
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

// For self tests.
const pairs_t *game_pairs_state(void);

