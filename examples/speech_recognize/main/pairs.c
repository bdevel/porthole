#include <string.h>
#include "pairs.h"

void pairs_start(pairs_t *p, uint32_t seed)
{
    memset(p, 0, sizeof(*p));
    p->first = p->second = -1;
    p->pairs_left = PAIRS_ANIMALS;
    for (int i = 0; i < PAIRS_TILES; i++) {
        p->animal[i] = i / 2;
    }
    for (int i = PAIRS_TILES - 1; i > 0; i--) {  // shuffle
        seed = seed * 1664525u + 1013904223u;
        int j = (seed >> 16) % (i + 1);
        uint8_t t = p->animal[i];
        p->animal[i] = p->animal[j];
        p->animal[j] = t;
    }
}

void pairs_hide(pairs_t *p)
{
    if (p->second >= 0) {
        p->up[p->first] = p->up[p->second] = false;
        p->first = p->second = -1;
    }
}

pairs_result_t pairs_pick(pairs_t *p, int tile)
{
    pairs_hide(p);  // no need to wait for a miss to turn back
    if (tile < 0 || tile >= PAIRS_TILES || p->up[tile]) {
        return PAIRS_IGNORED;
    }
    p->up[tile] = true;
    if (p->first < 0) {
        p->first = tile;
        return PAIRS_FIRST;
    }
    p->tries++;
    if (p->animal[tile] != p->animal[p->first]) {
        p->second = tile;
        return PAIRS_MISS;
    }
    p->found[tile] = p->found[p->first] = true;
    p->first = -1;
    return --p->pairs_left == 0 ? PAIRS_DONE : PAIRS_MATCH;
}

int pairs_next(const pairs_t *p, int tile, int step)
{
    for (int i = 0; i < PAIRS_TILES; i++) {
        tile = (tile + step + PAIRS_TILES) % PAIRS_TILES;
        if (!p->found[tile]) {
            break;
        }
    }
    return tile;
}
