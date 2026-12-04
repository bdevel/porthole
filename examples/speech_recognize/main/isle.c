#include <math.h>
#include <string.h>
#include "isle.h"

#define W        (412)
#define HZ       ISLE_HORIZON
#define ROCK_TOP (250)   // the flat top of the island, where things stand
#define DOCK_Y   (262)   // the top of the dock's planks
#define DOCK_X1  (262)
#define DOCK_X2  (338)
#define LIGHT_X  (128)   // the middle of the lighthouse
#define LAMP_Y   (124)   // the middle of the lamp

/* ---------- Drawing, clipped to the strip LVGL is drawing ---------- */

static lv_draw_ctx_t *dc;
static int sc = 1;  // scale for the characters

// The camera: scene point (cx, cy) shows at screen point (sx, sy), zoomed.
static float vz = 1, vcx, vcy, vsx, vsy;

static int TX(int x)
{
    return (int)lroundf(vsx + (x - vcx) * vz);
}

static int TY(int y)
{
    return (int)lroundf(vsy + (y - vcy) * vz);
}

static int TS(int size)
{
    return size <= 0 ? size : LV_MAX(1, (int)lroundf(size * vz));
}

static void set_view(float zoom)
{
    vz = zoom > 0 ? zoom : 1;
    if (vz == 1) {
        vcx = vcy = vsx = vsy = 0;
    } else {
        vcx = 185, vcy = 245, vsx = 206, vsy = 236;  // the island stays near the middle
    }
}

static bool off_strip(int x1, int y1, int x2, int y2)
{
    const lv_area_t *c = dc->clip_area;
    return y2 < c->y1 || y1 > c->y2 || x2 < c->x1 || x1 > c->x2;
}

static void rect_opa(int x, int y, int w, int h, int radius, lv_color_t color, lv_opa_t opa)
{
    if (vz != 1) {
        int x2 = TX(x + w), y2 = TY(y + h);
        x = TX(x), y = TY(y), w = LV_MAX(1, x2 - x), h = LV_MAX(1, y2 - y);
        radius = radius == LV_RADIUS_CIRCLE ? radius : TS(radius);
    }
    if (w <= 0 || h <= 0 || off_strip(x, y, x + w - 1, y + h - 1)) {
        return;
    }
    lv_area_t a = { x, y, x + w - 1, y + h - 1 };
    lv_draw_rect_dsc_t r;
    lv_draw_rect_dsc_init(&r);
    r.bg_color = color;
    r.bg_opa = opa;
    r.radius = radius;
    lv_draw_rect(dc, &r, &a);
}

static void rect(int x, int y, int w, int h, int radius, lv_color_t color)
{
    rect_opa(x, y, w, h, radius, color, LV_OPA_COVER);
}

static void ell(int x, int y, int rx, int ry, lv_color_t color)
{
    rect(x - rx, y - ry, 2 * rx, 2 * ry, LV_RADIUS_CIRCLE, color);
}

static void ring(int x, int y, int rx, int ry, int width, lv_color_t color, lv_opa_t opa)
{
    x = TX(x), y = TY(y), rx = TS(rx), ry = TS(ry), width = TS(width);
    if (off_strip(x - rx, y - ry, x + rx, y + ry)) {
        return;
    }
    lv_area_t a = { x - rx, y - ry, x + rx - 1, y + ry - 1 };
    lv_draw_rect_dsc_t r;
    lv_draw_rect_dsc_init(&r);
    r.bg_opa = LV_OPA_TRANSP;
    r.radius = LV_RADIUS_CIRCLE;
    r.border_color = color;
    r.border_width = width;
    r.border_opa = opa;
    lv_draw_rect(dc, &r, &a);
}

static void vgrad(int x, int y, int w, int h, lv_color_t top, lv_color_t bottom)
{
    int x2 = TX(x + w), y2 = TY(y + h);
    x = TX(x), y = TY(y), w = x2 - x, h = y2 - y;
    if (off_strip(x, y, x + w - 1, y + h - 1)) {
        return;
    }
    lv_area_t a = { x, y, x + w - 1, y + h - 1 };
    lv_draw_rect_dsc_t r;
    lv_draw_rect_dsc_init(&r);
    r.bg_opa = LV_OPA_COVER;
    r.bg_grad.dir = LV_GRAD_DIR_VER;
    r.bg_grad.stops_count = 2;
    r.bg_grad.stops[0].color = top;
    r.bg_grad.stops[0].frac = 0;
    r.bg_grad.stops[1].color = bottom;
    r.bg_grad.stops[1].frac = 255;
    lv_draw_rect(dc, &r, &a);
}

