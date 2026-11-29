#pragma once

#include "lvgl.h"

// Big seven segment digits, like an alarm clock. Shows 0-9 : . - and spaces,
// at any size. The object resizes itself to fit the text.
lv_obj_t *seg_create(lv_obj_t *parent, int digit_height);
void seg_set(lv_obj_t *obj, const char *text, lv_color_t color);
