#include <math.h>
#include <string.h>
#include "geode.h"

#define FALL_S        (0.50f)    // seconds a row, in every cave
#define FAST_S        (0.028f)   // a row, while it is being hurried
#define REST_S        (0.70f)    // how long it can still be moved after landing
#define RESTS_MOST    (20)       // moving it puts that off, but not for ever
#define SHATTER_S     (0.28f)
#define CASCADE_S     (0.035f)   // a row
#define NUDGE         (2)        // how far turning it can push it sideways
#define SPARK_CHANCE  (0.05f)
#define CELL_POINTS   (5)
#define CAVE_POINTS   (300)      // times the cave
#define ROWS_FROM     (4)        // to break through the first cave
#define ROWS_MOST     (9)        // there is one more in each cave, up to this
#define TOO_HIGH      (6)        // it gives way when there are crystals above this row
#define CRUMBLE       (10)       // and the ones in this row and below go
#define BED           (3)        // how high the crystals are that each cave starts with
#define GAP           (2)        // and the gap in them, in columns
#define NO_FIT        (0.12f)    // how much less often clusters with nowhere neat to go come
#define SAME_AGAIN    (0.4f)     // and the same one twice running

// The clusters, each always the same color, and how often they come. Small and
// chunky ones, as those are the easiest to fit together.
static const struct {
    geode_cluster_t c;
    float weight;
} clusters[] = {
    { { 2, 2, 2, { 0, 1 }, { 0, 0 } }, 1.2f },                                  // a pair
    { { 3, 3, 3, { 0, 1, 2 }, { 1, 1, 1 } }, 1.4f },                            // a rod
    { { 3, 2, 4, { 0, 0, 1 }, { 0, 1, 1 } }, 1.5f },                            // a corner
    { { 5, 3, 5, { 0, 1, 0, 1, 2 }, { 0, 0, 1, 1, 1 } }, 0.8f },                // a chunk
    { { 5, 3, 6, { 1, 2, 0, 1, 2 }, { 0, 0, 1, 1, 1 } }, 0.8f },                // and its mirror image
    { { 6, 3, 7, { 0, 1, 2, 0, 1, 2 }, { 0, 0, 0, 1, 1, 1 } }, 0.8f },          // a slab
    { { 1, 1, 8, { 0 }, { 0 } }, 0.5f },                                        // a single crystal
    { { 5, 3, 9, { 0, 0, 0, 1, 2 }, { 0, 1, 2, 2, 2 } }, 0.35f },               // a big corner
};
#define CLUSTERS ((int)(sizeof(clusters) / sizeof(clusters[0])))

// How many cells of rock are under each column, for each cave. They go up in
// gentle steps. Nothing hangs over the floor, so every space can be reached.
static const uint8_t floors[GEODE_CAVES][GEODE_COLS] = {
    { 2, 1, 0, 0, 0, 0, 1, 2 },   // a bowl
    { 0, 0, 0, 1, 1, 1, 2, 2 },   // stairs
    { 0, 0, 0, 2, 2, 0, 0, 0 },   // two pools
    { 2, 2, 0, 0, 0, 0, 2, 2 },   // a valley
    { 0, 0, 1, 2, 2, 1, 0, 0 },   // a mound
    { 0, 0, 0, 1, 2, 0, 0, 0 },   // a pillar
};
static const uint8_t roof[] = { 2, 1 };       // cells of rock at each end of the top rows

static float rnd(geode_t *g)  // 0 up to 1
{
    g->seed = g->seed * 1664525u + 1013904223u;
    return (float)(g->seed >> 8) / 16777216.0f;
}

/* ---------- clusters ---------- */

int geode_shape(const geode_cluster_t *c, int turn, int8_t x[GEODE_MOST], int8_t y[GEODE_MOST])
{
    for (int i = 0; i < c->count; i++) {
        int cx = c->x[i], cy = c->y[i];
        for (int t = 0; t < (turn & 3); t++) {
            int old_x = cx;
            cx = c->size - 1 - cy;
            cy = old_x;
        }
        x[i] = (int8_t)cx;
        y[i] = (int8_t)cy;
    }
    return c->count;
}