static void poly_opa(const lv_point_t *in, int n, lv_color_t color, lv_opa_t opa)
{
    lv_point_t p[8];
    for (int i = 0; i < n && i < 8; i++) {
        p[i].x = TX(in[i].x), p[i].y = TY(in[i].y);
    }
    int x1 = p[0].x, x2 = p[0].x, y1 = p[0].y, y2 = p[0].y;
    for (int i = 1; i < n; i++) {
        x1 = LV_MIN(x1, p[i].x), x2 = LV_MAX(x2, p[i].x);
        y1 = LV_MIN(y1, p[i].y), y2 = LV_MAX(y2, p[i].y);
    }
    if (off_strip(x1, y1, x2, y2)) {
        return;
    }
    lv_draw_rect_dsc_t r;
    lv_draw_rect_dsc_init(&r);
    r.bg_color = color;
    r.bg_opa = opa;
    lv_draw_polygon(dc, &r, p, n);
}

static void poly(const lv_point_t *p, int n, lv_color_t color)
{
    poly_opa(p, n, color, LV_OPA_COVER);
}

static void tri(int x1, int y1, int x2, int y2, int x3, int y3, lv_color_t color)
{
    lv_point_t p[3] = { { x1, y1 }, { x2, y2 }, { x3, y3 } };
    poly(p, 3, color);
}

static void quad(int x1, int y1, int x2, int y2, int x3, int y3, int x4, int y4, lv_color_t color)
{
    lv_point_t p[4] = { { x1, y1 }, { x2, y2 }, { x3, y3 }, { x4, y4 } };
    poly(p, 4, color);
}

static void line(int x1, int y1, int x2, int y2, int width, lv_color_t color)
{
    x1 = TX(x1), y1 = TY(y1), x2 = TX(x2), y2 = TY(y2), width = TS(width);
    if (off_strip(LV_MIN(x1, x2) - width, LV_MIN(y1, y2) - width, LV_MAX(x1, x2) + width, LV_MAX(y1, y2) + width)) {
        return;
    }
    lv_draw_line_dsc_t d;
    lv_draw_line_dsc_init(&d);
    d.color = color;
    d.width = width;
    d.round_start = d.round_end = 1;
    lv_point_t a = { x1, y1 }, b = { x2, y2 };
    lv_draw_line(dc, &d, &a, &b);
}

static uint32_t hash(uint32_t n)
{
    n ^= n >> 16;
    n *= 0x7feb352d;
    n ^= n >> 15;
    n *= 0x846ca68b;
    n ^= n >> 16;
    return n;
}

/* ---------- Light: the time of day tints everything ---------- */

typedef struct {
    int minute;
    uint32_t sky_top, sky_low, sea_top, sea_low;
    int dark;  // 0 to 255, how much things fade toward the night blue
    int warm;  // 0 to 255, how much they glow orange
} light_t;

static const light_t lights[] = {
    { 0,    0x070B1C, 0x16213F, 0x0D1730, 0x050A16, 175, 0 },
    { 300,  0x070B1C, 0x16213F, 0x0D1730, 0x050A16, 175, 0 },
    { 375,  0x3E5A8C, 0xF4A582, 0x37577E, 0x1A3150, 70, 120 },
    { 480,  0x5DA9E9, 0xCDEBFA, 0x3B8FC6, 0x1D5A86, 0, 20 },
    { 1020, 0x4A9FE0, 0xC4E6F8, 0x3389C2, 0x1B5480, 0, 0 },
    { 1140, 0x3A3F7E, 0xF5925E, 0x3E4F80, 0x1D2649, 55, 160 },
    { 1230, 0x111A3A, 0x3B3466, 0x172344, 0x0A1228, 150, 30 },
    { 1440, 0x070B1C, 0x16213F, 0x0D1730, 0x050A16, 175, 0 },
};

static light_t now;
static const lv_color_t NIGHT_TINT = LV_COLOR_MAKE(0x10, 0x18, 0x38);
static const lv_color_t WARM_TINT = LV_COLOR_MAKE(0xFF, 0x8A, 0x3D);

static uint32_t mix_hex(uint32_t a, uint32_t b, int t)  // t of 255 toward b
{
    uint32_t out = 0;
    for (int shift = 0; shift <= 16; shift += 8) {
        int ca = (a >> shift) & 0xFF, cb = (b >> shift) & 0xFF;
        out |= (uint32_t)(ca + (cb - ca) * t / 255) << shift;
    }
    return out;
}

static void set_light(int minute)
{
    int i = 0;
    while (lights[i + 1].minute < minute) {
        i++;
    }
    const light_t *a = &lights[i], *b = &lights[i + 1];
    int t = 255 * (minute - a->minute) / (b->minute - a->minute);
    now.sky_top = mix_hex(a->sky_top, b->sky_top, t);
    now.sky_low = mix_hex(a->sky_low, b->sky_low, t);
    now.sea_top = mix_hex(a->sea_top, b->sea_top, t);
    now.sea_low = mix_hex(a->sea_low, b->sea_low, t);
    now.dark = a->dark + (b->dark - a->dark) * t / 255;
    now.warm = a->warm + (b->warm - a->warm) * t / 255;
}

