#pragma once

// Steadies the touchscreen. Call once the display has started.
void touch_init(void);

// How often to read the touchscreen, in milliseconds. The usual is
// TOUCH_NORMAL_MS.
#define TOUCH_NORMAL_MS (30)
void touch_set_period(int ms);