static bool cluster_fits(const geode_t *g, const geode_cluster_t *c, int turn, int x, int y)
{
    int8_t cx[GEODE_MOST], cy[GEODE_MOST];
    int n = geode_shape(c, turn, cx, cy);
    for (int i = 0; i < n; i++) {
        int col = x + cx[i], row = y + cy[i];
        if (col < 0 || col >= GEODE_COLS || row < 0 || row >= GEODE_ROWS || g->cells[row][col]) {
            return false;
        }
    }
    return true;
}

static bool fits(const geode_t *g, int turn, int x, int y)
{
    return cluster_fits(g, &g->now, turn, x, y);
}

int geode_landing(const geode_t *g)
{
    int rows = 0;
    while (fits(g, g->turn, g->x, g->y + rows + 1)) {
        rows++;
    }
    return rows;
}

// Whether it can be put somewhere without leaving a gap under it.
static bool fits_neatly(const geode_t *g, const geode_cluster_t *c)
{
    for (int turn = 0; turn < 4; turn++) {
        int8_t cx[GEODE_MOST], cy[GEODE_MOST];
        int n = geode_shape(c, turn, cx, cy);
        for (int x = -GEODE_BOX; x < GEODE_COLS; x++) {
            int y = GEODE_BOX;  // below the narrow part at the top
            if (!cluster_fits(g, c, turn, x, y)) {
                continue;
            }
            while (cluster_fits(g, c, turn, x, y + 1)) {
                y++;
            }
            bool neat = true;
            for (int i = 0; i < n && neat; i++) {
                int col = x + cx[i], row = y + cy[i] + 1;
                bool held = row >= GEODE_ROWS || g->cells[row][col];
                for (int k = 0; k < n && !held; k++) {
                    held = cx[k] == cx[i] && cy[k] == cy[i] + 1;
                }
                neat = held;
            }
            if (neat) {
                return true;
            }
        }
    }
    return false;
}

static void pick_next(geode_t *g)
{
    int last = g->next.color;
    if (last != GEODE_SPARK && rnd(g) < SPARK_CHANCE && g->clusters > 3) {
        g->next = (geode_cluster_t){ .count = 1, .size = 1, .color = GEODE_SPARK };
        return;
    }
    float weights[CLUSTERS], total = 0;
    for (int i = 0; i < CLUSTERS; i++) {
        weights[i] = clusters[i].weight * (fits_neatly(g, &clusters[i].c) ? 1 : NO_FIT) *
                     (clusters[i].c.color == last ? SAME_AGAIN : 1);
        total += weights[i];
    }
    float at = rnd(g) * total;
    int i = 0;
    while (i < CLUSTERS - 1 && at >= weights[i]) {
        at -= weights[i++];
    }
    g->next = clusters[i].c;
}

static void new_cluster(geode_t *g)
{
    g->now = g->next;
    pick_next(g);
    g->clusters++;
    g->turn = 0;
    int top = GEODE_BOX;
    for (int i = 0; i < g->now.count; i++) {
        top = g->now.y[i] < top ? g->now.y[i] : top;
    }
    g->x = (GEODE_COLS - g->now.size) / 2;
    g->y = -top;  // its box can stick out of the top, as long as it does not
    g->fall_s = FALL_S;
    g->rest_s = REST_S;
    g->rests = 0;
    g->chain = 0;
    g->fast = false;  // hurrying one does not hurry the next
    g->state = GEODE_FALLING;
}

// A flat bed of crystals with one gap in it, which goes down to the lowest part
// of the floor. Filling it is an easy start, and no row starts full.
static void add_bed(geode_t *g)
{
    const uint8_t *floor = floors[(g->cave - 1) % GEODE_CAVES];
    int low[GEODE_COLS], n = 0;
    for (int col = 0; col + GAP <= GEODE_COLS; col++) {
        bool flat = true;
        for (int i = 0; i < GAP; i++) {
            flat = flat && floor[col + i] == 0;
        }
        if (flat) {
            low[n++] = col;
        }
    }
    int gap = low[(int)(rnd(g) * n) % n];
    for (int col = 0; col < GEODE_COLS; col++) {
        for (int i = floor[col]; i < BED && (col < gap || col >= gap + GAP); i++) {
            g->cells[GEODE_ROWS - 1 - i][col] = (uint8_t)(2 + (int)(rnd(g) * (GEODE_COLORS - 1)) % (GEODE_COLORS - 1));
        }
    }
}