// A colour as it looks in this light.
static lv_color_t lit(uint32_t hex)
{
    lv_color_t c = lv_color_hex(hex);
    c = lv_color_mix(WARM_TINT, c, now.warm / 3);
    return lv_color_mix(NIGHT_TINT, c, now.dark);
}

// Something that gives its own light, such as a lamp or a lit window.
static lv_color_t glow(uint32_t hex)
{
    return lv_color_hex(hex);
}

static bool is_night(void)
{
    return now.dark > 90;
}

/* ---------- Sky and sea ---------- */

static void draw_sky(const isle_t *s)
{
    vgrad(0, 0, W, HZ, lv_color_hex(now.sky_top), lv_color_hex(now.sky_low));
    if (now.dark > 60) {
        lv_opa_t opa = (lv_opa_t)LV_MIN(255, (now.dark - 60) * 2);
        for (int i = 0; i < 46; i++) {
            uint32_t r = hash(i + 77 * s->seed + 1000);
            int x = r % W, y = 8 + (r >> 10) % (HZ - 50);
            int size = (r >> 20) % 5 == 0 ? 3 : 2;
            rect_opa(x, y, size, size, 1, lv_color_white(), opa);
        }
    }
    // The sun crosses from left to right between 6 am and 8 pm, the moon at night.
    int m = s->minute;
    bool sun = m > 330 && m < 1230;
    float f = sun ? (m - 330) / 900.0f : ((m + 1440 - 1230) % 1440) / 540.0f;
    if (f >= 0 && f <= 1) {
        int x = sun ? 40 + (int)(f * 330) : 230 + (int)(f * 150);
        int y = HZ - (int)(sinf(f * 3.14159f) * (sun ? 185 : 150)) + 10;
        if (sun) {
            uint32_t color = mix_hex(0xFFF3B0, 0xFF9E57, now.warm);
            ell(x, y, 30, 30, lv_color_mix(lv_color_hex(color), lv_color_hex(now.sky_low), 70));
            ell(x, y, 22, 22, lv_color_hex(color));
        } else {
            ell(x, y, 17, 17, lv_color_hex(0xF2F0E6));
            ell(x + 7, y - 4, 15, 15, lv_color_hex(now.sky_top));  // a crescent
        }
    }
    // Clouds, white by day, pink at dusk, grey at night.
    static const int clouds[][3] = { { 60, 70, 34 }, { 250, 46, 26 }, { 330, 120, 30 } };
    for (int i = 0; i < 3; i++) {
        int x = (int)(clouds[i][0] + s->cloud_shift * (1 + i * 0.3f)) % (W + 120) - 60, y = clouds[i][1], r = clouds[i][2];
        lv_color_t c = lit(0xFFFFFF);
        if (now.warm > 60) {
            c = lv_color_mix(lv_color_hex(0xFFB4A2), c, now.warm - 40);
        }
        ell(x, y, r, r * 6 / 10, c);
        ell(x - r * 8 / 10, y + r / 5, r * 7 / 10, r * 4 / 10, c);
        ell(x + r * 9 / 10, y + r / 6, r * 8 / 10, r * 45 / 100, c);
    }
}

static void draw_sea(const isle_t *s)
{
    vgrad(0, HZ, W, W - HZ, lv_color_hex(now.sea_top), lv_color_hex(now.sea_low));
    // A far shore on the horizon, for depth.
    lv_color_t far = lv_color_mix(lv_color_hex(now.sky_low), lit(0x5F7E9C), 140);
    ell(360, HZ + 2, 70, 9, far);
    ell(400, HZ + 1, 50, 13, far);
    rect(290, HZ, 122, 3, 0, far);
    // Little waves, smaller toward the horizon.
    lv_color_t crest = lv_color_mix(lv_color_hex(0xFFFFFF), lv_color_hex(now.sea_top), is_night() ? 40 : 90);
    for (int i = 0; i < 70; i++) {
        uint32_t r = hash(i + 31 * s->seed);
        float depth = (float)((r >> 8) % 1000) / 1000.0f;
        int y = HZ + 6 + (int)(depth * depth * 170);
        int len = 6 + (int)(depth * 18), x = (int)(r % (W + 40)) - 20;
        rect(x, y, len, depth > 0.5f ? 2 : 1, 1, crest);
    }
    // The sun or the lamp on the water.
    int m = s->minute;
    if (m > 360 && m < 1200 && now.warm > 40) {
        float f = (m - 330) / 900.0f;
        int x = 40 + (int)(f * 330);
        for (int i = 0; i < 9; i++) {
            int y = HZ + 4 + i * 9, w = 10 + i * 4 - (int)(hash(i + m) % 6);
            rect_opa(x - w / 2, y, w, 2, 1, glow(0xFFC37A), (lv_opa_t)(200 - i * 18));
        }
    }
}

