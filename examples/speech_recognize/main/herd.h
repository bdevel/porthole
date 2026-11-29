#pragma once

#include <stdbool.h>
#include <stdint.h>

// The rules of Sheepdog. Plain C with no LVGL or ESP-IDF, so it can also be
// built and played by a test on a computer. game_sheepdog.c draws it.
//
// The field is round, with a pen in the middle and the dog running round the
// edge. Sheep walk away from the dog. The pen has a fence with one gate, and a
// sheep that gets inside stays there, unless a wolf gets to the gate. Nothing
// is ever hurt. Every day is a different scene. Positions are in pixels from
// the middle, with y going down. Angles are in radians, clockwise from the
// right.

#define HERD_MAX      (12)
#define HERD_BLOCKS   (8)
#define HERD_DOG_R    (180.0f)   // how far out the dog runs
#define HERD_FIELD_R  (160.0f)   // sheep stay inside this
#define HERD_PEN_R    (56.0f)
#define HERD_WOLF_POINTS (15)    // for chasing the wolf off

typedef enum {
    SCENE_MEADOW, SCENE_ROCKS, SCENE_WOODS, SCENE_COWS, SCENE_HORSE, SCENE_POND, SCENE_SNOW,
    HERD_SCENES,
} herd_scene_t;

// Things sheep have to go round. Cows and horses walk round the pen.
typedef enum { HERD_ROCK, HERD_TREE, HERD_POND, HERD_COW, HERD_HORSE } herd_block_kind_t;

typedef struct {
    herd_block_kind_t kind;
    float x, y, r;
    float angle, ring;   // the same place as an angle and a distance from the middle
    float face;          // which way it is looking
    int dir;             // 1 clockwise or -1, for cows and horses
    float wait_s;        // until it changes what it is doing
    bool walking;
} herd_block_t;

typedef enum { WOLF_NONE, WOLF_AWAY, WOLF_COMING, WOLF_LEAVING } herd_wolf_state_t;

typedef struct {
    herd_wolf_state_t state;
    float x, y, face;
    float angle, ring;
    float wait_s;        // until it comes, or until it gives up
    bool to_pen;         // it wants the gate, not a sheep
} herd_wolf_t;

typedef struct {
    float x, y, vx, vy;
    float heading;       // which way it would wander
    float face;          // which way it is looking
    bool home;
    bool black;          // goes its own way, and is worth more
} herd_sheep_t;

typedef struct {
    int day;             // from 1
    herd_scene_t scene;
    bool slippery;
    int count, home;     // sheep today, and how many are in the pen
    int block_count;
    float gate, gate_half;       // the middle of the gate, and half its width
    float day_s, left_s;         // how long today is, and how much is left
    float dog, dog_target;       // angles, not wrapped
    float dog_face;              // which way it is looking
    int dog_dir;                 // the way the knob was last turned, 1 or -1
    float bark_s, bark_wait_s;   // how long this bark lasts, and until the next
    int score, time_bonus;       // time_bonus is for the day that just ended
    int got_out;                 // how many sheep the wolf last let out
    uint32_t seed;
    herd_wolf_t wolf;
    herd_block_t blocks[HERD_BLOCKS];
    herd_sheep_t sheep[HERD_MAX];
} herd_t;

// What herd_step() returns, as bits.
#define HERD_ONE_HOME   (1)
#define HERD_ALL_HOME   (2)   // the day is over, call herd_next_day()
#define HERD_SUNSET     (4)   // out of time, the game is over
#define HERD_WOLF_HERE  (8)
#define HERD_WOLF_GONE  (16)  // the dog chased it off, for points
#define HERD_GOT_OUT    (32)  // the wolf got to the gate, see got_out

void herd_start(herd_t *h, uint32_t seed);
void herd_next_day(herd_t *h);
void herd_set_day(herd_t *h, int day);   // for tests
void herd_turn(herd_t *h, int clicks);   // clockwise if positive
bool herd_bark(herd_t *h);               // false if it is too soon
int herd_step(herd_t *h, float dt);
void herd_dog_xy(const herd_t *h, float *x, float *y);
bool herd_wolf_visible(const herd_t *h);