static void open_cave(geode_t *g)
{
    memset(g->cells, 0, sizeof(g->cells));
    memset(g->marked, 0, sizeof(g->marked));
    for (int col = 0; col < GEODE_COLS; col++) {
        for (int i = 0; i < floors[(g->cave - 1) % GEODE_CAVES][col]; i++) {
            g->cells[GEODE_ROWS - 1 - i][col] = GEODE_ROCK;
        }
    }
    for (unsigned row = 0; row < sizeof(roof); row++) {
        for (int i = 0; i < roof[row]; i++) {
            g->cells[row][i] = g->cells[row][GEODE_COLS - 1 - i] = GEODE_ROCK;
        }
    }
    add_bed(g);
    int rows = ROWS_FROM + g->cave - 1;
    g->rows_left = rows < ROWS_MOST ? rows : ROWS_MOST;
    new_cluster(g);
}

void geode_start(geode_t *g, uint32_t seed)
{
    memset(g, 0, sizeof(*g));
    g->seed = seed;
    g->cave = 1;
    pick_next(g);
    open_cave(g);
}

void geode_next_cave(geode_t *g)
{
    if (g->state == GEODE_THROUGH) {
        g->cave++;
        open_cave(g);
    }
}

/* ---------- moving ---------- */

// It can be moved a little after landing, and moving it gives a little longer.
static void put_off_resting(geode_t *g)
{
    if (g->rests < RESTS_MOST) {
        g->rest_s = REST_S;
        g->rests++;
    }
}

bool geode_move(geode_t *g, int by)
{
    if (g->state != GEODE_FALLING || !fits(g, g->turn, g->x + by, g->y)) {
        return false;
    }
    g->x += by;
    put_off_resting(g);
    return true;
}

bool geode_rotate(geode_t *g)
{
    if (g->state != GEODE_FALLING) {
        return false;
    }
    int turn = (g->turn + 1) & 3;
    for (int up = 0; up <= 1; up++) {
        for (int i = 0; i <= 2 * NUDGE; i++) {
            int dx = (i + 1) / 2 * (i % 2 ? 1 : -1);  // 0, 1, -1, 2, -2
            if (fits(g, turn, g->x + dx, g->y - up)) {
                g->turn = turn;
                g->x += dx;
                g->y -= up;
                put_off_resting(g);
                return true;
            }
        }
    }
    return false;
}

void geode_fast(geode_t *g, bool fast)
{
    if (g->state == GEODE_FALLING) {
        g->fast = fast;
        g->fall_s = fminf(g->fall_s, fast ? FAST_S : FALL_S);
    }
}

void geode_drop(geode_t *g)
{
    if (g->state == GEODE_FALLING) {
        g->y += geode_landing(g);
        g->rest_s = 0;  // the next step leaves it there
    }
}

/* ---------- shattering ---------- */

static bool row_full(const geode_t *g, int row)
{
    for (int col = 0; col < GEODE_COLS; col++) {
        if (g->cells[row][col] == 0) {
            return false;
        }
    }
    return true;
}

// Marks full rows, and adds them up. Returns how many there were.
static int mark_rows(geode_t *g)
{
    int rows = 0, crystals = 0;
    for (int row = 0; row < GEODE_ROWS; row++) {
        if (!row_full(g, row)) {
            continue;
        }
        rows++;
        for (int col = 0; col < GEODE_COLS; col++) {
            if (g->cells[row][col] != GEODE_ROCK) {
                g->marked[row][col] = true;
                crystals++;
            }
        }
    }
    if (rows) {
        g->chain++;
        g->last_points = crystals * CELL_POINTS * rows * g->chain;
        g->score += g->last_points;
        g->rows += rows;
        g->rows_left -= rows;
    }
    return rows;
}

static bool too_high(const geode_t *g)
{
    for (int row = 0; row < TOO_HIGH; row++) {
        for (int col = 0; col < GEODE_COLS; col++) {
            if (g->cells[row][col] && g->cells[row][col] != GEODE_ROCK) {
                return true;
            }
        }
    }
    return false;
}