/* ---------- The island ---------- */

static void draw_island(const isle_t *s)
{
    // Rocks in layers, darker at the waterline.
    ell(170, 268, 132, 26, lit(0x4A4E57));
    ell(150, 258, 112, 20, lit(0x6B6F78));
    ell(200, 256, 90, 16, lit(0x7C8089));
    ell(96, 262, 40, 14, lit(0x5D616B));
    ell(262, 266, 30, 10, lit(0x5D616B));
    // Grass on top.
    ell(140, 250, 84, 9, lit(s->winter ? 0xF2F5F8 : 0x6DA544));
    ell(212, 251, 46, 7, lit(s->winter ? 0xFFFFFF : 0x7CB451));
    // Foam where the sea meets the rock.
    lv_color_t foam = lv_color_mix(lv_color_white(), lv_color_hex(now.sea_top), is_night() ? 60 : 150);
    for (int i = 0; i < 7; i++) {
        uint32_t r = hash(i + 500 + s->seed);
        rect(48 + i * 36 + (int)(r % 10), 283 + (int)((r >> 8) % 4), 14 + (int)((r >> 12) % 10), 2, 1, foam);
    }
    // A few rocks in the water.
    ell(58, 290, 9, 5, lit(0x4A4E57));
    ell(312, 292, 7, 4, lit(0x4A4E57));
}

static void draw_lighthouse(const isle_t *s)
{
    const int base = ROCK_TOP + 2, top = 150, x = LIGHT_X;
    lv_color_t white = lit(0xF4F1EA), red = lit(0xC8382D), shade = lit(0xD9D3C7);
    // A tapered tower, with a shaded right side.
    quad(x - 22, base, x - 14, top, x + 14, top, x + 22, base, white);
    quad(x + 6, base, x + 4, top, x + 14, top, x + 22, base, shade);
    for (int b = 0; b < 2; b++) {
        int y1 = top + 24 + b * 40, y2 = y1 + 16;
        int w1 = 14 + 8 * (y1 - top) / (base - top), w2 = 14 + 8 * (y2 - top) / (base - top);
        quad(x - w1, y1, x - w2, y2, x + w2, y2, x + w1, y1, red);
    }
    // The door and a window.
    rect(x - 6, base - 18, 12, 18, 5, lit(0x5A3A26));
    rect(x - 3, top + 52, 6, 9, 3, is_night() ? glow(0xFFD36B) : lit(0x2F3B4C));
    // The gallery, the lamp room and the roof.
    rect(x - 22, top - 6, 44, 6, 1, lit(0x2B2F36));
    for (int i = -18; i <= 18; i += 6) {
        rect(x + i, top - 14, 2, 8, 0, lit(0x2B2F36));
    }
    rect(x - 22, top - 15, 44, 2, 0, lit(0x2B2F36));
    bool on = is_night() || now.warm > 120;
    rect(x - 12, LAMP_Y - 10, 24, 22, 2, on ? glow(0xFFE48A) : lit(0x9CC7DA));
    rect(x - 2, LAMP_Y - 10, 4, 22, 0, lit(0x2B2F36));
    tri(x - 16, LAMP_Y - 10, x, LAMP_Y - 26, x + 16, LAMP_Y - 10, red);
    ell(x, LAMP_Y - 27, 3, 3, lit(0x2B2F36));
}

// The beam, drawn last so it lies over the sky.
static void draw_beam(const isle_t *s)
{
    if (!is_night() && now.warm < 120) {
        return;
    }
    lv_opa_t opa = is_night() ? 55 : 25;
    lv_color_t c = glow(0xFFF2B0);
    lv_point_t left[3] = { { LIGHT_X - 6, LAMP_Y }, { -60, LAMP_Y - 40 }, { -60, LAMP_Y + 34 } };
    lv_point_t right[3] = { { LIGHT_X + 6, LAMP_Y }, { W + 60, LAMP_Y - 22 }, { W + 60, LAMP_Y + 16 } };
    poly_opa(left, 3, c, opa);
    poly_opa(right, 3, c, opa / 2);
    rect_opa(LIGHT_X - 26, LAMP_Y - 24, 52, 48, LV_RADIUS_CIRCLE, c, 60);
}

