#pragma once

#include <stdint.h>

// The wake up sound: soft bells climbing a scale, with small bright ones
// scattered around them. It plays in phrases of about 5 seconds and starts
// quiet. Plain C with no ESP-IDF, so it can also be built and checked on a
// computer.

#define SPARKLE_VOICES (64)

// One decaying sine wave.
typedef struct {
    float y1, y2;     // the last two samples
    float a, b;       // next = a * y1 - b * y2
    int wait;         // samples until it starts
    int age, life;    // life is 0 when free
} sparkle_voice_t;

typedef struct {
    int rate;
    float rise_s;     // how long it takes to reach full volume
    int step, phrase; // phrase counts up from 0
    int step_left;    // samples until the next step
    float t;          // seconds played
    uint32_t seed;
    sparkle_voice_t v[SPARKLE_VOICES];
} sparkle_t;

void sparkle_start(sparkle_t *s, int rate, float rise_s);
void sparkle_run(sparkle_t *s, int16_t *out, int n);
