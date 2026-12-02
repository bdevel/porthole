#include <math.h>
#include <string.h>
#include "animal.h"

#define PI            (3.14159265f)
#define TUNE_EVERY    (64)       // samples between changes to the shape of the mouth
#define RISE          (0.40f)    // how much of each buzz the throat spends opening
#define FALL          (0.16f)    // and closing, which is quicker
#define SHAKE_IN_S    (0.12f)    // the shaking builds up over this long

static const float ring_level[ANIMAL_FORMANTS] = { 1.0f, -0.8f, 0.5f };  // every other one is upside down

void animal_start(animal_run_t *r, const animal_t *v, int rate)
{
    memset(r, 0, sizeof(*r));
    r->v = v;
    r->rate = rate;
    r->total = rate / 1000 * v->ms;
    r->seed = 20077;
}

static float between(const float p[3], float t)  // t is from 0 to 1
{
    // A curve through all three, so it never jumps.
    float a = p[0], b = p[1], c = p[2];
    return a + t * ((4 * b - 3 * a - c) + t * 2 * (a - 2 * b + c));
}

static void tune(animal_run_t *r)
{
    const animal_t *v = r->v;
    float open = v->open_ms > 0 ? fminf((float)r->at * 1000 / r->rate / v->open_ms, 1) : 1;
    open = open * open * (3 - 2 * open);
    for (int i = 0; i < ANIMAL_FORMANTS; i++) {
        float f = v->shut[i] + (v->open[i] - v->shut[i]) * open;
        float k = expf(-PI * (70 + f * 0.06f) / r->rate);
        r->rings[i].gain = (1 - k * k) / 2 * ring_level[i];
        r->rings[i].b = 2 * k * cosf(2 * PI * f / r->rate);
        r->rings[i].c = -k * k;
    }
}

int animal_run(animal_run_t *r, int16_t *out, int n)
{
    const animal_t *v = r->v;
    int made = 0;
    for (; made < n && r->at < r->total; made++, r->at++) {
        if (r->at % TUNE_EVERY == 0) {
            tune(r);
        }
        float s = (float)r->at / r->rate;
        float shake = sinf(2 * PI * v->shake_hz * s) * fminf(s / SHAKE_IN_S, 1);
        float pitch = between(v->pitch, (float)r->at / r->total) * (1 + v->shake_pitch * shake);
        r->phase += pitch / r->rate;
        r->phase -= floorf(r->phase);

        // Air comes through the throat in puffs. What is heard is how quickly it changes.
        float flow = 0;
        if (r->phase < RISE) {
            flow = 0.5f * (1 - cosf(PI * r->phase / RISE));
        } else if (r->phase < RISE + FALL) {
            flow = cosf(PI / 2 * (r->phase - RISE) / FALL);
        }
        float buzz = (flow - r->flow) * r->rate / pitch * 0.25f;
        r->flow = flow;
        r->seed = r->seed * 1664525u + 1013904223u;
        float air = ((float)(r->seed >> 8) / 8388608.0f - 1) * 2;
        air *= v->breath < 1 ? 0.5f + 0.5f * flow : 1;  // with no voice, nothing pulses
        float in = buzz * (1 - v->breath) + air * v->breath;

        float sum = 0;
        for (int i = 0; i < ANIMAL_FORMANTS; i++) {
            animal_ring_t *g = &r->rings[i];
            float y = g->gain * (in - r->in2) + g->b * g->out1 + g->c * g->out2;
            g->out2 = g->out1;
            g->out1 = y;
            sum += y;
        }
        r->in2 = r->in1;
        r->in1 = in;

        float ms = s * 1000, left = v->ms - ms;
        float env = fminf(1, ms / v->rise_ms) * fminf(1, fmaxf(left, 0) / v->fall_ms);
        env *= 1 - v->shake_level * 0.5f * (1 - shake) * fminf(s / SHAKE_IN_S, 1);
        out[made] = (int16_t)(tanhf(sum * v->level) * env * 30000);  // rounds off the peaks, so it can be louder
    }
    return made;
}
