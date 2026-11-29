#include <math.h>
#include <string.h>
#include "sparkle.h"

#define PI_F          (3.14159265f)
#define STEP_S        (0.17f)
#define CLIMB         (12)      // steps that climb
#define SHIMMER       (5)       // then steps of only small bells, fading
#define PHRASE_STEPS  (29)      // the rest is silence, for the bells to ring out
#define ATTACK_S      (0.006f)  // soft enough not to click
#define START_DB      (-26.0f)  // how much quieter it starts
#define LEVEL         (0.40f)   // leaves room for every bell ringing at once

// D major pentatonic, which sounds sweet whatever overlaps. The speaker is
// loudest near 2 kHz, so climbing also makes it clearer.
static const float scale[] = {
    587.3f, 659.3f, 740.0f, 880.0f, 987.8f,
    1174.7f, 1318.5f, 1480.0f, 1760.0f, 1975.5f,
    2349.3f, 2637.0f, 2960.0f, 3520.0f, 3951.1f,
};
#define SCALE_LEN ((int)(sizeof(scale) / sizeof(scale[0])))

static float rnd(sparkle_t *s)  // 0 to 1
{
    s->seed = s->seed * 1664525u + 1013904223u;
    return (float)(s->seed >> 8) / 16777216.0f;
}

static void partial(sparkle_t *s, float f, float amp, float decay_s, int wait)
{
    sparkle_voice_t *v = NULL;
    for (int i = 0; i < SPARKLE_VOICES && v == NULL; i++) {
        if (s->v[i].life == 0) {
            v = &s->v[i];
        }
    }
    if (v == NULL || f > 0.45f * s->rate) {
        return;  // only ever a faint extra
    }
    float w = 2 * PI_F * f / s->rate;
    float r = expf(-1.0f / (decay_s * s->rate));
    *v = (sparkle_voice_t){
        .y1 = 0, .y2 = -amp * sinf(w) / r,
        .a = 2 * r * cosf(w), .b = r * r,
        .wait = wait, .life = (int)(decay_s * 7 * s->rate),
    };
}

static void bell(sparkle_t *s, float f, float amp, float decay_s, float wait_s)
{
    int wait = (int)(wait_s * s->rate);
    partial(s, f, amp, decay_s, wait);
    partial(s, f * 2.0f, amp * 0.22f, decay_s * 0.5f, wait);
    partial(s, f * 2.76f, amp * 0.10f, decay_s * 0.25f, wait);  // the glassy part
}

static void glitter(sparkle_t *s, int lowest, float amp)
{
    int n = lowest + (int)(rnd(s) * (SCALE_LEN - lowest));
    partial(s, scale[n], amp * (0.5f + 0.5f * rnd(s)), 0.12f + 0.2f * rnd(s), (int)(rnd(s) * STEP_S * s->rate));
}

static void next_step(sparkle_t *s)
{
    int k = s->step;
    if (k < CLIMB) {
        bell(s, scale[k + s->phrase % 3], 0.8f, 0.45f, 0);  // each phrase starts a little higher, then back
        glitter(s, 8, 0.12f + 0.02f * k);
        if (k % 2) {
            glitter(s, 10, 0.12f + 0.02f * k);
        }
    } else if (k < CLIMB + SHIMMER) {
        float fade = 1.0f - (float)(k - CLIMB) / SHIMMER;
        for (int i = 0; i < 3; i++) {
            glitter(s, 9, 0.35f * fade);
        }
    }
    if (++s->step == PHRASE_STEPS) {
        s->step = 0;
        s->phrase++;
    }
}

void sparkle_start(sparkle_t *s, int rate, float rise_s)
{
    memset(s, 0, sizeof(*s));
    s->rate = rate;
    s->rise_s = rise_s;
    s->seed = 12345;
}

void sparkle_run(sparkle_t *s, int16_t *out, int n)
{
    int attack = (int)(ATTACK_S * s->rate);
    while (n > 0) {
        if (s->step_left == 0) {
            next_step(s);
            s->step_left = (int)(STEP_S * s->rate);
        }
        int count = n < s->step_left ? n : s->step_left;
        if (count > 256) {
            count = 256;
        }
        float mix[256] = { 0 };
        for (int i = 0; i < SPARKLE_VOICES; i++) {
            sparkle_voice_t *v = &s->v[i];
            for (int k = 0; k < count && v->life; k++) {
                if (v->wait > 0) {
                    v->wait--;
                    continue;
                }
                float y = v->a * v->y1 - v->b * v->y2;
                v->y2 = v->y1;
                v->y1 = y;
                mix[k] += v->age < attack ? y * v->age / attack : y;
                if (++v->age >= v->life) {
                    v->life = 0;
                }
            }
        }
        float db = s->t < s->rise_s ? START_DB * (1.0f - s->t / s->rise_s) : 0;
        float gain = LEVEL * powf(10.0f, db / 20) * 32767;
        for (int k = 0; k < count; k++) {
            float x = mix[k] * gain;
            out[k] = (int16_t)(x > 32767 ? 32767 : (x < -32767 ? -32767 : x));
        }
        s->t += (float)count / s->rate;
        s->step_left -= count;
        out += count;
        n -= count;
    }
}
