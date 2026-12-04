#include <math.h>
#include "icons.h"

typedef struct {
    icon_t icon;
    lv_color_t color;
    int scale;
} icon_data_t;

static void rect(lv_draw_ctx_t *ctx, lv_color_t c, lv_coord_t x1, lv_coord_t y1, lv_coord_t x2, lv_coord_t y2, lv_coord_t radius)
{
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.bg_color = c;
    d.bg_opa = LV_OPA_COVER;
    d.radius = radius;
    lv_area_t a = { x1, y1, x2, y2 };
    lv_draw_rect(ctx, &d, &a);
}

static void ring(lv_draw_ctx_t *ctx, lv_color_t c, lv_coord_t cx, lv_coord_t cy, lv_coord_t r, lv_coord_t width)
{
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.bg_opa = LV_OPA_TRANSP;
    d.border_color = c;
    d.border_width = width;
    d.border_opa = LV_OPA_COVER;
    d.radius = LV_RADIUS_CIRCLE;
    lv_area_t a = { cx - r, cy - r, cx + r, cy + r };
    lv_draw_rect(ctx, &d, &a);
}

static void triangle(lv_draw_ctx_t *ctx, lv_color_t c, lv_point_t p0, lv_point_t p1, lv_point_t p2)
{
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.bg_color = c;
    d.bg_opa = LV_OPA_COVER;
    lv_point_t pts[3] = { p0, p1, p2 };
    lv_draw_polygon(ctx, &d, pts, 3);
}

