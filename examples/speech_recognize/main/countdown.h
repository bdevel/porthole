#pragma once

#include <stdbool.h>
#include <stdint.h>

// The countdown timer. It keeps going whatever app is open, and rings over all
// of them. Call everything on the LVGL task, or with LVGL locked.

#define COUNTDOWN_MAX (99 * 60 + 59)  // seconds

void countdown_init(void);       // after alarm_init() and before messages_init()

int64_t countdown_left_ms(void);
bool countdown_running(void);
bool countdown_fresh(void);      // not started since it was set or reset
bool countdown_ringing(void);

void countdown_set(int seconds);  // also saves it for next time
void countdown_toggle(void);      // start, pause or go on
void countdown_reset(void);
