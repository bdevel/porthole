#include <math.h>
#include <string.h>
#include "herd.h"

#define PI_F          (3.14159265f)
#define DEG           (PI_F / 180)
#define CLICK_ANGLE   (9 * DEG)     // how far one click of the knob moves the dog
#define DOG_RATE      (12.0f)       // how quickly it catches up with the knob
#define DOG_MAX       (330 * DEG)   // but never faster than this, a second
#define DOG_TURN_RATE (25.0f)       // how quickly it turns round
#define REACH         (230.0f)      // sheep notice the dog this close
#define RUN_SPEED     (110.0f)      // how fast a sheep goes right next to the dog
#define WANDER_SPEED  (12.0f)
#define BLACK_WANDER  (38.0f)
#define BARK_REACH    (420.0f)      // the whole field
#define BARK_SPEED    (150.0f)
#define BARK_S        (0.45f)
#define BARK_WAIT_S   (2.5f)
#define APART         (25.0f)       // sheep keep about this far from each other
#define APART_SPEED   (60.0f)
#define EDGE_SPEED    (90.0f)
#define TURN_RATE     (5.0f)        // how quickly a sheep changes its speed
#define SNOW_RATE     (1.5f)        // the same when it is slippery
#define FACE_RATE     (8.0f)
#define WOOL          (9.0f)        // a sheep's size, for the fence and obstacles
#define ROUND_SPEED   (32.0f)       // how fast sheep slip round an obstacle they are pushed into
#define SHEEP_POINTS  (10)
#define BLACK_POINTS  (30)
#define BLACK_FROM    (2)           // the first day with a black sheep
#define FULL_DAYS     (7)           // after this many, the days get shorter and the wolf always comes
#define SHORTER       (0.93f)       // each is this much of the one before

#define RING          (108.0f)      // obstacles are about this far out, so sheep fit past on both sides
#define GATE_CLEAR    (38 * DEG)    // none that stay still are this close to the middle of the gate
#define COW_SPEED     (11.0f)
#define COW_HURRY     (34.0f)       // after a bark
#define HORSE_SPEED   (70.0f)
#define HORSE_REACH   (66.0f)       // sheep run from a horse this close
#define HORSE_PUSH    (150.0f)

#define WOLF_HIDE_R   (228.0f)      // off the screen
#define WOLF_SPEED    (44.0f)
#define WOLF_FASTER   (2.0f)        // more each day
#define WOLF_RUN      (180.0f)
#define WOLF_REACH    (105.0f)      // sheep run from the wolf this close
#define WOLF_PUSH     (190.0f)
#define WOLF_NEAR_DOG (72.0f)       // it runs from a dog this close
#define WOLF_HEARS    (185.0f)      // or from a bark this close
#define WOLF_STAYS_S  (13.0f)
#define WOLF_LETS_OUT (2)

static const struct {
    int rocks, trees, ponds, cows, horses;
    bool wolf, slippery;
} scenes[HERD_SCENES] = {
    [SCENE_MEADOW] = { 0 },
    [SCENE_ROCKS] = { .rocks = 5 },
    [SCENE_COWS] = { .rocks = 1, .cows = 2 },
    [SCENE_POND] = { .ponds = 1, .trees = 1, .rocks = 2 },
    [SCENE_HORSE] = { .horses = 1, .trees = 1 },
    [SCENE_WOODS] = { .trees = 4, .wolf = true },
    [SCENE_SNOW] = { .trees = 2, .rocks = 2, .slippery = true },
};
static const float sizes[] = { [HERD_ROCK] = 17, [HERD_TREE] = 15, [HERD_POND] = 29, [HERD_COW] = 20, [HERD_HORSE] = 19 };

static float rnd(herd_t *h)  // 0 up to 1
{
    h->seed = h->seed * 1664525u + 1013904223u;
    return (float)(h->seed >> 8) / 16777216.0f;
}

static float angle_between(float a, float b)  // -PI to PI
{
    return remainderf(a - b, 2 * PI_F);
}

static void turn_to(float *face, float want, float amount)
{
    *face = remainderf(*face + angle_between(want, *face) * fminf(amount, 1), 2 * PI_F);
}

static bool at_gate(const herd_t *h, float x, float y)
{
    return fabsf(angle_between(atan2f(y, x), h->gate)) < h->gate_half - 6 * DEG;  // room for its sides
}

void herd_dog_xy(const herd_t *h, float *x, float *y)
{
    *x = cosf(h->dog) * HERD_DOG_R;
    *y = sinf(h->dog) * HERD_DOG_R;
}