void icon_draw(lv_draw_ctx_t *ctx, const lv_area_t *area, icon_t icon, lv_color_t c, int scale)
{
    lv_coord_t full = LV_MIN(lv_area_get_width(area), lv_area_get_height(area));
    lv_coord_t w = full * scale / 100;
    lv_coord_t cx = area->x1 + lv_area_get_width(area) / 2;
    lv_coord_t cy = area->y1 + lv_area_get_height(area) / 2;
    lv_coord_t u = w / 2;  // half size, every shape is laid out in these units

    switch (icon) {
    case ICON_RECORD: {
        lv_coord_t r = u * 60 / 100;
        rect(ctx, c, cx - r, cy - r, cx + r, cy + r, LV_RADIUS_CIRCLE);
        break;
    }
    case ICON_PLAY: {
        lv_coord_t h = u * 70 / 100;
        triangle(ctx, c,
                 (lv_point_t){ cx - h * 3 / 4, cy - h },
                 (lv_point_t){ cx - h * 3 / 4, cy + h },
                 (lv_point_t){ cx + h * 5 / 4, cy });
        break;
    }
    case ICON_CAMERA: {
        lv_coord_t bw = u * 85 / 100, bh = u * 55 / 100;
        lv_coord_t top = cy - bh + u * 8 / 100;
        rect(ctx, c, cx - u * 35 / 100, top - u * 22 / 100, cx + u * 10 / 100, top + 4, u * 8 / 100);  // viewfinder bump
        rect(ctx, c, cx - bw, top, cx + bw, cy + bh, u * 16 / 100);                                    // body
        ring(ctx, lv_color_black(), cx, cy + u * 10 / 100, u * 38 / 100, u * 10 / 100);                // lens rim
        rect(ctx, lv_color_black(), cx + bw - u * 24 / 100, top + u * 12 / 100,
             cx + bw - u * 12 / 100, top + u * 24 / 100, LV_RADIUS_CIRCLE);                              // flash
        break;
    }
    case ICON_PHOTOS: {
        lv_coord_t fw = u * 85 / 100, fh = u * 65 / 100, b = u * 9 / 100;
        rect(ctx, c, cx - fw, cy - fh, cx + fw, cy + fh, u * 12 / 100);                        // frame
        rect(ctx, lv_color_black(), cx - fw + b, cy - fh + b, cx + fw - b, cy + fh - b, u * 6 / 100);  // picture
        lv_coord_t base = cy + fh - b - 1;
        triangle(ctx, c, (lv_point_t){ cx - fw + b, base }, (lv_point_t){ cx - u * 20 / 100, cy - u * 22 / 100 },
                 (lv_point_t){ cx + u * 30 / 100, base });                                    // big mountain
        triangle(ctx, c, (lv_point_t){ cx + u * 5 / 100, base }, (lv_point_t){ cx + u * 40 / 100, cy + u * 5 / 100 },
                 (lv_point_t){ cx + fw - b, base });                                          // small mountain
        lv_coord_t sr = u * 13 / 100;
        rect(ctx, c, cx + u * 42 / 100 - sr, cy - u * 32 / 100 - sr, cx + u * 42 / 100 + sr, cy - u * 32 / 100 + sr,
             LV_RADIUS_CIRCLE);                                                               // sun
        break;
    }
    case ICON_SPEAKER: {
        lv_coord_t left = cx - u * 70 / 100;
        rect(ctx, c, left, cy - u * 22 / 100, left + u * 30 / 100, cy + u * 22 / 100, u * 6 / 100);  // magnet
        triangle(ctx, c, (lv_point_t){ left + u * 20 / 100, cy },
                 (lv_point_t){ left + u * 70 / 100, cy - u * 55 / 100 },
                 (lv_point_t){ left + u * 70 / 100, cy + u * 55 / 100 });                          // cone
        lv_draw_arc_dsc_t arc;
        lv_draw_arc_dsc_init(&arc);
        arc.color = c;
        arc.width = LV_MAX(3, u * 10 / 100);
        arc.rounded = 1;
        lv_point_t o = { left + u * 75 / 100, cy };
        lv_draw_arc(ctx, &arc, &o, u * 35 / 100, 315, 45);  // small wave
        lv_draw_arc(ctx, &arc, &o, u * 65 / 100, 315, 45);  // big wave
        break;
    }
    case ICON_MESSAGE: {
        lv_coord_t bw = u * 80 / 100, bh = u * 55 / 100, top = cy - u * 55 / 100;
        rect(ctx, c, cx - bw, top, cx + bw, top + bh * 2, u * 30 / 100);  // bubble
        triangle(ctx, c, (lv_point_t){ cx - u * 45 / 100, top + bh * 2 - 2 },
                 (lv_point_t){ cx - u * 5 / 100, top + bh * 2 - 2 },
                 (lv_point_t){ cx - u * 55 / 100, top + bh * 2 + u * 35 / 100 });     // tail
        lv_coord_t r = u * 9 / 100, dy = top + bh;
        for (int k = -1; k <= 1; k++) {
            lv_coord_t dx = cx + k * u * 35 / 100;
            rect(ctx, lv_color_black(), dx - r, dy - r, dx + r, dy + r, LV_RADIUS_CIRCLE);  // dots
        }
        break;
    }
    case ICON_GEAR: {
        lv_coord_t ro = u * 62 / 100, ri = u * 22 / 100, tw = u * 16 / 100, tl = u * 82 / 100;
        lv_draw_rect_dsc_t d;
        lv_draw_rect_dsc_init(&d);
        d.bg_color = c;
        d.bg_opa = LV_OPA_COVER;
        for (int k = 0; k < 8; k++) {  // eight teeth, each a small rotated quad
            float a = k * 3.14159265f / 4, ca = cosf(a), sa = sinf(a);
            lv_point_t q[4] = {
                { cx + (lv_coord_t)(ca * ro - sa * tw), cy + (lv_coord_t)(sa * ro + ca * tw) },
                { cx + (lv_coord_t)(ca * tl - sa * tw), cy + (lv_coord_t)(sa * tl + ca * tw) },
                { cx + (lv_coord_t)(ca * tl + sa * tw), cy + (lv_coord_t)(sa * tl - ca * tw) },
                { cx + (lv_coord_t)(ca * ro + sa * tw), cy + (lv_coord_t)(sa * ro - ca * tw) },
            };
            lv_draw_polygon(ctx, &d, q, 4);
        }
        rect(ctx, c, cx - ro, cy - ro, cx + ro, cy + ro, LV_RADIUS_CIRCLE);                      // body
        rect(ctx, lv_color_black(), cx - ri, cy - ri, cx + ri, cy + ri, LV_RADIUS_CIRCLE);      // hole
        break;
    }
    case ICON_RADIO: {
        lv_coord_t bw = u * 85 / 100, top = cy - u * 30 / 100, bot = cy + u * 60 / 100;
        triangle(ctx, c, (lv_point_t){ cx + u * 25 / 100, top + 2 },            // aerial
                 (lv_point_t){ cx + u * 70 / 100, cy - u * 85 / 100 },
                 (lv_point_t){ cx + u * 35 / 100, top + 2 });
        rect(ctx, c, cx - bw, top, cx + bw, bot, u * 16 / 100);                  // body
        lv_coord_t sx = cx - u * 38 / 100, sy = (top + bot) / 2, sr = u * 26 / 100;
        rect(ctx, lv_color_black(), sx - sr, sy - sr, sx + sr, sy + sr, LV_RADIUS_CIRCLE);  // speaker
        rect(ctx, c, sx - sr / 3, sy - sr / 3, sx + sr / 3, sy + sr / 3, LV_RADIUS_CIRCLE);
        lv_coord_t dx = cx + u * 20 / 100;
        rect(ctx, lv_color_black(), dx, top + u * 18 / 100, cx + bw - u * 14 / 100, top + u * 38 / 100, 4);  // dial
        rect(ctx, lv_color_black(), dx, top + u * 52 / 100, dx + u * 18 / 100, top + u * 70 / 100, LV_RADIUS_CIRCLE);  // knobs
        rect(ctx, lv_color_black(), dx + u * 30 / 100, top + u * 52 / 100, dx + u * 48 / 100, top + u * 70 / 100, LV_RADIUS_CIRCLE);
        break;
    }
    case ICON_CLOCK: {
        lv_coord_t r = u * 78 / 100, t = u * 11 / 100, h = u * 5 / 100;
        rect(ctx, c, cx - r, cy - r, cx + r, cy + r, LV_RADIUS_CIRCLE);                                  // rim
        rect(ctx, lv_color_black(), cx - r + t, cy - r + t, cx + r - t, cy + r - t, LV_RADIUS_CIRCLE);  // face
        lv_coord_t in = u * 50 / 100, out = u * 58 / 100, m = u * 3 / 100;
        rect(ctx, c, cx - m, cy - out, cx + m, cy - in, 2);                  // 12, 6, 9 and 3
        rect(ctx, c, cx - m, cy + in, cx + m, cy + out, 2);
        rect(ctx, c, cx - out, cy - m, cx - in, cy + m, 2);
        rect(ctx, c, cx + in, cy - m, cx + out, cy + m, 2);
        rect(ctx, c, cx - h, cy - u * 42 / 100, cx + h, cy + h, h);          // hands
        rect(ctx, c, cx - h, cy - h, cx + u * 32 / 100, cy + h, h);
        break;
    }
    case ICON_DRAW: {
        // A pencil pointing down to the left: body, tip, and the line below.
        lv_point_t body[4] = {
            { cx - u * 30 / 100, cy + u * 4 / 100 }, { cx + u * 42 / 100, cy - u * 68 / 100 },
            { cx + u * 68 / 100, cy - u * 42 / 100 }, { cx - u * 4 / 100, cy + u * 30 / 100 },
        };
        lv_draw_rect_dsc_t d;
        lv_draw_rect_dsc_init(&d);
        d.bg_color = c;
        d.bg_opa = LV_OPA_COVER;
        lv_draw_polygon(ctx, &d, body, 4);
        triangle(ctx, c, (lv_point_t){ cx - u * 36 / 100, cy + u * 12 / 100 },
                 (lv_point_t){ cx - u * 12 / 100, cy + u * 36 / 100 },
                 (lv_point_t){ cx - u * 52 / 100, cy + u * 52 / 100 });
        rect(ctx, c, cx - u * 60 / 100, cy + u * 68 / 100, cx + u * 60 / 100, cy + u * 80 / 100, u * 6 / 100);
        break;
    }
    case ICON_GAMES: {
        lv_coord_t bw = u * 88 / 100, bh = u * 42 / 100;
        rect(ctx, c, cx - bw, cy - bh, cx + bw, cy + bh, bh);                                // body
        rect(ctx, c, cx - bw, cy, cx - bw + u * 46 / 100, cy + u * 66 / 100, u * 22 / 100);   // grips
        rect(ctx, c, cx + bw - u * 46 / 100, cy, cx + bw, cy + u * 66 / 100, u * 22 / 100);
        lv_coord_t px = cx - u * 44 / 100, arm = u * 22 / 100, t = u * 7 / 100;
        rect(ctx, lv_color_black(), px - arm, cy - t, px + arm, cy + t, 3);                  // direction pad
        rect(ctx, lv_color_black(), px - t, cy - arm, px + t, cy + arm, 3);
        lv_coord_t r = u * 10 / 100, bx = cx + u * 46 / 100, off = u * 15 / 100;
        rect(ctx, lv_color_black(), bx - off - r, cy + off - r, bx - off + r, cy + off + r, LV_RADIUS_CIRCLE);  // buttons
        rect(ctx, lv_color_black(), bx + off - r, cy - off - r, bx + off + r, cy - off + r, LV_RADIUS_CIRCLE);
        break;
    }
    case ICON_CAR: {
        lv_coord_t bw = u * 88 / 100, floor = cy + u * 30 / 100;
        rect(ctx, c, cx - u * 48 / 100, cy - u * 44 / 100, cx + u * 42 / 100, cy + u * 10 / 100, u * 22 / 100);  // cabin
        rect(ctx, lv_color_black(), cx - u * 36 / 100, cy - u * 33 / 100, cx - u * 6 / 100, cy - u * 8 / 100, u * 8 / 100);  // windows
        rect(ctx, lv_color_black(), cx + u * 3 / 100, cy - u * 33 / 100, cx + u * 30 / 100, cy - u * 8 / 100, u * 8 / 100);
        rect(ctx, c, cx - bw, cy - u * 10 / 100, cx + bw, floor, u * 16 / 100);                                   // body
        for (int side = -1; side <= 1; side += 2) {
            lv_coord_t wx = cx + side * u * 50 / 100, r = u * 25 / 100;
            rect(ctx, lv_color_black(), wx - r, floor - r, wx + r, floor + r, LV_RADIUS_CIRCLE);                  // wheels
            r = u * 18 / 100;
            rect(ctx, c, wx - r, floor - r, wx + r, floor + r, LV_RADIUS_CIRCLE);
        }
        break;
    }
    case ICON_PAW: {
        rect(ctx, c, cx - u * 38 / 100, cy - u * 2 / 100, cx + u * 38 / 100, cy + u * 62 / 100, u * 32 / 100);  // pad
        for (int side = -1; side <= 1; side += 2) {
            lv_coord_t in = cx + side * u * 20 / 100, out = cx + side * u * 56 / 100, r = u * 13 / 100;
            rect(ctx, c, in - r, cy - u * 64 / 100, in + r, cy - u * 22 / 100, LV_RADIUS_CIRCLE);                // toes
            rect(ctx, c, out - r, cy - u * 34 / 100, out + r, cy + u * 8 / 100, LV_RADIUS_CIRCLE);
        }
        break;
    }
    case ICON_SHEEP: {
        for (int side = -1; side <= 1; side += 2) {  // legs
            lv_coord_t lx = cx - u * 10 / 100 + side * u * 28 / 100, t = u * 7 / 100;
            rect(ctx, c, lx - t, cy + u * 20 / 100, lx + t, cy + u * 66 / 100, u * 4 / 100);
        }
        rect(ctx, c, cx - u * 72 / 100, cy - u * 34 / 100, cx + u * 48 / 100, cy + u * 38 / 100, u * 34 / 100);  // wool
        rect(ctx, c, cx - u * 50 / 100, cy - u * 52 / 100, cx + u * 2 / 100, cy, u * 26 / 100);
        rect(ctx, c, cx - u * 14 / 100, cy - u * 48 / 100, cx + u * 34 / 100, cy, u * 24 / 100);
        rect(ctx, lv_color_black(), cx + u * 26 / 100, cy - u * 38 / 100, cx + u * 82 / 100, cy + u * 22 / 100, u * 24 / 100);
        rect(ctx, c, cx + u * 32 / 100, cy - u * 32 / 100, cx + u * 76 / 100, cy + u * 16 / 100, u * 18 / 100);   // head
        rect(ctx, lv_color_black(), cx + u * 54 / 100, cy - u * 16 / 100, cx + u * 63 / 100, cy - u * 7 / 100, LV_RADIUS_CIRCLE);
        break;
    }
    case ICON_FLOWER: {
        static const int8_t spokes[6][2] = { { 0, -100 }, { 87, -50 }, { 87, 50 }, { 0, 100 }, { -87, 50 }, { -87, -50 } };
        lv_coord_t fy = cy - u * 24 / 100, r = u * 20 / 100;
        rect(ctx, c, cx - u * 4 / 100, fy, cx + u * 4 / 100, cy + u * 86 / 100, 2);                          // stem
        rect(ctx, c, cx + u * 2 / 100, cy + u * 50 / 100, cx + u * 42 / 100, cy + u * 68 / 100, u * 9 / 100);  // leaf
        for (int k = 0; k < 6; k++) {
            lv_coord_t px = cx + spokes[k][0] * (u * 32 / 100) / 100, py = fy + spokes[k][1] * (u * 32 / 100) / 100;
            rect(ctx, c, px - r, py - r, px + r, py + r, LV_RADIUS_CIRCLE);
        }
        r = u * 17 / 100;
        rect(ctx, lv_color_black(), cx - r, fy - r, cx + r, fy + r, LV_RADIUS_CIRCLE);
        break;
    }
    case ICON_TRANSLATE: {
        rect(ctx, c, cx - u * 88 / 100, cy - u * 68 / 100, cx + u * 22 / 100, cy + u * 10 / 100, u * 20 / 100);  // one
        triangle(ctx, c, (lv_point_t){ cx - u * 66 / 100, cy + u * 6 / 100 },
                 (lv_point_t){ cx - u * 34 / 100, cy + u * 6 / 100 },
                 (lv_point_t){ cx - u * 70 / 100, cy + u * 36 / 100 });
        lv_coord_t g = u * 7 / 100;  // a gap round the other
        rect(ctx, lv_color_black(), cx - u * 22 / 100 - g, cy - u * 18 / 100 - g, cx + u * 88 / 100 + g,
             cy + u * 56 / 100 + g, u * 24 / 100);
        rect(ctx, c, cx - u * 22 / 100, cy - u * 18 / 100, cx + u * 88 / 100, cy + u * 56 / 100, u * 20 / 100);
        triangle(ctx, c, (lv_point_t){ cx + u * 34 / 100, cy + u * 52 / 100 },
                 (lv_point_t){ cx + u * 66 / 100, cy + u * 52 / 100 },
                 (lv_point_t){ cx + u * 70 / 100, cy + u * 84 / 100 });
        for (int k = 0; k < 2; k++) {  // lines of text
            rect(ctx, lv_color_black(), cx - u * 66 / 100, cy - u * (48 - k * 22) / 100,
                 cx - u * (k ? 34 : 6) / 100, cy - u * (40 - k * 22) / 100, 3);
            rect(ctx, lv_color_black(), cx, cy + u * (4 + k * 22) / 100, cx + u * (k ? 34 : 64) / 100,
                 cy + u * (12 + k * 22) / 100, 3);
        }
        break;
    }
    case ICON_BOOK: {
        for (int side = -1; side <= 1; side += 2) {  // two pages, a little lower at the outside
            lv_point_t page[4] = {
                { cx + side * u * 4 / 100, cy - u * 48 / 100 }, { cx + side * u * 88 / 100, cy - u * 62 / 100 },
                { cx + side * u * 88 / 100, cy + u * 46 / 100 }, { cx + side * u * 4 / 100, cy + u * 60 / 100 },
            };
            lv_draw_rect_dsc_t d;
            lv_draw_rect_dsc_init(&d);
            d.bg_color = c;
            d.bg_opa = LV_OPA_COVER;
            lv_draw_polygon(ctx, &d, page, 4);
            lv_coord_t x1 = side < 0 ? cx - u * 74 / 100 : cx + u * 20 / 100;
            for (int k = 0; k < 4; k++) {  // lines of text
                lv_coord_t y = cy - u * (34 - k * 20) / 100;
                rect(ctx, lv_color_black(), x1, y, x1 + u * (k == 3 ? 32 : 54) / 100, y + u * 6 / 100, 2);
            }
        }
        break;
    }
    case ICON_GEM: {
        lv_coord_t top = cy - u * 58 / 100, mid = cy - u * 14 / 100, low = cy + u * 72 / 100;
        lv_point_t gem[5] = {
            { cx - u * 50 / 100, top }, { cx + u * 50 / 100, top }, { cx + u * 86 / 100, mid }, { cx, low },
            { cx - u * 86 / 100, mid },
        };
        lv_draw_rect_dsc_t d;
        lv_draw_rect_dsc_init(&d);
        d.bg_color = c;
        d.bg_opa = LV_OPA_COVER;
        lv_draw_polygon(ctx, &d, gem, 5);
        lv_draw_line_dsc_t line;
        lv_draw_line_dsc_init(&line);
        line.color = lv_color_black();
        line.width = LV_MAX(2, u * 6 / 100);
        lv_point_t left = { cx - u * 30 / 100, mid }, right = { cx + u * 30 / 100, mid };
        lv_point_t up = { cx, top };
        lv_draw_line(ctx, &line, &gem[4], &gem[2]);  // where the top meets the bottom
        lv_draw_line(ctx, &line, &gem[0], &left);
        lv_draw_line(ctx, &line, &left, &up);
        lv_draw_line(ctx, &line, &up, &right);
        lv_draw_line(ctx, &line, &right, &gem[1]);
        lv_draw_line(ctx, &line, &left, &gem[3]);
        lv_draw_line(ctx, &line, &right, &gem[3]);
        break;
    }
    case ICON_BLUETOOTH: {
        lv_draw_rect_dsc_t d;
        lv_draw_rect_dsc_init(&d);
        d.bg_color = c;
        d.bg_opa = LV_OPA_COVER;
        d.radius = u * 50 / 100;
        lv_area_t badge = { cx - u * 62 / 100, cy - u * 92 / 100, cx + u * 62 / 100, cy + u * 92 / 100 };
        lv_draw_rect(ctx, &d, &badge);
        lv_draw_line_dsc_t line;
        lv_draw_line_dsc_init(&line);
        line.color = lv_color_black();
        line.width = LV_MAX(2, u * 11 / 100);
        line.round_start = line.round_end = 1;
        lv_coord_t h = u * 60 / 100, w = u * 30 / 100;
        lv_point_t top = { cx, cy - h }, bottom = { cx, cy + h };
        lv_point_t up_right = { cx + w, cy - h / 2 }, down_right = { cx + w, cy + h / 2 };
        lv_point_t up_left = { cx - w, cy - h / 2 }, down_left = { cx - w, cy + h / 2 };
        lv_draw_line(ctx, &line, &top, &bottom);
        lv_draw_line(ctx, &line, &top, &up_right);
        lv_draw_line(ctx, &line, &up_right, &down_left);
        lv_draw_line(ctx, &line, &bottom, &down_right);
        lv_draw_line(ctx, &line, &down_right, &up_left);
        break;
    }
    case ICON_LIGHTHOUSE: {
        lv_draw_rect_dsc_t d;
        lv_draw_rect_dsc_init(&d);
        d.bg_color = c;
        d.bg_opa = LV_OPA_COVER;
        lv_coord_t base = cy + u * 88 / 100, top = cy - u * 30 / 100;
        lv_point_t tower[4] = { { cx - u * 34 / 100, base }, { cx - u * 20 / 100, top },
                                { cx + u * 20 / 100, top }, { cx + u * 34 / 100, base } };
        lv_draw_polygon(ctx, &d, tower, 4);
        for (int b = 0; b < 2; b++) {  // bands
            lv_coord_t y = top + u * (22 + b * 40) / 100;
            rect(ctx, lv_color_black(), cx - u * 40 / 100, y, cx + u * 40 / 100, y + u * 12 / 100, 0);
        }
        rect(ctx, c, cx - u * 30 / 100, top - u * 8 / 100, cx + u * 30 / 100, top, 0);     // gallery
        rect(ctx, c, cx - u * 15 / 100, top - u * 34 / 100, cx + u * 15 / 100, top - u * 8 / 100, 0);  // lamp room
        rect(ctx, lv_color_black(), cx - u * 8 / 100, top - u * 28 / 100, cx + u * 8 / 100, top - u * 14 / 100, 0);
        triangle(ctx, c, (lv_point_t){ cx - u * 22 / 100, top - u * 34 / 100 }, (lv_point_t){ cx, top - u * 54 / 100 },
                 (lv_point_t){ cx + u * 22 / 100, top - u * 34 / 100 });                   // roof
        lv_coord_t ly = top - u * 21 / 100;
        triangle(ctx, c, (lv_point_t){ cx + u * 22 / 100, ly }, (lv_point_t){ cx + u * 90 / 100, ly - u * 26 / 100 },
                 (lv_point_t){ cx + u * 90 / 100, ly + u * 18 / 100 });                    // beams
        triangle(ctx, c, (lv_point_t){ cx - u * 22 / 100, ly }, (lv_point_t){ cx - u * 90 / 100, ly - u * 26 / 100 },
                 (lv_point_t){ cx - u * 90 / 100, ly + u * 18 / 100 });
        break;
    }
    case ICON_STOP:
    default: {
        lv_coord_t s = u * 55 / 100;
        rect(ctx, c, cx - s, cy - s, cx + s, cy + s, u * 18 / 100);
        break;
    }
    }
}