static void draw_cottage(const isle_t *s)
{
    const int x = 186, y = ROCK_TOP + 2, w = 48, h = 28;
    rect(x + 32, y - h - 18, 7, 16, 0, lit(0x8A5A44));  // chimney
    if (s->smoke) {
        for (int i = 0; i < 4; i++) {
            lv_opa_t o = (lv_opa_t)(170 - i * 35);
            rect_opa(x + 33 + i * 5, y - h - 26 - i * 10, 8 + i * 3, 7 + i * 2, LV_RADIUS_CIRCLE, lit(0xDDE3E8), o);
        }
    }
    rect(x, y - h, w, h, 0, lit(0xE9DFC9));
    rect(x + w - 10, y - h, 10, h, 0, lit(0xD6CBB2));
    tri(x - 5, y - h, x + w / 2, y - h - 22, x + w + 5, y - h, lit(0xB5462F));
    if (s->winter) {
        tri(x + 2, y - h - 4, x + w / 2, y - h - 22, x + w - 2, y - h - 4, lit(0xFFFFFF));
        rect(x + 31, y - h - 21, 9, 4, 2, lit(0xFFFFFF));
    }
    rect(x + 6, y - 18, 11, 18, 2, lit(0x2F5D7C));  // door
    rect(x + 25, y - 21, 12, 10, 1, is_night() || now.warm > 100 ? glow(0xFFC85A) : lit(0x3B4A5C));
    rect(x + 30, y - 21, 2, 10, 0, lit(0xE9DFC9));
    if (s->winter) {
        ell(x + 11, y - 22, 5, 5, lit(0x2E7D32));  // a wreath
        ell(x + 11, y - 22, 2, 2, lit(0x2F5D7C));
    }
}

static void draw_tree(void)
{
    const int x = 252, y = ROCK_TOP + 1;
    rect(x - 2, y - 6, 4, 6, 0, lit(0x6D4C41));
    tri(x - 13, y - 6, x, y - 24, x + 13, y - 6, lit(0x2E7D32));
    tri(x - 10, y - 16, x, y - 34, x + 10, y - 16, lit(0x388E3C));
    static const uint32_t bulbs[] = { 0xFF5252, 0xFFD740, 0x40C4FF, 0x69F0AE, 0xFF80AB };
    static const int at[][2] = { { -6, -10 }, { 5, -13 }, { -3, -20 }, { 4, -24 }, { 0, -30 }, { 8, -8 } };
    for (int i = 0; i < 6; i++) {
        ell(x + at[i][0], y + at[i][1], 2, 2, glow(bulbs[i % 5]));
    }
    ell(x, y - 35, 3, 3, glow(0xFFE57F));
}

static void draw_dock(void)
{
    lv_color_t post = lit(0x5D4037), plank = lit(0x8D6E63), edge = lit(0x6D4C41);
    for (int x = DOCK_X1 + 8; x <= DOCK_X2; x += 22) {
        rect(x, DOCK_Y, 5, 26, 1, post);
    }
    rect(DOCK_X1 - 8, DOCK_Y, DOCK_X2 - DOCK_X1 + 14, 6, 1, plank);
    rect(DOCK_X1 - 8, DOCK_Y + 6, DOCK_X2 - DOCK_X1 + 14, 2, 0, edge);
    for (int x = DOCK_X1; x < DOCK_X2; x += 9) {
        rect(x, DOCK_Y, 1, 6, 0, edge);
    }
    rect(DOCK_X2 - 3, DOCK_Y - 10, 5, 10, 1, post);  // a mooring post
}

static void draw_rowboat(void)
{
    const int x = 300, y = DOCK_Y + 24;
    quad(x - 22, y - 7, x + 22, y - 7, x + 15, y + 3, x - 15, y + 3, lit(0x2E6B8F));
    rect(x - 22, y - 9, 44, 3, 1, lit(0xE8E2D0));
    line(x + 20, y - 8, DOCK_X2 - 1, DOCK_Y + 2, 1, lit(0xCFC3A8));  // the rope
}

static void draw_bottle(void)
{
    const int x = 80, y = 280;
    quad(x - 9, y - 3, x + 6, y - 7, x + 8, y - 1, x - 7, y + 3, lit(0x4CAF7A));
    rect(x + 6, y - 7, 6, 4, 1, lit(0x4CAF7A));
    rect(x + 11, y - 7, 3, 4, 1, lit(0xA1887F));
    quad(x - 5, y - 2, x + 3, y - 4, x + 4, y - 1, x - 4, y + 1, lit(0xFFF8E1));
}

