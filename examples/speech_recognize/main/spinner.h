#pragma once

#include "lvgl.h"

// The loading animation: a little sailboat rocking on the waves, for while
// something is being sent or worked on. It animates itself while it exists.
// The height is about two thirds of the width.
lv_obj_t *spinner_create(lv_obj_t *parent, lv_coord_t width);
