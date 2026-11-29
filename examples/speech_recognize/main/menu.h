#pragma once

#include "app.h"

// A small menu over the open app: turn to choose, click to pick. Only one can
// be open, and it goes away with the app's screen. Call from the LVGL task.

// Opens it with one item selected. The item at index red (or -1) is drawn in
// red. items must stay valid while the menu is open.
void menu_open(lv_obj_t *parent, const char *title, const char *const *items, int count, int selected, int red);
bool menu_is_open(void);
// Pass it every knob event while it is open. Returns the index that was
// picked (the menu has then closed), or -1.
int menu_input(input_event_t ev);
