#pragma once

#include <stdbool.h>

// Turns the screen off while the radio plays and nobody has touched anything
// for a minute, but only in Radio and on the home screen, where there is
// nothing to read. The first turn or press afterwards only wakes it. Messages,
// questions, the timer and the alarm wake it too.

//
// On battery, the Watcher also powers itself off after five minutes with no
// touch or knob, after a 20 second warning that any touch or turn cancels. It
// stays on in Clock, while the radio plays, and while something is going on:
// the timer or alarm, the recorder, a sound, a message or question on screen,
// or a book reading itself.

void screen_init(void);   // before anything else adds an input hook
bool screen_is_off(void);

// For self tests: how long it waits, in milliseconds. 0 is the usual time.
void screen_test_wait(int ms);
// For self tests: power off after ms instead (0 for the usual time), as if on
// battery, but only log that it would and go on.
void screen_test_power(int ms);
bool screen_test_powered_off(void);  // and clears it