bool herd_wolf_visible(const herd_t *h)
{
    return h->wolf.state == WOLF_COMING || h->wolf.state == WOLF_LEAVING;
}

/* ---------- setting up a day ---------- */

// Whether a circle is at least this far from every obstacle except one.
static bool is_clear(const herd_t *h, float x, float y, float r, int except)
{
    for (int i = 0; i < h->block_count; i++) {
        const herd_block_t *b = &h->blocks[i];
        if (i != except && hypotf(b->x - x, b->y - y) < b->r + r) {
            return false;
        }
    }
    return true;
}

static void add_blocks(herd_t *h, herd_block_kind_t kind, int n)
{
    bool walks = kind == HERD_COW || kind == HERD_HORSE;
    for (int tries = 0; n > 0 && tries < 80 && h->block_count < HERD_BLOCKS; tries++) {
        herd_block_t b = { .kind = kind, .r = sizes[kind], .angle = rnd(h) * 2 * PI_F, .ring = RING };
        if (!walks && kind != HERD_POND) {
            b.ring += (rnd(h) - 0.5f) * 14;
        }
        b.x = cosf(b.angle) * b.ring;
        b.y = sinf(b.angle) * b.ring;
        float from_gate = fabsf(angle_between(b.angle, h->gate));
        if ((!walks && from_gate < GATE_CLEAR) || !is_clear(h, b.x, b.y, b.r + 2 * WOOL + 4, -1)) {
            continue;
        }
        b.dir = rnd(h) < 0.5f ? 1 : -1;
        b.face = walks ? b.angle + b.dir * PI_F / 2 : rnd(h) * 2 * PI_F;
        b.walking = walks;
        b.wait_s = 2 + 3 * rnd(h);
        h->blocks[h->block_count++] = b;
        n--;
    }
}

static void set_up_day(herd_t *h)
{
    bool later = h->day > FULL_DAYS;
    h->scene = later ? (herd_scene_t)(1 + (h->day - FULL_DAYS - 1) % (HERD_SCENES - 1)) : (herd_scene_t)(h->day - 1);
    h->slippery = scenes[h->scene].slippery;
    h->count = h->day + 4 < HERD_MAX ? h->day + 4 : HERD_MAX;
    h->home = 0;
    h->gate = rnd(h) * 2 * PI_F;
    float half = 72 - 7 * (h->day - 1);
    h->gate_half = (half > 32 ? half : 32) * DEG;
    h->day_s = 30 + 5.5f * h->count;
    if (later) {
        h->day_s *= powf(SHORTER, h->day - FULL_DAYS);
    }
    h->left_s = h->day_s;
    h->bark_s = h->bark_wait_s = 0;

    h->block_count = 0;
    add_blocks(h, HERD_POND, scenes[h->scene].ponds);  // the biggest first, while there is room
    add_blocks(h, HERD_HORSE, scenes[h->scene].horses);
    add_blocks(h, HERD_COW, scenes[h->scene].cows + (later && h->day % 2));
    add_blocks(h, HERD_TREE, scenes[h->scene].trees);
    add_blocks(h, HERD_ROCK, scenes[h->scene].rocks);

    memset(&h->wolf, 0, sizeof(h->wolf));
    h->wolf.ring = WOLF_HIDE_R;
    if (scenes[h->scene].wolf || later) {
        h->wolf.state = WOLF_AWAY;
        h->wolf.wait_s = 6 + 4 * rnd(h);
    }

    for (int i = 0; i < h->count; i++) {
        herd_sheep_t *s = &h->sheep[i];
        *s = (herd_sheep_t){ .heading = rnd(h) * 2 * PI_F, .face = rnd(h) * 2 * PI_F };
        s->black = i == 0 && h->day >= BLACK_FROM;
        for (int tries = 0; tries < 60; tries++) {
            // Spread round the field, so none start on top of each other.
            float a = (i + rnd(h)) * 2 * PI_F / h->count;
            float r = HERD_PEN_R + 25 + rnd(h) * (HERD_FIELD_R - HERD_PEN_R - 35);
            s->x = cosf(a) * r;
            s->y = sinf(a) * r;
            if (is_clear(h, s->x, s->y, WOOL, -1)) {
                break;
            }
        }
    }
}

