#include <math.h>
#include "spinner.h"

#define FRAME_MS  (40)
#define ROCK_MS   (1800)   // one rock to and fro
#define WAVE_MS   (1400)   // the waves move one length in this time

typedef struct {
    lv_timer_t *timer;
    uint32_t start;
} spin_t;

static lv_draw_ctx_t *dc;
static float ox, oy, ca, sa, u;  // the pivot on the water, the tilt, and the size of one unit

// A point of the boat, tilted about the pivot. x and y are in units.
static lv_point_t at(float x, float y)
{
    return (lv_point_t){ (lv_coord_t)lroundf(ox + (x * ca - y * sa) * u), (lv_coord_t)lroundf(oy + (x * sa + y * ca) * u) };
}

static void fill(const lv_point_t *p, int n, uint32_t color)
{
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.bg_color = lv_color_hex(color);
    d.bg_opa = LV_OPA_COVER;
    lv_draw_polygon(dc, &d, p, n);
}

static void wave(const lv_area_t *a, float y, float phase, float height, int width, uint32_t color)
{
    lv_draw_line_dsc_t d;
    lv_draw_line_dsc_init(&d);
    d.color = lv_color_hex(color);
    d.width = width;
    d.round_start = d.round_end = 1;
    float w = lv_area_get_width(a), len = w / 2.2f;
    lv_point_t prev = { 0 };
    for (int i = 0; i <= 24; i++) {
        float x = w * i / 24;
        lv_point_t p = { (lv_coord_t)(a->x1 + x), (lv_coord_t)lroundf(y + sinf((x / len + phase) * 6.2832f) * height) };
        if (i) {
            lv_draw_line(dc, &d, &prev, &p);
        }
        prev = p;
    }
}

static void draw_cb(lv_event_t *e)
{
    lv_obj_t *obj = lv_event_get_target(e);
    spin_t *s = lv_event_get_user_data(e);
    dc = lv_event_get_draw_ctx(e);
    lv_area_t a;
    lv_obj_get_coords(obj, &a);
    float w = lv_area_get_width(&a);
    uint32_t t = lv_tick_elaps(s->start);
    float rock = sinf(t * 6.2832f / ROCK_MS), lift = cosf(t * 6.2832f / ROCK_MS);
    float tilt = rock * 0.16f;  // about 9 degrees each way
    u = w / 100;
    ox = a.x1 + w / 2;
    oy = a.y1 + 50 * u + lift * 2.5f * u;
    ca = cosf(tilt), sa = sinf(tilt);
    float flow = (float)(t % WAVE_MS) / WAVE_MS;

    wave(&a, a.y1 + 50 * u, flow + 0.5f, 2.5f * u, LV_MAX(2, (int)(2 * u)), 0x0D47A1);   // behind
    lv_point_t sail[3] = { at(2, -6), at(2, -44), at(24, -6) };
    lv_point_t jib[3] = { at(-2, -6), at(-2, -36), at(-18, -6) };
    lv_point_t mast[4] = { at(-1.2f, 0), at(-1.2f, -48), at(1.2f, -48), at(1.2f, 0) };
    lv_point_t hull[4] = { at(-28, -4), at(30, -4), at(20, 8), at(-20, 8) };
    lv_point_t flag[3] = { at(1, -48), at(1, -42), at(9, -45) };
    fill(mast, 4, 0x8D6E63);
    fill(sail, 3, 0xFFFDF5);
    fill(jib, 3, 0xE3DCCB);
    fill(flag, 3, 0xE53935);
    fill(hull, 4, 0xC0392B);
    lv_point_t stripe[4] = { at(-27, -4), at(29, -4), at(28, -1), at(-25, -1) };
    fill(stripe, 4, 0xF5F5F5);
    wave(&a, a.y1 + 56 * u, flow, 3 * u, LV_MAX(3, (int)(3 * u)), 0x1E88E5);           // in front
}

static void tick_cb(lv_timer_t *t)
{
    lv_obj_invalidate(t->user_data);
}

static void delete_cb(lv_event_t *e)
{
    spin_t *s = lv_event_get_user_data(e);
    lv_timer_del(s->timer);
    lv_mem_free(s);
}

lv_obj_t *spinner_create(lv_obj_t *parent, lv_coord_t width)
{
    lv_obj_t *obj = lv_obj_create(parent);
    lv_obj_remove_style_all(obj);
    lv_obj_set_size(obj, width, width * 66 / 100);
    lv_obj_clear_flag(obj, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    spin_t *s = lv_mem_alloc(sizeof(*s));
    s->start = lv_tick_get();
    s->timer = lv_timer_create(tick_cb, FRAME_MS, obj);
    lv_obj_add_event_cb(obj, draw_cb, LV_EVENT_DRAW_MAIN, s);
    lv_obj_add_event_cb(obj, delete_cb, LV_EVENT_DELETE, s);
    return obj;
}