static void draw_fish(const isle_t *s)
{
    if (s->fish_x <= 0) {
        return;
    }
    int x0 = (int)s->fish_x, y0 = 330, p = s->fish_phase;
    lv_color_t splash = lv_color_mix(lv_color_white(), lv_color_hex(now.sea_top), 160);
    if (p <= 1 || p >= 7) {
        ring(x0 + (p >= 7 ? 24 : 0), y0, 12 + p % 7 * 3, 4, 2, splash, 200);
        return;
    }
    // Up and over in an arc, head first.
    float f = (p - 1) / 5.0f;
    int x = x0 + (int)(f * 24), y = y0 - (int)(sinf(f * 3.14159f) * 30);
    int dir = f < 0.5f ? -1 : 1;
    lv_color_t body = lit(0x90A4AE), belly = lit(0xCFD8DC);
    ell(x, y, 7, 4, body);
    ell(x, y + 1, 5, 2, belly);
    tri(x - 6, y, x - 12, y - 5 * dir - 2, x - 12, y + 5 * dir - 2, body);
    rect(x + 3, y - 2, 2, 2, 1, lv_color_black());
    for (int i = 0; i < 3; i++) {
        rect(x0 - 4 + i * 6, y0 - 10 - (int)(hash(i + p) % 8), 2, 2, 1, splash);
    }
}

static void draw_whale(const isle_t *s)
{
    if (s->whale_x <= 0) {
        return;
    }
    int x = (int)s->whale_x, y = 330;
    lv_color_t c = lit(0x37474F);
    ell(x - 24, y + 3, 30, 5, lv_color_mix(c, lv_color_hex(now.sea_top), 120));  // the back under water
    quad(x - 3, y, x + 3, y, x + 2, y - 20, x - 2, y - 20, c);
    tri(x, y - 18, x - 22, y - 32, x - 8, y - 16, c);
    tri(x, y - 18, x + 22, y - 32, x + 8, y - 16, c);
    lv_color_t foam = lv_color_mix(lv_color_white(), lv_color_hex(now.sea_top), 180);
    rect(x - 16, y, 32, 3, 1, foam);
}

/* ---------- Characters ---------- */

#define S(v) ((v) * sc)

