#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    size_t start;     // first sample to keep after trimming
    size_t count;     // samples kept
    float gain;       // gain that was applied
    int peak_before;  // loudest sample before gain
    int rms_before;
} audio_fx_result_t;

// Cleans up a 16 bit mono recording in place so quiet speech plays back loud:
//  1. trims the knob press and release clicks off the ends (if trim_clicks)
//  2. removes any DC offset from the microphone
//  3. boosts it toward a target loudness, capped so that it never clips and
//     never amplifies near silence into loud hiss
audio_fx_result_t audio_fx_normalize(int16_t *samples, size_t count, int sample_rate, bool trim_clicks);
