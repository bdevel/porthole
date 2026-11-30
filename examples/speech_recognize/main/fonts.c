#include "app.h"

// The built-in fonts, which use the accented letters when they do not have a
// letter themselves. See tools/make-accents.py.
extern const lv_font_t font_accents_20, font_accents_28, font_accents_36, font_accents_48;
lv_font_t font_body, font_title, font_36, font_48;

void fonts_init(void)
{
    font_body = lv_font_montserrat_20;
    font_body.fallback = &font_accents_20;
    font_title = lv_font_montserrat_28;
    font_title.fallback = &font_accents_28;
    font_36 = lv_font_montserrat_36;
    font_36.fallback = &font_accents_36;
    font_48 = lv_font_montserrat_48;
    font_48.fallback = &font_accents_48;
}