void isle_draw_keeper(lv_draw_ctx_t *ctx, int x, int y, keeper_pose_t pose, int facing, int scale)
{
    if (pose == KEEPER_NONE) {
        return;
    }
    dc = ctx;
    sc = scale;
    int f = facing < 0 ? -1 : 1;
    lv_color_t coat = lit(0xF2B705), coat_dark = lit(0xC99300), trousers = lit(0x2C3E50), boot = lit(0x1B1B1B);
    lv_color_t skin = lit(0xF0C29B), beard = lit(0xEDEDED), cap = lit(0x1F3A5F);
    bool sitting = pose == KEEPER_SIT;
    int hip = sitting ? y : y - S(13);  // sitting on the edge: the hip is at the planks
    // Legs
    if (sitting) {
        rect(x - S(4), hip - S(2), S(10), S(5), S(2), trousers);  // thighs, forward
        rect(x + f * S(4) - S(2), hip, S(5), S(11), S(2), trousers);  // shins, down over the edge
        rect(x + f * S(4) - S(2), hip + S(10), S(6), S(3), S(1), boot);
    } else {
        rect(x - S(5), hip, S(4), S(12), S(1), trousers);
        rect(x + S(1), hip, S(4), S(12), S(1), trousers);
        rect(x - S(6) + (f > 0 ? S(1) : 0), y - S(3), S(6), S(3), S(1), boot);
        rect(x + (f > 0 ? S(1) : 0), y - S(3), S(6), S(3), S(1), boot);
    }
    // Body: an oilskin coat.
    int top = hip - S(16);
    rect(x - S(7), top, S(14), S(18), S(4), coat);
    rect(x - S(1), top + S(3), S(2), S(13), 0, coat_dark);
    // Head: face, beard and cap.
    int hx = x + f * S(1), hy = top - S(6);
    ell(hx, hy, S(6), S(6), skin);
    ell(hx - f * S(1), hy + S(3), S(6), S(4), beard);
    rect(hx - S(6), hy - S(8), S(12), S(5), S(2), cap);
    rect(f > 0 ? hx : hx - S(9), hy - S(4), S(9), S(2), S(1), cap);  // the peak
    rect(hx + f * S(3) - S(1), hy - S(1), S(2), S(2), 0, lit(0x222222));  // an eye
    // Arms and what they hold.
    int sx = x + f * S(5), sy = top + S(4);  // the front shoulder
    int bx = x - f * S(5);                    // the back shoulder
    lv_color_t sleeve = coat_dark;
    switch (pose) {
    case KEEPER_WAVE:
        line(bx, sy, bx - f * S(3), sy + S(12), S(4), sleeve);
        line(sx, sy, sx + f * S(6), sy - S(13), S(4), sleeve);
        ell(sx + f * S(7), sy - S(15), S(3), S(3), skin);
        break;
    case KEEPER_FISH: {
        int hx2 = sx + f * S(9), hy2 = sy + S(6);
        line(bx, sy, hx2 - f * S(2), hy2, S(4), sleeve);
        line(sx, sy, hx2, hy2 - S(1), S(4), sleeve);
        int tipx = hx2 + f * S(34), tipy = hy2 - S(30);
        line(hx2 - f * S(4), hy2 + S(3), tipx, tipy, S(2), lit(0x6D4C41));
        line(tipx, tipy, tipx + f * S(6), tipy + S(56), 1, lit(0xD0D0D0));
        ell(tipx + f * S(6), tipy + S(56), S(2), S(2), lit(0xE53935));
        ell(hx2, hy2, S(2) + 1, S(2) + 1, skin);
        break;
    }
    case KEEPER_SIT:
        line(bx, sy, bx - f * S(2), hip - S(1), S(4), sleeve);
        line(sx, sy, sx + f * S(4), hip - S(2), S(4), sleeve);
        break;
    case KEEPER_READ:
        line(bx, sy, x + f * S(9), sy + S(5), S(4), sleeve);
        line(sx, sy, x + f * S(11), sy + S(6), S(4), sleeve);
        quad(x + f * S(7), sy - S(4), x + f * S(17), sy - S(6), x + f * S(18), sy + S(8), x + f * S(8), sy + S(9), lit(0xFFF8E1));
        line(x + f * S(9), sy, x + f * S(15), sy - S(1), 1, lit(0x8D8D8D));
        line(x + f * S(9), sy + S(3), x + f * S(15), sy + S(2), 1, lit(0x8D8D8D));
        break;
    case KEEPER_LANTERN: {
        line(bx, sy, bx - f * S(2), sy + S(12), S(4), sleeve);
        line(sx, sy, sx + f * S(5), sy + S(10), S(4), sleeve);
        int lx = sx + f * S(6), ly = sy + S(15);
        rect_opa(lx - S(14), ly - S(12), S(28), S(28), LV_RADIUS_CIRCLE, glow(0xFFD54F), 70);
        line(lx, sy + S(11), lx, ly - S(4), 1, lit(0x424242));
        rect(lx - S(4), ly - S(4), S(8), S(9), S(1), glow(0xFFE082));
        rect(lx - S(4), ly - S(5), S(8), S(2), 0, lit(0x424242));
        rect(lx - S(4), ly + S(5), S(8), S(2), 0, lit(0x424242));
        break;
    }
    case KEEPER_SWEEP:
        line(bx, sy, x + f * S(6), sy + S(10), S(4), sleeve);
        line(sx, sy, x + f * S(9), sy + S(4), S(4), sleeve);
        line(x + f * S(3), sy - S(6), x + f * S(16), y - S(2), S(2), lit(0x8D6E63));
        quad(x + f * S(12), y - S(3), x + f * S(22), y - S(3), x + f * S(23), y, x + f * S(11), y, lit(0xD7B46A));
        break;
    default:  // standing
        line(bx, sy, bx - f * S(2), sy + S(13), S(4), sleeve);
        line(sx, sy, sx + f * S(2), sy + S(13), S(4), sleeve);
        break;
    }
    sc = 1;
}

void isle_draw_gull(lv_draw_ctx_t *ctx, const isle_gull_t *g, int scale)
{
    dc = ctx;
    sc = scale;
    int x = (int)g->x, y = (int)g->y, f = g->facing < 0 ? -1 : 1;
    lv_color_t white = lit(0xFAFAFA), grey = lit(0x9EA7B0), dark = lit(0x37474F), beak = lit(0xF9A825);
    if (g->flying) {
        int lift = g->flap == 0 ? -S(7) : (g->flap == 1 ? 0 : S(5));
        line(x - S(12), y + lift, x - S(3), y - S(1), S(2), grey);
        line(x + S(12), y + lift, x + S(3), y - S(1), S(2), grey);
        line(x - S(12), y + lift, x - S(15), y + lift + S(2), S(2), dark);
        line(x + S(12), y + lift, x + S(15), y + lift + S(2), S(2), dark);
        ell(x, y, S(5), S(2) + 1, white);
        ell(x + f * S(5), y - S(1), S(2), S(2), white);
        rect(x + f * S(7) - (f < 0 ? S(2) : 0), y - S(1), S(3), S(1) + 1, 0, beak);
    } else {
        rect(x - S(2), y - S(3), 1 + S(1) / 2 + 1, S(3), 0, beak);  // legs
        rect(x + S(1), y - S(3), 1 + S(1) / 2 + 1, S(3), 0, beak);
        ell(x, y - S(7), S(7), S(4), white);
        ell(x - f * S(1), y - S(8), S(6), S(3), grey);
        tri(x - f * S(5), y - S(9), x - f * S(11), y - S(6), x - f * S(5), y - S(5), dark);
        ell(x + f * S(5), y - S(12), S(3), S(3), white);
        rect(x + f * S(6) - 1, y - S(13), 2, 2, 0, lv_color_black());
        tri(x + f * S(7), y - S(13), x + f * S(12), y - S(12), x + f * S(7), y - S(11), beak);
    }
    sc = 1;
}

