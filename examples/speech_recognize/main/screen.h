#pragma once

#include <stdbool.h>

// Turns the screen off while the radio plays and nobody has touched anything
// for a minute, but only in Radio and on the home screen, where there is
// nothing to read. The first turn or press afterwards only wakes it. Messages,
// questions, the timer and the alarm wake it too.

void screen_init(void);   // before anything else adds an input hook
bool screen_is_off(void);

// For self tests: how long it waits, in milliseconds. 0 is the usual time.
void screen_test_wait(int ms);
