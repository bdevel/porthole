#pragma once

// Hold to talk: records while the knob is held, then sends the audio to the
// computer running `watcher listen` (see MESSAGES.md), which transcribes it.
// The transcript comes back as a message with the recording attached.

void voice_init(void);

// Call when the knob goes down in an app that offers hold to talk. Safe from
// the LVGL task. A short press records nothing.
void voice_press(void);