static void icon_obj_draw_cb(lv_event_t *e)
{
    lv_obj_t *obj = lv_event_get_target(e);
    icon_data_t *d = lv_obj_get_user_data(obj);
    lv_area_t a;
    lv_obj_get_coords(obj, &a);
    icon_draw(lv_event_get_draw_ctx(e), &a, d->icon, d->color, d->scale);
}

static void icon_obj_delete_cb(lv_event_t *e)
{
    lv_mem_free(lv_obj_get_user_data(lv_event_get_target(e)));
}

lv_obj_t *icon_obj_create(lv_obj_t *parent, lv_coord_t size, icon_t icon, lv_color_t color)
{
    lv_obj_t *obj = lv_obj_create(parent);
    lv_obj_remove_style_all(obj);
    lv_obj_set_size(obj, size, size);
    lv_obj_clear_flag(obj, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
    icon_data_t *d = lv_mem_alloc(sizeof(icon_data_t));
    *d = (icon_data_t){ icon, color, 100 };
    lv_obj_set_user_data(obj, d);
    lv_obj_add_event_cb(obj, icon_obj_draw_cb, LV_EVENT_DRAW_MAIN, NULL);
    lv_obj_add_event_cb(obj, icon_obj_delete_cb, LV_EVENT_DELETE, NULL);
    return obj;
}

void icon_obj_set(lv_obj_t *obj, icon_t icon, lv_color_t color, int scale)
{
    icon_data_t *d = lv_obj_get_user_data(obj);
    if (d->icon != icon || d->color.full != color.full || d->scale != scale) {
        *d = (icon_data_t){ icon, color, scale };
        lv_obj_invalidate(obj);
    }
}
