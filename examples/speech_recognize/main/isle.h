#pragma once

#include <stdbool.h>
#include "lvgl.h"

// The lighthouse island: a small rock in the sea with a lighthouse, the
// keeper's cottage and a dock, seen as if through a webcam. Everything is
// drawn with shapes, so it is sharp at any size. The light and colours follow
// the time of day.
//
// This only draws one moment. What happens, and when, is up to the caller.

#define ISLE_HORIZON (232)  // where the sky meets the sea

typedef enum {
    KEEPER_NONE,
    KEEPER_STAND,
    KEEPER_WAVE,
    KEEPER_FISH,     // with a rod, the line in the water
    KEEPER_SIT,      // on the edge of the dock, legs over the water
    KEEPER_READ,     // a letter
    KEEPER_LANTERN,  // carrying a lit lantern
    KEEPER_SWEEP,    // with a broom
} keeper_pose_t;

typedef enum {
    BOAT_NONE,
    BOAT_SAIL,       // a small sailing boat
    BOAT_FISHING,    // a fishing boat with a cabin
    BOAT_FERRY,      // far off, on the horizon
} boat_kind_t;

typedef struct {
    float x, y;
    bool flying;
    int flap;        // 0 to 2, the wings up, level or down
    int facing;      // 1 right, -1 left
} isle_gull_t;

#define ISLE_GULLS (4)

typedef struct {
    int minute;            // of the day, 0 to 1439
    bool winter;           // snow, and a little tree with lights
    // The keeper
    keeper_pose_t pose;
    int keeper_x, keeper_y;  // feet
    int keeper_facing;     // 1 right, -1 left
    // Visitors
    boat_kind_t boat;
    float boat_x;          // the middle of the boat
    isle_gull_t gulls[ISLE_GULLS];
    int gull_count;
    float fish_x;          // a fish jumping, 0 for none
    int fish_phase;        // 0 to 8, out of the water and back
    float whale_x;         // a whale's tail, 0 for none
    bool bottle;           // a message in a bottle on the shore
    bool smoke;            // from the chimney
    float cloud_shift;     // pixels the clouds have drifted
    int seed;              // changes the waves and the stars
    float zoom;            // 0 or 1 for the whole island, more to come closer
} isle_t;

void isle_init(isle_t *s);  // an empty midday, keeper by the door
void isle_draw(lv_draw_ctx_t *ctx, const isle_t *s);

// The parts on their own, for a page of characters. x and y are the feet.
void isle_draw_keeper(lv_draw_ctx_t *ctx, int x, int y, keeper_pose_t pose, int facing, int scale);
void isle_draw_gull(lv_draw_ctx_t *ctx, const isle_gull_t *g, int scale);
void isle_draw_boat(lv_draw_ctx_t *ctx, boat_kind_t kind, int x, int y, int scale);