void herd_start(herd_t *h, uint32_t seed)
{
    memset(h, 0, sizeof(*h));
    h->seed = seed;
    h->day = 1;
    h->dog = h->dog_target = PI_F / 2;  // at the bottom
    h->dog_dir = 1;
    h->dog_face = PI_F;
    set_up_day(h);
}

void herd_next_day(herd_t *h)
{
    h->day++;
    set_up_day(h);
}

void herd_set_day(herd_t *h, int day)
{
    h->day = day;
    set_up_day(h);
}

/* ---------- playing ---------- */

void herd_turn(herd_t *h, int clicks)
{
    if (clicks != 0) {
        h->dog_target += clicks * CLICK_ANGLE;
        h->dog_dir = clicks > 0 ? 1 : -1;
    }
}

bool herd_bark(herd_t *h)
{
    if (h->bark_wait_s > 0) {
        return false;
    }
    h->bark_s = BARK_S;
    h->bark_wait_s = BARK_WAIT_S;
    for (int i = 0; i < h->block_count; i++) {
        herd_block_t *b = &h->blocks[i];
        if (b->kind == HERD_COW) {  // ambles away from the dog
            b->dir = angle_between(b->angle, h->dog) > 0 ? 1 : -1;
            b->walking = true;
            b->wait_s = 2.5f;
        } else if (b->kind == HERD_HORSE) {  // turns round
            b->dir = -b->dir;
            b->walking = true;
            b->wait_s = 3;
        }
    }
    return true;
}

// Where a sheep in the pen stands: one in the middle and the rest round it.
static void pen_spot(int n, float *x, float *y)
{
    float a = n * 2 * PI_F / (HERD_MAX - 1), r = n == 0 ? 0 : HERD_PEN_R - 22;
    *x = cosf(a) * r;
    *y = sinf(a) * r;
}

// Pushes (x, y) from a point, harder the closer it is.
static void push_from(float px, float py, float reach, float speed, const herd_sheep_t *s, float *want_x, float *want_y)
{
    float dx = s->x - px, dy = s->y - py, d = sqrtf(dx * dx + dy * dy) + 0.01f;
    if (d < reach) {
        *want_x += dx / d * speed * (1 - d / reach);
        *want_y += dy / d * speed * (1 - d / reach);
    }
}

// Stops a sheep going into a circle. Returns true if it is against it.
static bool keep_out(herd_sheep_t *s, float cx, float cy, float r)
{
    float nx = s->x - cx, ny = s->y - cy, d = sqrtf(nx * nx + ny * ny) + 0.01f;
    if (d >= r + WOOL) {
        return false;
    }
    nx /= d;
    ny /= d;
    float in = s->vx * nx + s->vy * ny;  // negative is inwards
    float out = fminf((r + WOOL - d) * 8, 80);
    if (in < out) {
        s->vx += nx * (out - in);
        s->vy += ny * (out - in);
    }
    if (cosf(s->heading) * nx + sinf(s->heading) * ny < 0) {
        s->heading = atan2f(ny, nx);  // wander off somewhere else
    }
    return true;
}

