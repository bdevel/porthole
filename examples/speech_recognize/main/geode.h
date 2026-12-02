#pragma once

#include <stdbool.h>
#include <stdint.h>

// The rules of Geode. Plain C with no LVGL or ESP-IDF, so it can also be built
// and played by a test on a computer. game_geode.c draws it.
//
// A calm game, with no way to lose. Clusters of crystals fall into a cave with
// a rounded top and an uneven floor, so some rows are shorter than others. The
// clusters are a small set that fit together well (never 4 crystals), and ones
// with somewhere to fit neatly come more often. They always fall at the same
// speed. A row shatters when every open space in it is full, and a spark
// shatters everything touching it when it lands. Whenever anything shatters, all
// the crystals settle: each one falls as far as it can, which fills gaps and can
// fill more rows. That is a chain, worth more each time. At any other time,
// crystals stay where they landed, even with a gap under them.
//
// Each cave is a different shape, and starts with a flat bed of crystals with a
// gap to fill. Enough rows break through to the next. If the crystals pile up
// too high, the cave gives way: the lowest ones crumble, and the rest settle.

#define GEODE_COLS      (8)
#define GEODE_ROWS      (17)
#define GEODE_CAVES     (6)      // then they come round again
#define GEODE_MOST      (6)      // crystals in a cluster
#define GEODE_BOX       (3)      // every cluster fits in a square this big
#define GEODE_ROCK      (255)
#define GEODE_SPARK     (1)      // the color of a spark
#define GEODE_COLORS    (9)      // the last color of a crystal

typedef enum {
    GEODE_FALLING,   // a cluster is falling
    GEODE_SHATTER,   // the marked crystals are about to go
    GEODE_CASCADE,   // crystals are settling, one row at a time
    GEODE_THROUGH,   // call geode_next_cave()
} geode_state_t;

// A cluster is in a square box, so that it can be turned by turning the box.
typedef struct {
    uint8_t count, size, color;   // size is how many cells across the box is
    int8_t x[GEODE_MOST], y[GEODE_MOST];
} geode_cluster_t;

typedef struct {
    geode_state_t state;
    float state_s;           // how long until the state changes, or the cascade takes a step
    uint8_t cells[GEODE_ROWS][GEODE_COLS];  // 0 for empty, GEODE_ROCK, or a crystal's color from 1
    bool marked[GEODE_ROWS][GEODE_COLS];    // about to shatter
    int cave, rows_left;     // the cave from 1, and the rows until the next
    int score, rows, chain;  // chain is how many times in a row since the cluster landed
    int last_points, cave_bonus;
    geode_cluster_t now, next;  // the falling cluster and the one after it
    int clusters;            // how many there have been
    int turn, x, y;          // which way round it is, and where its corner is
    float fall_s, rest_s;    // until it falls a row, and until it stays where it landed
    int rests;               // how many times moving it has put that off
    bool fast;
    uint32_t seed;
} geode_t;

// What geode_step() returns, as bits.
#define GEODE_LANDED    (1)
#define GEODE_SHATTERED (2)   // see chain and last_points
#define GEODE_SPARKED   (4)
#define GEODE_FOUND     (8)   // the way through to the next cave, see cave_bonus
#define GEODE_GAVE_WAY  (16)

void geode_start(geode_t *g, uint32_t seed);
void geode_next_cave(geode_t *g);
int geode_step(geode_t *g, float dt);

// These do nothing unless a cluster is falling. The first two return whether
// there was room.
bool geode_move(geode_t *g, int by);    // right if positive
bool geode_rotate(geode_t *g);          // clockwise, nudging it over if it has to
void geode_drop(geode_t *g);            // straight down, and it stays there
void geode_fast(geode_t *g, bool fast);

// Where a cluster's crystals are, from its corner. Returns how many.
int geode_shape(const geode_cluster_t *c, int turn, int8_t x[GEODE_MOST], int8_t y[GEODE_MOST]);
int geode_landing(const geode_t *g);    // how many rows further it would fall
