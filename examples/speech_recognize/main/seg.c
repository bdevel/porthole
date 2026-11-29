#include <string.h>
#include "seg.h"

typedef struct {
    char text[16];
    lv_color_t color;
    int h;
} seg_t;

static int char_width(const seg_t *s, char c)
{
    return c == ':' ? s->h * 22 / 100 : (c == '.' ? s->h * 14 / 100 : s->h * 54 / 100);
}

// Which segments light up, as bits: top, upper right, lower right, bottom,
// lower left, upper left, middle.
static uint8_t segments(char c)
{
    static const uint8_t digits[10] = { 0x3F, 0x06, 0x5B, 0x4F, 0x66, 0x6D, 0x7D, 0x07, 0x7F, 0x6F };
    return c >= '0' && c <= '9' ? digits[c - '0'] : (c == '-' ? 0x40 : 0);
}

static void draw_cb(lv_event_t *e)
{
    const seg_t *s = lv_event_get_user_data(e);
    lv_draw_ctx_t *ctx = lv_event_get_draw_ctx(e);
    lv_area_t box;
    lv_obj_get_coords(lv_event_get_target(e), &box);

    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.bg_color = s->color;
    d.bg_opa = LV_OPA_COVER;

    const int t = s->h * 11 / 100;    // how thick a segment is
    const int g = LV_MAX(1, t / 6);   // the gap between segments
    const int space = s->h * 13 / 100;
    const int top = box.y1, mid = top + s->h / 2, bottom = top + s->h;
    d.radius = t / 3;
    int x = box.x1;
    for (const char *c = s->text; *c; c++) {
        int w = char_width(s, *c);
        if (*c == ':' || *c == '.') {
            int dx = x + (w - t) / 2;
            lv_area_t dot = { dx, bottom - t, dx + t - 1, bottom - 1 };
            if (*c == ':') {
                dot.y1 = top + s->h * 30 / 100;
                dot.y2 = dot.y1 + t - 1;
                lv_draw_rect(ctx, &d, &dot);
                dot.y1 = top + s->h * 62 / 100;
                dot.y2 = dot.y1 + t - 1;
            }
            lv_draw_rect(ctx, &d, &dot);
        } else {
            const int l = x, r = x + w;
            const lv_area_t shapes[7] = {
                { l + t / 2 + g, top, r - t / 2 - g - 1, top + t - 1 },
                { r - t, top + t / 2 + g, r - 1, mid - g - 1 },
                { r - t, mid + g, r - 1, bottom - t / 2 - g - 1 },
                { l + t / 2 + g, bottom - t, r - t / 2 - g - 1, bottom - 1 },
                { l, mid + g, l + t - 1, bottom - t / 2 - g - 1 },
                { l, top + t / 2 + g, l + t - 1, mid - g - 1 },
                { l + t + g, mid - t / 2, r - t - g - 1, mid - t / 2 + t - 1 },
            };
            uint8_t on = segments(*c);
            for (int i = 0; i < 7; i++) {
                if (on & (1 << i)) {
                    lv_draw_rect(ctx, &d, &shapes[i]);
                }
            }
        }
        x += w + space;
    }
}

static void delete_cb(lv_event_t *e)
{
    lv_mem_free(lv_event_get_user_data(e));
}

lv_obj_t *seg_create(lv_obj_t *parent, int digit_height)
{
    seg_t *s = lv_mem_alloc(sizeof(*s));
    *s = (seg_t){ .h = digit_height, .color = lv_color_white() };
    lv_obj_t *obj = lv_obj_create(parent);
    lv_obj_remove_style_all(obj);
    lv_obj_clear_flag(obj, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(obj, 1, digit_height);
    lv_obj_set_user_data(obj, s);
    lv_obj_add_event_cb(obj, draw_cb, LV_EVENT_DRAW_MAIN, s);
    lv_obj_add_event_cb(obj, delete_cb, LV_EVENT_DELETE, s);
    return obj;
}

void seg_set(lv_obj_t *obj, const char *text, lv_color_t color)
{
    seg_t *s = lv_obj_get_user_data(obj);
    if (strcmp(s->text, text) == 0 && s->color.full == color.full) {
        return;  // only redraw what changed
    }
    strlcpy(s->text, text, sizeof(s->text));
    s->color = color;
    int w = 0;
    for (const char *c = s->text; *c; c++) {
        w += char_width(s, *c) + (c[1] ? s->h * 13 / 100 : 0);
    }
    lv_obj_set_width(obj, LV_MAX(w, 1));
    lv_obj_invalidate(obj);
}
