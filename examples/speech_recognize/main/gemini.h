#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Talks to Google's Gemini API over HTTPS, without a computer in between. The
// API key is built into the firmware by `make gemini` (kept out of git).
//
// Everything here blocks for seconds, so call it from a task of its own, not
// the LVGL task. Recordings go to Google, but only when you hold the knob.

bool gemini_ready(void);  // a key is set and Wi-Fi is up
bool gemini_has_key(void);
// Whether hold to talk and Translate use Gemini: there is a key, and Settings
// does not say to use the Mac instead.
bool gemini_chosen(void);

// Sends a recording (16 kHz mono 16 bit samples) with instructions, and gets
// back what was heard and the answer. With chat, earlier turns of the
// conversation go too, and this turn is remembered. On failure, returns false
// with a reason for people in err.
bool gemini_hear(const char *instructions, bool chat, const uint8_t *pcm, size_t len, char *heard, size_t heard_len,
                 char *reply, size_t reply_len, char *err, size_t err_len);

// Speaks text in Gemini's voice. Returns mono 16 bit samples in PSRAM (free
// them with heap_caps_free), or NULL with a reason in err.
int16_t *gemini_speak(const char *text, size_t *samples, int *rate, char *err, size_t err_len);

// The same, but each piece of voice goes to cb as it arrives, so it can be
// played at once. cb gets mono 16 bit samples at rate. Returns false with a
// reason in err if no voice came.
typedef void (*gemini_voice_cb)(const int16_t *samples, size_t n, int rate, void *ctx);
bool gemini_speak_stream(const char *text, gemini_voice_cb cb, void *ctx, char *err, size_t err_len);

void gemini_forget(void);  // starts a new conversation

// For a screen showing what is going on: called on the calling task when the
// request has been sent and Gemini is working on it, and again when its
// answer starts to arrive. Set it before a call and clear it (NULL) after.
typedef enum { GEMINI_WAITING, GEMINI_RECEIVING } gemini_stage_t;
void gemini_on_stage(void (*cb)(gemini_stage_t stage));
