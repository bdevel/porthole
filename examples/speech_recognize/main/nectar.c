#include <math.h>
#include <string.h>
#include "nectar.h"

#define PI_F          (3.14159265f)
#define MOVE          (12.0f)     // pixels for each click of the knob
#define RATE_FROM     (9.0f)      // how quickly the bird follows the knob when it is tired
#define RATE_TO       (17.0f)     // and with full energy
#define HARD_S        (120.0f)    // speed, sway and closing times are hardest from here
#define SPEED_FROM    (85.0f)
#define SPEED_TO      (125.0f)
#define TIRED_SPEED   (0.6f)      // speed is times this with no energy
#define FULL_SPEED    (1.45f)     // and this when full
#define TIRED_DRAIN   (0.65f)     // the same for how fast it uses energy
#define FULL_DRAIN    (1.35f)
#define SPEED_RATE    (8.0f)      // how quickly the garden speeds up and slows down
#define SLOW          (0.35f)     // slows to this much when a flower is nearly in reach
#define REACH_BEHIND  (12.0f)     // how far past the beak a flower can be
#define REACH_AHEAD   (24.0f)
#define REACH_Y       (15.0f)     // for a medium flower
#define NEAR_Y        (50.0f)
#define SIP_X         (3.0f)      // while sipping, the flower settles this far ahead of the beak
#define DRAIN_FROM    (3.5f)      // energy used, a second
#define DRAIN_MORE    (0.027f)    // and this much more every second, for ever, so every game ends
#define SWAY_AFTER_S  (12.0f)
#define SWAY_MAX      (34.0f)
#define CLOSE_S       (2.0f)      // how long a flower takes to close
#define LEAVE_X       (-55.0f)
#define ENTER_X       (NECTAR_W + 45.0f)

#define BLOCKS_AFTER_S (8.0f)
#define BLOCK_FROM    (0.30f)     // how often something new is an obstacle
#define BLOCK_TO      (0.50f)
#define BEES_AFTER_S  (14.0f)
#define BUMP_COST     (10.0f)
#define SAFE_S        (1.6f)
// The bird's body, from its middle and the height of its beak.
#define BODY_X        (19.0f)
#define BODY_UP       (6.0f)
#define BODY_DOWN     (22.0f)

static const struct {
    float scale;
    float sip_s;    // how long it takes to empty
    float energy;   // what that gives
    int points;
} sizes[FLOWER_SIZES] = {
    [SIZE_SMALL] = { 0.65f, 0.35f, 6, 5 },
    [SIZE_MEDIUM] = { 1.0f, 0.8f, 14, 10 },
    [SIZE_BIG] = { 1.5f, 1.6f, 32, 30 },
};
static const struct {
    float sip_s, energy, points;  // times the size's
} kinds[FLOWER_KINDS] = {
    [FLOWER_DAISY] = { 1, 1, 1 },
    [FLOWER_TRUMPET] = { 1.3f, 1.3f, 1.5f },  // deep, so it takes longer
    [FLOWER_GOLD] = { 0.8f, 2, 3 },
};

static float rnd(nectar_t *g)  // 0 up to 1
{
    g->seed = g->seed * 1664525u + 1013904223u;
    return (float)(g->seed >> 8) / 16777216.0f;
}

