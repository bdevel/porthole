#pragma once

#include <stdbool.h>
#include <stdint.h>

// Animal voices: a buzz (or breath), shaped by a throat and a mouth. Plain C
// with no ESP-IDF, so it can also be built and checked on a computer.

#define ANIMAL_FORMANTS (3)

typedef struct {
    int ms;
    float pitch[3];       // at the start, the middle and the end
    float breath;         // 0 is all voice, 1 is all breath
    float shake_hz;       // a bleat shakes about 8 times a second
    float shake_pitch, shake_level;  // how much, from 0 to 1
    int open_ms;          // how long the mouth takes to open
    float shut[ANIMAL_FORMANTS], open[ANIMAL_FORMANTS];  // what it rings at, in Hz
    int rise_ms, fall_ms; // how quickly it starts, and fades at the end
    float level;
} animal_t;

typedef struct {
    float gain, b, c;     // out = gain * (in - in before last) + b * out1 + c * out2
    float out1, out2;
} animal_ring_t;

typedef struct {
    const animal_t *v;
    int rate, at, total;
    float phase, flow;
    float in1, in2;
    uint32_t seed;
    animal_ring_t rings[ANIMAL_FORMANTS];
} animal_run_t;

void animal_start(animal_run_t *r, const animal_t *v, int rate);
int animal_run(animal_run_t *r, int16_t *out, int n);  // returns how many it made, 0 at the end
