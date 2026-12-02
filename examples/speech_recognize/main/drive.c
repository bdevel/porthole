#include <math.h>
#include <string.h>
#include "drive.h"

#define SPEED_UP      (4.0f)     // pixels a second, every second
#define TRAFFIC       (0.6f)     // traffic drives the same way, so it comes closer more slowly
#define STEER         (18.0f)    // pixels for each click of the knob
#define STEER_RATE    (14.0f)    // how quickly the car follows the knob
#define SAFE_S        (2.0f)
#define FORGIVE       (3)        // crashes need this much overlap
#define CLOSE_GAP     (14)       // passing with less than this between the two counts as close
#define LANE_GAP      (90)       // at least this far between things in a lane
#define OIL_GAP       (260)      // and this far after oil, so there is time to steer again
#define OIL_EDGE      (8)        // oil needs this much overlap
#define OIL_GRIP      (0.55f)    // how much of its speed the car keeps on oil
#define OIL_SLOWS     (3.0f)     // how quickly it gets there, and back
#define OIL_RECOVERS  (0.8f)
#define COIN_REACH    (4)        // coins can be this far away
#define COIN_S        (6.0f)     // between coins, and up to this much more

static const struct {
    int w, h;
    bool moves;
} kinds[THING_KINDS] = {
    [THING_CAR] = { 60, 28, true }, [THING_TRUCK] = { 100, 36, true },
    [THING_CONE] = { 18, 20, false }, [THING_BARRIER] = { 16, 44, false },
    [THING_OIL] = { 86, 40, false }, [THING_COIN] = { 24, 24, false },
};

static float rnd(drive_t *d)  // 0 up to 1
{
    d->seed = d->seed * 1664525u + 1013904223u;
    return (float)(d->seed >> 8) / 16777216.0f;
}

static int pick(drive_t *d, int n)
{
    return (int)(rnd(d) * n) % n;
}

static float lane_y(int lane)
{
    return DRIVE_ROAD_TOP + (lane + 0.5f) * DRIVE_LANE_H;
}

static bool lane_empty(const drive_t *d, int lane)
{
    for (int i = 0; i < DRIVE_THINGS; i++) {
        const drive_thing_t *t = &d->things[i];
        if (t->used && t->kind != THING_COIN && t->lane == lane && t->x + t->w > DRIVE_CAR_X - 10) {
            return false;
        }
    }
    return true;
}

// Traffic never shares a lane with things that stand still, as it would be
// driven through them. It can come after a coin, which is already ahead
// and goes by faster. Coins can be in the clear lane too.
static bool lane_fits(const drive_t *d, int lane, thing_kind_t kind)
{
    bool moves = kinds[kind].moves;
    if (kind != THING_COIN && (lane == d->clear_lane || lane == d->next_lane)) {
        return false;
    }
    for (int i = 0; i < DRIVE_THINGS; i++) {
        const drive_thing_t *t = &d->things[i];
        if (!t->used || t->lane != lane) {
            continue;
        }
        bool mixed = kinds[t->kind].moves != moves && t->kind != THING_COIN;
        if (mixed || t->x + t->w > DRIVE_W - (t->kind == THING_OIL ? OIL_GAP : LANE_GAP)) {
            return false;
        }
    }
    return true;
}

// Returns false if there is no room for one.
static bool add(drive_t *d, thing_kind_t kind)
{
    int first = pick(d, DRIVE_LANES), lane = -1;
    for (int i = 0; i < DRIVE_LANES && lane < 0; i++) {
        if (lane_fits(d, (first + i) % DRIVE_LANES, kind)) {
            lane = (first + i) % DRIVE_LANES;
        }
    }
    for (int i = 0; i < DRIVE_THINGS && lane >= 0; i++) {
        drive_thing_t *t = &d->things[i];
        if (!t->used) {
            *t = (drive_thing_t){ .used = true, .kind = kind, .color = pick(d, 6), .lane = lane,
                                  .x = DRIVE_W, .y = lane_y(lane), .w = kinds[kind].w, .h = kinds[kind].h };
            return true;
        }
    }
    return false;
}

static void spawn(drive_t *d)
{
    add(d, (thing_kind_t)pick(d, THING_COIN));
    if (d->coin_s <= 0 && add(d, THING_COIN)) {
        d->coin_s = COIN_S * (1 + rnd(d));
    }
}