static void move_sheep(herd_t *h, int i, float dog_x, float dog_y, float dt)
{
    herd_sheep_t *s = &h->sheep[i];
    float wander = s->black ? BLACK_WANDER : WANDER_SPEED;
    s->heading += (rnd(h) - 0.5f) * 6 * dt;
    float want_x = cosf(s->heading) * wander, want_y = sinf(s->heading) * wander;

    bool bark = h->bark_s > 0;
    push_from(dog_x, dog_y, bark ? BARK_REACH : REACH, bark ? BARK_SPEED : RUN_SPEED, s, &want_x, &want_y);
    if (herd_wolf_visible(h)) {
        push_from(h->wolf.x, h->wolf.y, WOLF_REACH, WOLF_PUSH, s, &want_x, &want_y);
    }
    for (int j = 0; j < h->count; j++) {
        if (j != i && !h->sheep[j].home) {
            push_from(h->sheep[j].x, h->sheep[j].y, APART, APART_SPEED, s, &want_x, &want_y);
        }
    }
    for (int j = 0; j < h->block_count; j++) {
        if (h->blocks[j].kind == HERD_HORSE) {
            push_from(h->blocks[j].x, h->blocks[j].y, HORSE_REACH, HORSE_PUSH, s, &want_x, &want_y);
        }
    }
    float r = sqrtf(s->x * s->x + s->y * s->y) + 0.01f;
    if (r > HERD_FIELD_R - 15) {
        float push = fminf((r - (HERD_FIELD_R - 15)) / 15, 2.5f) * EDGE_SPEED;
        want_x -= s->x / r * push;
        want_y -= s->y / r * push;
        s->heading = atan2f(-s->y, -s->x);  // wander back in
    }

    float k = fminf((h->slippery ? SNOW_RATE : TURN_RATE) * dt, 1);
    s->vx += (want_x - s->vx) * k;
    s->vy += (want_y - s->vy) * k;

    for (int j = 0; j < h->block_count; j++) {
        const herd_block_t *b = &h->blocks[j];
        if (keep_out(s, b->x, b->y, b->r)) {
            // Slip round it, on whichever side it is already heading.
            float nx = (s->x - b->x) / (b->r + WOOL), ny = (s->y - b->y) / (b->r + WOOL);
            float side = want_y * nx - want_x * ny;
            if (want_x * nx + want_y * ny < -10) {
                float go = (side == 0 ? (i % 2 ? 1 : -1) : (side > 0 ? 1 : -1)) * ROUND_SPEED * fminf(6 * dt, 1);
                s->vx -= ny * go;
                s->vy += nx * go;
            }
        }
    }
    if (!at_gate(h, s->x, s->y)) {
        keep_out(s, 0, 0, HERD_PEN_R);
    }
    if (r > HERD_FIELD_R + 12) {  // whatever is pushing, they stay on the field
        float out = (s->vx * s->x + s->vy * s->y) / r;
        if (out > 0) {
            s->vx -= s->x / r * out;
            s->vy -= s->y / r * out;
        }
    }
    s->x += s->vx * dt;
    s->y += s->vy * dt;
    if (s->vx * s->vx + s->vy * s->vy > 36) {
        turn_to(&s->face, atan2f(s->vy, s->vx), FACE_RATE * dt);
    }
}

// Cows and horses walk round the pen, stop for a while, and turn back when
// something is in the way.
static void move_block(herd_t *h, int i, float dt)
{
    herd_block_t *b = &h->blocks[i];
    if (b->kind != HERD_COW && b->kind != HERD_HORSE) {
        return;
    }
    bool horse = b->kind == HERD_HORSE;
    b->wait_s -= dt;
    if (b->wait_s <= 0) {
        b->walking = horse ? (!b->walking || rnd(h) < 0.6f) : !b->walking;
        b->wait_s = (b->walking ? 3.0f : 1.2f) + 2.5f * rnd(h);
        if (b->walking && rnd(h) < 0.3f) {
            b->dir = -b->dir;
        }
    }
    if (b->walking) {
        float speed = horse ? HORSE_SPEED : (h->bark_wait_s > 0 ? COW_HURRY : COW_SPEED);
        float angle = b->angle + b->dir * speed / b->ring * dt;
        float x = cosf(angle) * b->ring, y = sinf(angle) * b->ring;
        if (is_clear(h, x, y, b->r, i)) {
            b->angle = angle;
            b->x = x;
            b->y = y;
        } else {
            b->dir = -b->dir;
        }
    }
    turn_to(&b->face, b->angle + b->dir * PI_F / 2, FACE_RATE * dt);
}

/* ---------- the wolf ---------- */

// Up to WOLF_LETS_OUT sheep run out of the gate. Their points go too, so
// letting them out and herding them back in is worth nothing.
static void let_out(herd_t *h)
{
    h->got_out = 0;
    for (int i = h->count - 1; i >= 0 && h->got_out < WOLF_LETS_OUT; i--) {
        herd_sheep_t *s = &h->sheep[i];
        if (!s->home) {
            continue;
        }
        float a = h->gate + (h->got_out ? 1 : -1) * h->gate_half * 0.4f, r = HERD_PEN_R + WOOL + 2;
        s->home = false;
        s->x = cosf(a) * r;
        s->y = sinf(a) * r;
        s->vx = cosf(a) * 130;
        s->vy = sinf(a) * 130;
        s->heading = a;
        h->home--;
        h->got_out++;
        h->score -= s->black ? BLACK_POINTS : SHEEP_POINTS;
    }
}

