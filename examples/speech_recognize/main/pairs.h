#pragma once

#include <stdbool.h>
#include <stdint.h>

// The rules of Animal Pairs: find the two tiles with the same animal. Plain C
// with no LVGL or ESP-IDF, so it can also be tested on a computer.
// game_pairs.c draws it.

#define PAIRS_ANIMALS (8)
#define PAIRS_TILES   (2 * PAIRS_ANIMALS)

typedef struct {
    uint8_t animal[PAIRS_TILES];
    bool up[PAIRS_TILES];      // face up, including the ones already found
    bool found[PAIRS_TILES];
    int first, second;         // turned over this try, or -1
    int tries, pairs_left;
} pairs_t;

typedef enum {
    PAIRS_IGNORED,   // that tile is already face up
    PAIRS_FIRST,     // the first of a try
    PAIRS_MATCH,
    PAIRS_MISS,      // both stay up until pairs_hide() or the next pick
    PAIRS_DONE,      // a match, and the last one
} pairs_result_t;

void pairs_start(pairs_t *p, uint32_t seed);
pairs_result_t pairs_pick(pairs_t *p, int tile);
void pairs_hide(pairs_t *p);   // turns a miss face down again
// The next tile in that direction (1 or -1) that has not been found.
int pairs_next(const pairs_t *p, int tile, int step);
