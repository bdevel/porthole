#pragma once

#include "lvgl.h"

typedef enum {
    ICON_STOP,     // rounded square
    ICON_RECORD,   // circle
    ICON_PLAY,     // right pointing triangle
    ICON_CAMERA,   // camera body with a lens
    ICON_PHOTOS,   // picture frame with a mountain and a sun
    ICON_SPEAKER,  // speaker cone with sound waves
    ICON_MESSAGE,  // speech bubble
    ICON_GEAR,     // cog wheel
    ICON_RADIO,    // a little radio with an aerial
    ICON_CLOCK,    // a round clock with hands
    ICON_DRAW,     // a pencil and the line it drew
    ICON_GAMES,    // a game controller
    ICON_CAR,      // a car from the side
    ICON_PAW,      // a paw print
    ICON_SHEEP,    // a sheep from the side
    ICON_FLOWER,   // a flower with a stem
    ICON_TRANSLATE,  // two speech bubbles
    ICON_BOOK,     // an open book
    ICON_GEM,      // a cut gem
    ICON_BLUETOOTH,  // the Bluetooth rune on a rounded badge
    ICON_LIGHTHOUSE,  // a lighthouse with its beams
} icon_t;

// Draws icon centred in area. scale is a percentage of the area (100 = fill).
void icon_draw(lv_draw_ctx_t *draw_ctx, const lv_area_t *area, icon_t icon, lv_color_t color, int scale);

// A plain object that draws an icon. Change it with icon_obj_set().
lv_obj_t *icon_obj_create(lv_obj_t *parent, lv_coord_t size, icon_t icon, lv_color_t color);
void icon_obj_set(lv_obj_t *obj, icon_t icon, lv_color_t color, int scale);