static void move_clear_lane(drive_t *d, float dt)
{
    d->lane_s -= dt;
    if (d->lane_s > 0) {
        return;
    }
    if (d->next_lane < 0) {
        int step = rnd(d) < 0.5f ? 1 : -1;
        d->next_lane = d->clear_lane + step;
        if (d->next_lane < 0 || d->next_lane >= DRIVE_LANES) {
            d->next_lane = d->clear_lane - step;
        }
    }
    if (lane_empty(d, d->next_lane)) {
        d->clear_lane = d->next_lane;
        d->next_lane = -1;
        d->lane_s = 1.0f + rnd(d) * 1.5f;
    }
}

void drive_start(drive_t *d, uint32_t seed)
{
    memset(d, 0, sizeof(*d));
    d->seed = seed;
    d->speed = d->pace = DRIVE_START_SPEED;
    d->grip = 1;
    d->coin_s = COIN_S;
    d->lives = DRIVE_LIVES;
    d->clear_lane = 1;
    d->next_lane = -1;
    d->lane_s = 3;
    d->until_spawn = 100;
    d->y = d->target = lane_y(1);
}

void drive_steer(drive_t *d, int clicks)
{
    drive_drag(d, clicks * STEER);
}

void drive_drag(drive_t *d, float px)
{
    if (d->slipping) {
        return;
    }
    const float margin = DRIVE_CAR_H / 2 + 2;
    d->target += px;
    d->target = fminf(fmaxf(d->target, DRIVE_ROAD_TOP + margin), DRIVE_ROAD_END - margin);
}

int drive_step(drive_t *d, float dt)
{
    int events = 0;
    if (d->lives <= 0) {
        return 0;
    }
    d->pace = fminf(d->pace + SPEED_UP * dt, DRIVE_TOP_SPEED);
    d->grip = d->slipping ? fmaxf(d->grip - OIL_SLOWS * dt, OIL_GRIP) : fminf(d->grip + OIL_RECOVERS * dt, 1);
    d->speed = d->pace * d->grip;
    d->coin_s -= dt;
    d->dist += d->speed * dt;
    d->safe_s = fmaxf(d->safe_s - dt, 0);
    d->y += (d->target - d->y) * fminf(1, STEER_RATE * dt);

    bool on_oil = false;
    for (int i = 0; i < DRIVE_THINGS; i++) {
        drive_thing_t *t = &d->things[i];
        if (!t->used) {
            continue;
        }
        t->x -= d->speed * dt * (kinds[t->kind].moves ? TRAFFIC : 1.0f);
        if (t->x + t->w < 0) {
            t->used = false;
            continue;
        }
        float gap = fabsf(t->y - d->y) - (t->h + DRIVE_CAR_H) / 2.0f;  // negative when they overlap
        bool beside = t->x < DRIVE_CAR_X + DRIVE_CAR_W - FORGIVE && t->x + t->w > DRIVE_CAR_X + FORGIVE;
        if (t->kind == THING_OIL) {
            on_oil |= beside && gap < -OIL_EDGE;
        } else if (t->kind == THING_COIN) {
            if (beside && gap < COIN_REACH) {
                t->used = false;
                d->bonus += DRIVE_COIN_BONUS;
                events |= DRIVE_COIN;
            }
        } else if (beside && gap < -FORGIVE && d->safe_s <= 0) {
            t->used = false;
            d->lives--;
            d->safe_s = SAFE_S;
            d->pace = fmaxf(d->pace * 0.6f, DRIVE_START_SPEED);
            d->speed = d->pace * d->grip;
            events |= DRIVE_CRASHED;
        } else if (!t->passed && t->x + t->w < DRIVE_CAR_X) {
            t->passed = true;
            if (gap < CLOSE_GAP && gap >= -FORGIVE && d->safe_s <= 0) {
                d->bonus += DRIVE_CLOSE_BONUS;
                events |= DRIVE_CLOSE;
            }
        }
    }

    if (on_oil && !d->slipping) {
        d->target = d->y;  // straight on
        events |= DRIVE_SLIPPED;
    }
    d->slipping = on_oil;

    move_clear_lane(d, dt);
    d->until_spawn -= d->speed * dt;
    if (d->until_spawn <= 0) {
        spawn(d);
        d->until_spawn = 70 + rnd(d) * 90;
    }
    return events;
}

int drive_score(const drive_t *d)
{
    return (int)(d->dist / 10) + d->bonus;
}
