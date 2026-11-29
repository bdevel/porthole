#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_http_client.h"

// Hold to talk: records while the knob is held. In Messages the recording goes
// to the computer running `watcher listen` (see MESSAGES.md), which transcribes
// it, and the transcript comes back as a message with the recording attached.
// Other apps can use the recording themselves.

void voice_init(void);

// Call when the knob goes down in an app that offers hold to talk. Safe from
// the LVGL task. A short press records nothing.
void voice_press(void);

// The same, for another use of the recording (16 kHz mono 16 bit samples).
// on_clip runs on the voice task, and clip is only valid until it returns.
// silent means nobody seemed to be talking. Everything here must stay valid.
typedef struct {
    const char *title, *hint;  // shown while recording
    void (*on_clip)(const uint8_t *clip, size_t len, bool silent);
} voice_user_t;
void voice_press_for(const voice_user_t *user);

// POSTs a recording as a WAV, with the API token, and waits for the headers of
// the answer. Returns NULL if it could not be sent. Read the answer with
// esp_http_client_read() and finish with voice_post_end().
esp_http_client_handle_t voice_post(const char *url, const uint8_t *clip, size_t len, int *status);
void voice_post_end(esp_http_client_handle_t c);