static int move_wolf(herd_t *h, float dog_x, float dog_y, float dt)
{
    herd_wolf_t *w = &h->wolf;
    int events = 0;
    if (w->state == WOLF_NONE) {
        return 0;
    }
    w->wait_s -= dt;
    float old_x = w->x, old_y = w->y;
    if (w->state == WOLF_AWAY) {
        if (w->wait_s > 0) {
            return 0;
        }
        w->state = WOLF_COMING;
        w->wait_s = WOLF_STAYS_S;
        w->angle = h->dog + PI_F + (rnd(h) - 0.5f) * 1.6f;  // away from the dog
        w->ring = WOLF_HIDE_R;
        w->to_pen = h->home > 0 && rnd(h) < 0.5f;
        w->face = w->angle + PI_F;
        events |= HERD_WOLF_HERE;
    } else if (w->state == WOLF_LEAVING) {
        w->ring += WOLF_RUN * dt;
        if (w->ring > WOLF_HIDE_R) {
            w->state = WOLF_AWAY;
            w->wait_s = 7 + 6 * rnd(h);
        }
    } else {
        float to_angle = h->gate, to_ring = HERD_PEN_R + 14, nearest = 1e9f;
        for (int i = 0; !w->to_pen && i < h->count; i++) {
            const herd_sheep_t *s = &h->sheep[i];
            float d = hypotf(s->x - w->x, s->y - w->y);
            if (!s->home && d < nearest) {
                nearest = d;
                to_angle = atan2f(s->y, s->x);
                to_ring = fmaxf(hypotf(s->x, s->y), HERD_PEN_R + 14);
            }
        }
        // It goes round the pen rather than over it.
        float around = angle_between(to_angle, w->angle) * w->ring, in = to_ring - w->ring;
        float d = sqrtf(around * around + in * in) + 0.01f;
        float step = fminf((WOLF_SPEED + WOLF_FASTER * h->day) * dt / d, 1);
        w->angle += around * step / w->ring;
        w->ring += in * step;

        float dog_d = hypotf(dog_x - w->x, dog_y - w->y);
        if (dog_d < WOLF_NEAR_DOG || (h->bark_s > 0 && dog_d < WOLF_HEARS)) {
            w->state = WOLF_LEAVING;
            h->score += HERD_WOLF_POINTS;
            events |= HERD_WOLF_GONE;
        } else if (w->to_pen && d < 6) {
            let_out(h);
            w->state = WOLF_LEAVING;
            events |= h->got_out ? HERD_GOT_OUT : 0;
        } else if (w->wait_s <= 0) {
            w->state = WOLF_LEAVING;  // gives up
        }
    }
    w->x = cosf(w->angle) * w->ring;
    w->y = sinf(w->angle) * w->ring;
    if (!(events & HERD_WOLF_HERE) && hypotf(w->x - old_x, w->y - old_y) > 0.1f) {
        turn_to(&w->face, atan2f(w->y - old_y, w->x - old_x), FACE_RATE * dt);
    }
    return events;
}

int herd_step(herd_t *h, float dt)
{
    if (h->left_s <= 0 || h->home == h->count) {
        return 0;
    }
    float move = (h->dog_target - h->dog) * fminf(DOG_RATE * dt, 1);
    h->dog += fminf(fmaxf(move, -DOG_MAX * dt), DOG_MAX * dt);
    turn_to(&h->dog_face, h->dog + h->dog_dir * PI_F / 2, DOG_TURN_RATE * dt);

    float dog_x, dog_y;
    herd_dog_xy(h, &dog_x, &dog_y);
    int events = move_wolf(h, dog_x, dog_y, dt);
    for (int i = 0; i < h->block_count; i++) {
        move_block(h, i, dt);
    }
    int spot = 0;
    for (int i = 0; i < h->count; i++) {
        herd_sheep_t *s = &h->sheep[i];
        if (s->home) {
            float x, y;
            pen_spot(spot++, &x, &y);
            s->x += (x - s->x) * fminf(3 * dt, 1);
            s->y += (y - s->y) * fminf(3 * dt, 1);
            continue;
        }
        move_sheep(h, i, dog_x, dog_y, dt);
        if (s->x * s->x + s->y * s->y < (HERD_PEN_R - WOOL) * (HERD_PEN_R - WOOL)) {
            s->home = true;
            h->home++;
            h->score += s->black ? BLACK_POINTS : SHEEP_POINTS;
            events |= HERD_ONE_HOME;
        }
    }
    h->bark_s = fmaxf(h->bark_s - dt, 0);
    h->bark_wait_s = fmaxf(h->bark_wait_s - dt, 0);
    h->left_s = fmaxf(h->left_s - dt, 0);
    if (h->home == h->count) {
        h->time_bonus = (int)h->left_s;
        h->score += h->time_bonus;
        events |= HERD_ALL_HOME;
    } else if (h->left_s <= 0) {
        events |= HERD_SUNSET;
    }
    return events;
}