static float clampf(float v, float lo, float hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

static float hard(const nectar_t *g)  // 0 at the start, up to 1
{
    return fminf(g->time_s / HARD_S, 1);
}

float nectar_scale(const flower_t *f)
{
    return sizes[f->size].scale;
}

static float energy_in(const flower_t *f)
{
    return sizes[f->size].energy * kinds[f->kind].energy;
}

int nectar_drops(const flower_t *f)
{
    return (int)clampf(energy_in(f) / 7 + 0.5f, 1, 6);
}

float nectar_open(const flower_t *f)
{
    return clampf(f->open_s / CLOSE_S, 0, 1);
}

static void add_flower(nectar_t *g)
{
    for (int i = 0; i < NECTAR_FLOWERS; i++) {
        flower_t *f = &g->flowers[i];
        if (f->used) {
            continue;
        }
        float kind = rnd(g), size = rnd(g);
        *f = (flower_t){ .used = true, .nectar = 1, .x = ENTER_X };
        f->size = size < 0.40f ? SIZE_SMALL : (size < 0.78f ? SIZE_MEDIUM : SIZE_BIG);
        f->kind = kind < 0.10f ? FLOWER_GOLD : (kind < 0.40f ? FLOWER_TRUMPET : FLOWER_DAISY);
        f->color = (int)(rnd(g) * 4) % 4;
        if (g->time_s > SWAY_AFTER_S) {
            f->sway = SWAY_MAX * hard(g) * (0.5f + 0.5f * rnd(g));
        }
        f->phase = rnd(g) * 2 * PI_F;
        f->turn = 1.2f + 1.0f * hard(g) * rnd(g);
        f->base_y = NECTAR_TOP + f->sway + rnd(g) * (NECTAR_BOTTOM - NECTAR_TOP - 2 * f->sway);
        f->y = f->base_y + f->sway * sinf(f->phase);
        f->open_s = 8 + 4 * rnd(g) - 3 * hard(g);
        return;
    }
}

static block_t *free_block(nectar_t *g)
{
    for (int i = 0; i < NECTAR_BLOCKS; i++) {
        if (!g->blocks[i].used) {
            return &g->blocks[i];
        }
    }
    return NULL;
}

// Adds a fence, bush or willow, and returns how wide it is. There is always
// room for the bird over or under it.
static float add_block(nectar_t *g)
{
    block_t *b = free_block(g);
    if (b == NULL) {
        return 0;
    }
    *b = (block_t){ .used = true, .kind = (block_kind_t)((int)(rnd(g) * 3) % 3), .x = ENTER_X - 30 };
    float big = 0.35f + 0.65f * hard(g) * rnd(g);  // they get bigger
    if (b->kind == BLOCK_WILLOW) {
        b->w = 58;
        b->y = 125 + 95 * big;
    } else {
        b->w = b->kind == BLOCK_FENCE ? 74 : 92;
        b->y = 275 - 110 * big;
    }
    return b->w;
}

static void add_bee(nectar_t *g)
{
    block_t *b = free_block(g);
    if (b) {
        *b = (block_t){ .used = true, .kind = BLOCK_BEE, .x = ENTER_X };
        b->sway = 8 + 16 * rnd(g);
        b->base_y = NECTAR_TOP + b->sway + rnd(g) * (NECTAR_BOTTOM - NECTAR_TOP - 2 * b->sway);
        b->y = b->base_y;
        b->phase = rnd(g) * 2 * PI_F;
        b->turn = 1.6f + 0.8f * rnd(g);
        b->speed = 28 + 24 * rnd(g);
    }
}

// Whether the bird's body is touching it.
static bool touching(const nectar_t *g, const block_t *b)
{
    float left = NECTAR_BIRD_X - BODY_X, right = NECTAR_BIRD_X + BODY_X;
    float top = g->y - BODY_UP, bottom = g->y + BODY_DOWN;
    if (b->kind == BLOCK_BEE) {
        float dx = b->x - clampf(b->x, left, right), dy = b->y - clampf(b->y, top, bottom);
        return dx * dx + dy * dy < (NECTAR_BEE_R - 2) * (NECTAR_BEE_R - 2);
    }
    float edge = b->kind == BLOCK_FENCE ? 3 : 14;  // bushes and willows are thin at the sides
    if (right < b->x + edge || left > b->x + b->w - edge) {
        return false;
    }
    return b->kind == BLOCK_WILLOW ? top < b->y - 8 : bottom > b->y + (b->kind == BLOCK_BUSH ? 8 : 3);
}

static int move_blocks(nectar_t *g, float moved, float dt)
{
    int events = 0;
    g->safe_s = fmaxf(g->safe_s - dt, 0);
    for (int i = 0; i < NECTAR_BLOCKS; i++) {
        block_t *b = &g->blocks[i];
        if (!b->used) {
            continue;
        }
        b->x -= moved;
        if (b->kind == BLOCK_BEE) {
            b->x -= b->speed * dt;
            b->phase += b->turn * dt;
            b->y = b->base_y + b->sway * sinf(b->phase);
        }
        if (b->x + b->w < LEAVE_X + 30) {
            b->used = false;
        } else if (g->safe_s <= 0 && touching(g, b)) {
            g->safe_s = SAFE_S;
            g->energy -= BUMP_COST;
            g->chain = 0;
            events |= NECTAR_BUMPED;
        }
    }
    g->until_bee_s -= dt;
    if (g->until_bee_s <= 0) {
        add_bee(g);
        g->until_bee_s = 10 - 4 * hard(g) + 4 * rnd(g);
    }
    return events;
}

// The next flower or obstacle. Obstacles never come one after another, and
// there is room between them and flowers to sip without touching one.
static void add_next(nectar_t *g)
{
    float chance = g->time_s < BLOCKS_AFTER_S ? 0 : BLOCK_FROM + (BLOCK_TO - BLOCK_FROM) * hard(g);
    if (!g->was_block && rnd(g) < chance) {
        float w = add_block(g);
        g->was_block = true;
        g->until_next += w + 75 + 35 * rnd(g);
    } else {
        add_flower(g);
        g->was_block = false;
        g->until_next += 110 + 50 * rnd(g);
    }
}

void nectar_start(nectar_t *g, uint32_t seed)
{
    memset(g, 0, sizeof(*g));
    g->seed = seed;
    g->speed = SPEED_FROM;
    g->dist = 1000;  // the garden can move back a little, and this keeps it positive
    g->energy = NECTAR_FULL * 0.8f;
    g->sipping = -1;
    g->until_bee_s = BEES_AFTER_S;
    g->y = g->target = (NECTAR_TOP + NECTAR_BOTTOM) / 2;
}

void nectar_move(nectar_t *g, int clicks)
{
    g->target = clampf(g->target + clicks * MOVE, NECTAR_TOP, NECTAR_BOTTOM);
}

// Finds the flower the beak is in, and whether one is nearly in reach.
static int find_flower(const nectar_t *g, bool *near)
{
    *near = false;
    for (int i = 0; i < NECTAR_FLOWERS; i++) {
        const flower_t *f = &g->flowers[i];
        float ahead = f->x - NECTAR_BEAK_X;
        if (!f->used || f->nectar <= 0 || f->open_s <= 0 || ahead < -REACH_BEHIND || ahead > REACH_AHEAD) {
            continue;
        }
        float off = fabsf(f->y - g->y);
        if (off < REACH_Y * (0.5f + 0.5f * nectar_scale(f))) {
            return i;
        }
        *near |= off < NEAR_Y;
    }
    return -1;
}

int nectar_step(nectar_t *g, float dt)
{
    if (g->energy <= 0) {
        return 0;
    }
    int events = 0;
    g->time_s += dt;
    float full = g->energy / NECTAR_FULL;  // 0 to 1
    g->y += (g->target - g->y) * fminf((RATE_FROM + (RATE_TO - RATE_FROM) * full) * dt, 1);

    bool near;
    g->sipping = find_flower(g, &near);
    float cruise = (SPEED_FROM + (SPEED_TO - SPEED_FROM) * hard(g)) * (TIRED_SPEED + (FULL_SPEED - TIRED_SPEED) * full);
    float want = near ? cruise * SLOW : cruise;
    if (g->sipping >= 0) {
        want = clampf((g->flowers[g->sipping].x - NECTAR_BEAK_X - SIP_X) * 6, -cruise, cruise);
    }
    g->speed += (want - g->speed) * fminf(SPEED_RATE * dt, 1);
    float moved = g->speed * dt;
    g->dist += moved;

    if (g->sipping >= 0) {
        flower_t *f = &g->flowers[g->sipping];
        float amount = fminf(dt / (sizes[f->size].sip_s * kinds[f->kind].sip_s), f->nectar);
        f->sipped = true;
        f->nectar -= amount;
        g->energy = fminf(g->energy + amount * energy_in(f), NECTAR_FULL);
        if (f->nectar <= 0.0001f) {
            f->nectar = 0;
            f->open_s = fminf(f->open_s, CLOSE_S / 2);  // it closes now
            g->chain++;
            int points = (int)(sizes[f->size].points * kinds[f->kind].points + 0.5f);
            g->last_points = points * (g->chain < NECTAR_CHAIN ? g->chain : NECTAR_CHAIN);
            g->score += g->last_points;
            g->sipping = -1;
            events |= NECTAR_EMPTIED;
        }
    }

    for (int i = 0; i < NECTAR_FLOWERS; i++) {
        flower_t *f = &g->flowers[i];
        if (!f->used) {
            continue;
        }
        f->x -= moved;
        f->phase += f->turn * dt;
        f->y = f->base_y + f->sway * sinf(f->phase);
        bool was_open = f->open_s > 0;
        f->open_s = fmaxf(f->open_s - dt, 0);
        bool closed = was_open && f->open_s <= 0, passes = !f->passed && f->x < NECTAR_BEAK_X - REACH_BEHIND;
        f->passed |= passes;
        if ((closed || passes) && f->sipped && f->nectar > 0) {
            g->chain = 0;  // left before it was empty
        }
        if (f->x < LEAVE_X) {
            f->used = false;
        }
    }
    g->until_next -= moved;
    if (g->until_next <= 0) {
        add_next(g);
    }
    events |= move_blocks(g, moved, dt);

    g->energy -= (DRAIN_FROM + DRAIN_MORE * g->time_s) * (TIRED_DRAIN + (FULL_DRAIN - TIRED_DRAIN) * full) * dt;
    if (g->energy <= 0) {
        g->energy = 0;
        g->sipping = -1;
        events |= NECTAR_TIRED;
    }
    return events;
}
