#pragma once

#include <stdbool.h>
#include <stdint.h>

// The rules of Hummingbird. Plain C with no LVGL or ESP-IDF, so it can also be
// built and played by a test on a computer. game_hummingbird.c draws it.
//
// The garden moves past from right to left, and the bird only moves up and
// down. With its beak in an open flower it hovers there and sips, and the
// garden waits. Nectar is energy, which is always running down. When it is
// gone the bird goes home to rest. Flowers close after a while, and later on
// they sway. Bigger flowers hold more.
//
// The more energy the bird has, the faster it flies, and the faster it uses
// it up. There are fences and bushes to fly over, willow branches to fly
// under, and bees, which keep coming while the bird hovers. Bumping into one
// only costs some energy.

#define NECTAR_W        (412)   // the screen
#define NECTAR_BIRD_X   (128)   // the middle of the bird
#define NECTAR_BEAK_X   (166)   // the tip of its beak
#define NECTAR_TOP      (92)    // the beak stays between these
#define NECTAR_BOTTOM   (292)
#define NECTAR_GROUND   (334)
#define NECTAR_FLOWERS  (6)
#define NECTAR_BLOCKS   (6)
#define NECTAR_BEE_R    (11)
#define NECTAR_FULL     (100.0f)
#define NECTAR_CHAIN    (5)     // the most a chain multiplies by

typedef enum { FLOWER_DAISY, FLOWER_TRUMPET, FLOWER_GOLD, FLOWER_KINDS } flower_kind_t;

typedef enum { SIZE_SMALL, SIZE_MEDIUM, SIZE_BIG, FLOWER_SIZES } flower_size_t;

typedef enum { BLOCK_FENCE, BLOCK_BUSH, BLOCK_WILLOW, BLOCK_BEE, BLOCK_KINDS } block_kind_t;

typedef struct {
    bool used;
    block_kind_t kind;
    float x;          // the left side, or the middle of a bee
    float y;          // the top of a fence or bush, the bottom of a willow, or the middle of a bee
    float w;          // 0 for a bee
    float base_y, sway, phase, turn, speed;  // only for bees
} block_t;

typedef struct {
    bool used;
    bool sipped;      // the bird has had some
    bool passed;
    flower_kind_t kind;
    flower_size_t size;
    int color;        // 0 to 3
    float x, y;       // the middle of the flower
    float base_y, sway, phase, turn;  // y sways round base_y
    float nectar;     // 1 is full
    float open_s;     // until it has closed
} flower_t;

typedef struct {
    float y, target;  // of the beak
    float speed;      // how fast the garden is moving, pixels a second
    float dist;       // how far it has moved
    float energy;
    float time_s;
    float until_next;    // flower or obstacle, in pixels
    float until_bee_s;
    float safe_s;        // cannot bump into anything for this long
    bool was_block;      // the last one added was an obstacle
    int sipping;      // which flower, or -1
    int score, chain; // flowers emptied in a row
    int last_points;  // for the last flower emptied
    uint32_t seed;
    flower_t flowers[NECTAR_FLOWERS];
    block_t blocks[NECTAR_BLOCKS];
} nectar_t;

// What nectar_step() returns, as bits.
#define NECTAR_EMPTIED  (1)   // the flower, for points
#define NECTAR_TIRED    (2)   // out of energy, the game is over
#define NECTAR_BUMPED   (4)

void nectar_start(nectar_t *g, uint32_t seed);
void nectar_move(nectar_t *g, int clicks);   // down the screen if positive
int nectar_step(nectar_t *g, float dt);
float nectar_scale(const flower_t *f);       // how big it is, 1 for medium
int nectar_drops(const flower_t *f);         // how many drops a full one shows
float nectar_open(const flower_t *f);        // 0 for closed, up to 1 for fully open