// Marks the lowest crystals. A cluster can land up to GEODE_BOX rows above
// TOO_HIGH, so each column has at most CRUMBLE - TOO_HIGH + GEODE_BOX crystals
// left. Once they have settled on the floor, that is never too high.
static void give_way(geode_t *g)
{
    for (int row = CRUMBLE; row < GEODE_ROWS; row++) {
        for (int col = 0; col < GEODE_COLS; col++) {
            g->marked[row][col] = g->cells[row][col] && g->cells[row][col] != GEODE_ROCK;
        }
    }
    g->chain = 0;
}

// After everything has come to rest: more rows, the next cave or another cluster.
static int settle(geode_t *g)
{
    if (mark_rows(g)) {
        g->state = GEODE_SHATTER;
        g->state_s = SHATTER_S;
        return GEODE_SHATTERED;
    }
    if (g->rows_left <= 0) {
        g->rows_left = 0;
        g->cave_bonus = CAVE_POINTS * g->cave;
        g->score += g->cave_bonus;
        g->state = GEODE_THROUGH;
        return GEODE_FOUND;
    }
    if (too_high(g)) {
        give_way(g);
        g->state = GEODE_SHATTER;
        g->state_s = SHATTER_S;
        return GEODE_GAVE_WAY;
    }
    new_cluster(g);
    return 0;
}

static int land(geode_t *g)
{
    int8_t cx[GEODE_MOST], cy[GEODE_MOST];
    int n = geode_shape(&g->now, g->turn, cx, cy);
    for (int i = 0; i < n; i++) {
        g->cells[g->y + cy[i]][g->x + cx[i]] = g->now.color;
    }
    if (g->now.color != GEODE_SPARK) {
        return GEODE_LANDED | settle(g);
    }
    int others = 0;
    for (int row = g->y - 1; row <= g->y + 1; row++) {
        for (int col = g->x - 1; col <= g->x + 1; col++) {
            if (row >= 0 && row < GEODE_ROWS && col >= 0 && col < GEODE_COLS && g->cells[row][col] &&
                g->cells[row][col] != GEODE_ROCK) {
                g->marked[row][col] = true;
                others++;
            }
        }
    }
    g->last_points = (others - 1) * CELL_POINTS;
    g->score += g->last_points;
    g->state = GEODE_SHATTER;
    g->state_s = SHATTER_S;
    return GEODE_LANDED | GEODE_SPARKED;
}

// Moves every crystal that can fall down a row. Returns whether any moved.
static bool cascade(geode_t *g)
{
    bool moved = false;
    for (int row = GEODE_ROWS - 2; row >= 0; row--) {
        for (int col = 0; col < GEODE_COLS; col++) {
            uint8_t c = g->cells[row][col];
            if (c && c != GEODE_ROCK && g->cells[row + 1][col] == 0) {
                g->cells[row + 1][col] = c;
                g->cells[row][col] = 0;
                moved = true;
            }
        }
    }
    return moved;
}

int geode_step(geode_t *g, float dt)
{
    switch (g->state) {
    case GEODE_SHATTER:
        g->state_s -= dt;
        if (g->state_s <= 0) {
            for (int row = 0; row < GEODE_ROWS; row++) {
                for (int col = 0; col < GEODE_COLS; col++) {
                    if (g->marked[row][col]) {
                        g->cells[row][col] = 0;
                        g->marked[row][col] = false;
                    }
                }
            }
            g->state = GEODE_CASCADE;
            g->state_s = CASCADE_S;
        }
        return 0;
    case GEODE_CASCADE:
        g->state_s -= dt;
        if (g->state_s > 0) {
            return 0;
        }
        g->state_s += CASCADE_S;
        return cascade(g) ? 0 : settle(g);
    case GEODE_FALLING:
        break;
    default:
        return 0;
    }

    g->fall_s -= dt;
    // More than one row can be due after a slow frame.
    while (g->fall_s <= 0 && fits(g, g->turn, g->x, g->y + 1)) {
        g->y++;
        g->fall_s += g->fast ? FAST_S : FALL_S;
        g->rest_s = g->rests < RESTS_MOST ? REST_S : g->rest_s;
    }
    if (!fits(g, g->turn, g->x, g->y + 1)) {
        g->fall_s = fmaxf(g->fall_s, 0);
        g->rest_s -= g->fast ? dt * 4 : dt;
        if (g->rest_s <= 0) {
            return land(g);
        }
    }
    return 0;
}
