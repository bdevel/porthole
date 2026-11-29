#include <math.h>
#include <stdlib.h>
#include "audio_fx.h"

#define TRIM_START_MS  (60)       // knob press click
#define TRIM_END_MS    (150)      // knob release click
#define TARGET_RMS     (9000.0f)  // about -11 dBFS, loud speech
#define MAX_GAIN       (40.0f)    // +32 dB, enough for a soft voice at arm's length
#define LIMIT          (24000.0f) // the limiter starts pulling peaks down here
#define RELEASE_MS     (60)       // how fast the limiter lets go after a peak

audio_fx_result_t audio_fx_normalize(int16_t *s, size_t count, int sample_rate, bool trim_clicks)
{
    audio_fx_result_t r = { .start = 0, .count = count, .gain = 1.0f };

    size_t trim_start = (size_t)sample_rate * TRIM_START_MS / 1000;
    size_t trim_end = (size_t)sample_rate * TRIM_END_MS / 1000;
    if (trim_clicks && count > (trim_start + trim_end) * 2) {
        r.start = trim_start;
        r.count = count - trim_start - trim_end;
    }
    int16_t *x = s + r.start;
    size_t n = r.count;
    if (n == 0) {
        return r;
    }

    int64_t sum = 0;
    for (size_t i = 0; i < n; i++) {
        sum += x[i];
    }
    int dc = (int)(sum / (int64_t)n);

    int peak = 0;
    double sq = 0;
    for (size_t i = 0; i < n; i++) {
        int v = x[i] - dc;
        x[i] = (int16_t)(v > 32767 ? 32767 : (v < -32768 ? -32768 : v));
        peak = abs(v) > peak ? abs(v) : peak;
        sq += (double)v * v;
    }
    float rms = sqrtf((float)(sq / n));
    r.peak_before = peak;
    r.rms_before = (int)rms;

    // Gain comes from the average loudness, so one loud click no longer stops
    // a quiet voice from being boosted. The limiter below handles the peaks.
    float g = rms > 0 ? TARGET_RMS / rms : 1.0f;
    g = g > MAX_GAIN ? MAX_GAIN : (g < 1.0f ? 1.0f : g);
    r.gain = g;

    // Peak limiter: an envelope that jumps up instantly and decays slowly, and
    // a gain that keeps the envelope under LIMIT. Anything that still gets past
    // is soft clipped so it rounds off and does not crack.
    const float release = expf(-1.0f / (sample_rate * RELEASE_MS / 1000.0f));
    const float headroom = 32767.0f - LIMIT;
    float env = 0;
    for (size_t i = 0; i < n; i++) {
        float y = x[i] * g;
        float a = fabsf(y);
        env = a > env ? a : env * release;
        if (env > LIMIT) {
            y *= LIMIT / env;
            a = fabsf(y);
        }
        if (a > LIMIT) {
            float over = LIMIT + headroom * tanhf((a - LIMIT) / headroom);
            y = y < 0 ? -over : over;
        }
        x[i] = (int16_t)y;
    }
    return r;
}
