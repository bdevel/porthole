#pragma once

#include <stdbool.h>
#include <stdint.h>

// The rules of Night Drive. Plain C with no LVGL or ESP-IDF, so it can also be
// built and played by a test on a computer. game_drive.c draws it.
//
// The road runs left to right and has four lanes. One lane is always clear.
// Every few seconds the clear lane changes to the one next to it, but only
// once that one has nothing on it, so there is always a way through. Oil is
// slippery: the car slows down and cannot be steered until it is off it, but it
// is not a crash. Coins are worth points.

#define DRIVE_W          (412)   // the screen
#define DRIVE_LANES      (4)
#define DRIVE_LANE_H     (52)
#define DRIVE_ROAD_TOP   (118)
#define DRIVE_ROAD_END   (DRIVE_ROAD_TOP + DRIVE_LANES * DRIVE_LANE_H)
#define DRIVE_CAR_X      (72)    // the player's car: its left side
#define DRIVE_CAR_W      (60)
#define DRIVE_CAR_H      (28)
#define DRIVE_THINGS     (20)
#define DRIVE_LIVES      (3)
#define DRIVE_CLOSE_BONUS (25)
#define DRIVE_COIN_BONUS  (50)
#define DRIVE_START_SPEED (170.0f)  // pixels a second
#define DRIVE_TOP_SPEED   (400.0f)

typedef enum {
    THING_CAR, THING_TRUCK, THING_CONE, THING_BARRIER, THING_OIL,
    THING_COIN,  // these come less often than the rest
    THING_KINDS,
} thing_kind_t;

typedef struct {
    bool used;
    bool passed;
    thing_kind_t kind;
    int color;        // 0 to 5, for cars and trucks
    int lane;
    float x, y;       // left side, and the middle from top to bottom
    int w, h;
} drive_thing_t;

typedef struct {
    float y, target;  // the middle of the car, and where it is steering to
    float speed;      // pixels a second
    float pace;       // the speed without oil, which keeps going up
    float grip;       // 1, or less on oil and just after
    bool slipping;
    float coin_s;     // until the next coin
    float dist;       // pixels driven
    float until_spawn;
    float safe_s;     // cannot crash for this long
    float lane_s;     // until the clear lane changes
    int clear_lane, next_lane;  // next_lane is -1 unless it is about to change
    int bonus, lives;
    uint32_t seed;
    drive_thing_t things[DRIVE_THINGS];
} drive_t;

// What drive_step() returns, as bits.
#define DRIVE_CRASHED  (1)
#define DRIVE_CLOSE    (2)   // just missed something
#define DRIVE_SLIPPED  (4)   // onto oil
#define DRIVE_COIN     (8)

void drive_start(drive_t *d, uint32_t seed);
// These do nothing while slipping.
void drive_steer(drive_t *d, int clicks);  // down the screen if positive
void drive_drag(drive_t *d, float px);     // the same
int drive_step(drive_t *d, float dt);
int drive_score(const drive_t *d);