void isle_draw_boat(lv_draw_ctx_t *ctx, boat_kind_t kind, int x, int y, int scale)
{
    dc = ctx;
    sc = scale;
    switch (kind) {
    case BOAT_SAIL:
        quad(x - S(16), y - S(5), x + S(16), y - S(5), x + S(11), y + S(2), x - S(11), y + S(2), lit(0x8D3B2F));
        rect(x - S(1), y - S(32), S(2), S(27), 0, lit(0x5D4037));
        tri(x + S(2), y - S(30), x + S(2), y - S(7), x + S(15), y - S(7), lit(0xFFFDF5));
        tri(x - S(2), y - S(26), x - S(2), y - S(7), x - S(12), y - S(7), lit(0xECE6D8));
        break;
    case BOAT_FISHING:
        quad(x - S(22), y - S(7), x + S(24), y - S(9), x + S(17), y + S(2), x - S(18), y + S(2), lit(0xB23A3A));
        rect(x - S(22), y - S(4), S(42), S(2), 0, lit(0xF5F5F5));
        rect(x - S(6), y - S(19), S(15), S(12), S(1), lit(0xF5F5F5));
        rect(x - S(3), y - S(16), S(4), S(4), 0, is_night() ? glow(0xFFD36B) : lit(0x546E7A));
        rect(x + S(3), y - S(16), S(4), S(4), 0, is_night() ? glow(0xFFD36B) : lit(0x546E7A));
        rect(x - S(16), y - S(28), S(2), S(22), 0, lit(0x455A64));
        line(x - S(15), y - S(27), x + S(20), y - S(9), 1, lit(0x90A4AE));
        if (is_night()) {
            ell(x - S(15), y - S(29), S(2), S(2), glow(0x69F0AE));
        }
        break;
    case BOAT_FERRY:
        rect(x - S(14), y - S(3), S(28), S(3), S(1), lit(0x37474F));
        rect(x - S(9), y - S(6), S(18), S(3), 0, lit(0xECEFF1));
        rect(x + S(2), y - S(9), S(3), S(3), 0, lit(0xC62828));
        break;
    default:
        break;
    }
    sc = 1;
}

/* ---------- The whole scene ---------- */

void isle_init(isle_t *s)
{
    memset(s, 0, sizeof(*s));
    s->minute = 12 * 60;
    s->pose = KEEPER_STAND;
    s->keeper_x = 172;
    s->keeper_y = ROCK_TOP + 2;
    s->keeper_facing = 1;
}

void isle_draw(lv_draw_ctx_t *ctx, const isle_t *s)
{
    dc = ctx;
    set_view(s->zoom);
    set_light(s->minute);
    draw_sky(s);
    draw_sea(s);
    if (s->boat == BOAT_FERRY) {
        isle_draw_boat(ctx, BOAT_FERRY, (int)s->boat_x, HZ + 2, 1);
    }
    for (int i = 0; i < s->gull_count; i++) {
        if (s->gulls[i].flying && s->gulls[i].y < HZ) {
            isle_draw_gull(ctx, &s->gulls[i], 1);
        }
    }
    draw_whale(s);
    if (s->boat == BOAT_SAIL || s->boat == BOAT_FISHING) {
        isle_draw_boat(ctx, s->boat, (int)s->boat_x, 268, s->boat == BOAT_SAIL ? 1 : 1);
    }
    draw_island(s);
    draw_dock();
    draw_rowboat();
    draw_cottage(s);
    draw_lighthouse(s);
    if (s->winter) {
        draw_tree();
    }
    if (s->bottle) {
        draw_bottle();
    }
    draw_fish(s);
    for (int i = 0; i < s->gull_count; i++) {
        if (!s->gulls[i].flying || s->gulls[i].y >= HZ) {
            isle_draw_gull(ctx, &s->gulls[i], 1);
        }
    }
    isle_draw_keeper(ctx, s->keeper_x, s->keeper_y, s->pose, s->keeper_facing, 1);
    if (s->winter) {
        for (int i = 0; i < 80; i++) {
            uint32_t r = hash(i * 7 + 3 + s->seed * 131);
            int size = 2 + (r >> 20) % 2;
            rect_opa((int)(r % W), (int)((r >> 9) % W), size, size, 1, lv_color_white(), 220);
        }
    }
    dc = ctx;
    draw_beam(s);
    set_view(1);
}
