// Bluetooth: lists the Bluetooth devices heard nearby, strongest first. Turn to
// choose one and click (or tap it) to follow it in a chart of how strong it has
// been, to tell whether you are getting closer. Click or tap to go back. It only
// listens while it is open, and nothing it hears leaves the Watcher.

#include <stdio.h>
#include <string.h>
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "sensecap-watcher.h"
#include "app.h"
#include "apps.h"
#include "bt_scan.h"

#define ROWS        (9)
#define ROW_STEP    (30)    // from one row to the next
#define ROWS_Y      (-4)    // how far the middle row is from the middle of the screen
#define REFRESH_MS  (500)
#define CHART_TOP   (-30)   // dBm at the top of the chart
#define CHART_LOW   (-100)  // and at the bottom
#define QUIET_MS    (3000)  // longer than this without hearing it, and it says so

#define ACCENT      lv_color_hex(0x2F80ED)
#define ROW_BG      lv_color_hex(0x1E2329)
#define FONT_ROW    (&lv_font_montserrat_16)

static bt_list_t *seen;    // a copy, for drawing
static int order[BT_MAX], count, sel;
static uint8_t chosen[6];  // which device is selected, as the order changes
static bool has_chosen, charting, failed;
static lv_obj_t *screen, *list_page, *chart_page;
static lv_obj_t *title, *row_box[ROWS], *row_name[ROWS], *row_id[ROWS], *row_value[ROWS], *empty;
static lv_obj_t *big, *unit, *nearness, *about, *chart, *caption;
static lv_chart_series_t *line;
static lv_timer_t *timer;
static int first_row;      // the device in the top row

static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

static const bt_device_t *device(int i)
{
    return i >= 0 && i < count ? &seen->devices[order[i]] : NULL;
}

static lv_color_t strength_color(int rssi)
{
    return rssi >= -60 ? COLOR_GREEN : rssi >= -75 ? COLOR_AMBER : COLOR_DIM;
}

static lv_obj_t *label(lv_obj_t *parent, const lv_font_t *font, lv_color_t color, int y, int width)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, color, 0);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_width(l, width);
    lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    lv_label_set_text(l, "");
    lv_obj_align(l, LV_ALIGN_TOP_MID, 0, y);
    return l;
}

/* ---------- the list ---------- */

static void draw_list(void)
{
    if (count) {
        lv_label_set_text_fmt(title, "%d%s device%s", count, count == BT_MAX ? "+" : "", count == 1 ? "" : "s");
    } else {
        lv_label_set_text(title, "Bluetooth");
    }
    if (failed) {
        lv_label_set_text(empty, "Bluetooth could not start.\nTry again later.");
    } else {
        lv_label_set_text(empty, count ? "" : "Listening...");
    }
    // The selected one stays in view, as near the top as it can be.
    first_row = LV_CLAMP(0, LV_MIN(first_row, sel), LV_MAX(count - ROWS, 0));
    first_row = sel >= first_row + ROWS ? sel - ROWS + 1 : first_row;
    for (int r = 0; r < ROWS; r++) {
        const bt_device_t *d = device(first_row + r);
        if (d == NULL) {
            lv_obj_add_flag(row_box[r], LV_OBJ_FLAG_HIDDEN);
            continue;
        }
        bool on = first_row + r == sel;
        lv_obj_clear_flag(row_box[r], LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_style_bg_color(row_box[r], on ? COLOR_TEXT : ROW_BG, 0);
        lv_obj_set_style_text_color(row_name[r], on ? lv_color_black() : COLOR_TEXT, 0);
        lv_obj_set_style_text_color(row_value[r], on ? lv_color_black() : strength_color(d->rssi), 0);
        lv_obj_set_style_text_color(row_id[r], on ? lv_color_hex(0x505050) : COLOR_DIM, 0);
        lv_label_set_text(row_name[r], bt_label(d));
        // The end of its address, to tell apart those with the same name.
        lv_label_set_text_fmt(row_id[r], "%02X:%02X", d->addr[1], d->addr[0]);
        lv_label_set_text_fmt(row_value[r], "%d", (int)(d->level + (d->level < 0 ? -0.5f : 0.5f)));
    }
}

/* ---------- the chart ---------- */

static void draw_chart(void)
{
    const bt_device_t *d = device(sel);
    if (d == NULL) {
        return;
    }
    lv_label_set_text(title, bt_label(d));
    char where[48];
    snprintf(where, sizeof(where), "%s%s%02X:%02X:%02X:%02X:%02X:%02X", d->name[0] && d->kind[0] ? d->kind : "",
             d->name[0] && d->kind[0] ? "   " : "", d->addr[5], d->addr[4], d->addr[3], d->addr[2], d->addr[1], d->addr[0]);
    lv_label_set_text(about, where);
    uint32_t quiet = now_ms() - d->last_ms;
    int level = (int)(d->level + (d->level < 0 ? -0.5f : 0.5f));
    if (quiet > QUIET_MS) {
        lv_label_set_text(big, "--");
        lv_label_set_text_fmt(nearness, "Not heard for %d s", (int)(quiet / 1000));
        lv_obj_set_style_text_color(nearness, COLOR_DIM, 0);
    } else {
        lv_label_set_text_fmt(big, "%d", level);
        static const char *const trends[] = { [BT_CLOSER] = ", getting closer", [BT_FURTHER] = ", getting further",
                                              [BT_SAME] = "", [BT_UNSURE] = "" };
        bt_trend_t t = bt_trend(d);
        lv_label_set_text_fmt(nearness, "%s%s", bt_nearness(level), trends[t]);
        lv_obj_set_style_text_color(nearness, t == BT_CLOSER ? COLOR_GREEN : t == BT_FURTHER ? COLOR_AMBER : COLOR_TEXT, 0);
    }
    for (int i = 0; i < BT_SECONDS; i++) {
        int v = d->history[i];
        lv_chart_set_value_by_id(chart, line, i, v == BT_NONE ? LV_CHART_POINT_NONE : LV_CLAMP(CHART_LOW, v, CHART_TOP));
    }
    lv_chart_refresh(chart);
}

/* ---------- both ---------- */

static void show(void)
{
    count = 0;
    if (seen) {
        bt_scan_copy(seen, charting && has_chosen ? chosen : NULL);
        count = bt_list_sorted(seen, order);
    }
    sel = 0;
    for (int i = 0; has_chosen && i < count; i++) {
        if (memcmp(seen->devices[order[i]].addr, chosen, 6) == 0) {
            sel = i;
        }
    }
    if (count) {
        memcpy(chosen, seen->devices[order[sel]].addr, 6);
        has_chosen = true;
    }
    if (charting && count) {
        draw_chart();
    } else {
        charting = false;
        draw_list();
    }
    if (charting) {
        lv_obj_add_flag(list_page, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(chart_page, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_clear_flag(list_page, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(chart_page, LV_OBJ_FLAG_HIDDEN);
    }
}

static void timer_cb(lv_timer_t *t)
{
    show();
}

static void choose(int i)
{
    if (i >= 0 && i < count) {
        sel = i;
        memcpy(chosen, seen->devices[order[i]].addr, 6);
        has_chosen = true;
    }
}

static void toggle(void)
{
    charting = !charting && count > 0;
    show();
}

static void row_tap_cb(lv_event_t *e)
{
    choose(first_row + (int)(intptr_t)lv_event_get_user_data(e));
    toggle();
}

static void chart_tap_cb(lv_event_t *e)
{
    toggle();
}

static lv_obj_t *page(lv_obj_t *parent)
{
    lv_obj_t *p = lv_obj_create(parent);
    lv_obj_remove_style_all(p);
    lv_obj_set_size(p, LV_PCT(100), LV_PCT(100));
    lv_obj_clear_flag(p, LV_OBJ_FLAG_SCROLLABLE);
    return p;
}

static void enter(lv_obj_t *scr)
{
    screen = scr;
    if (seen == NULL) {
        seen = heap_caps_calloc(1, sizeof(bt_list_t), MALLOC_CAP_SPIRAM);
    }
    charting = has_chosen = false;
    sel = first_row = count = 0;

    list_page = page(scr);
    chart_page = page(scr);
    title = label(scr, FONT_TITLE, COLOR_TEXT, 30, 280);

    for (int r = 0; r < ROWS; r++) {
        lv_obj_t *box = lv_obj_create(list_page);
        lv_obj_remove_style_all(box);
        lv_obj_set_size(box, 300, ROW_STEP - 2);
        lv_obj_set_style_bg_opa(box, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(box, 14, 0);
        lv_obj_set_style_pad_hor(box, 14, 0);
        lv_obj_clear_flag(box, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_flag(box, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(box, row_tap_cb, LV_EVENT_SHORT_CLICKED, (void *)(intptr_t)r);
        lv_obj_align(box, LV_ALIGN_CENTER, 0, (r - ROWS / 2) * ROW_STEP + ROWS_Y);
        row_name[r] = lv_label_create(box);
        lv_obj_set_style_text_font(row_name[r], FONT_ROW, 0);
        lv_obj_set_size(row_name[r], 174, lv_font_get_line_height(FONT_ROW));  // one line
        lv_label_set_long_mode(row_name[r], LV_LABEL_LONG_DOT);
        lv_obj_align(row_name[r], LV_ALIGN_LEFT_MID, 0, 0);
        row_id[r] = lv_label_create(box);
        lv_obj_set_style_text_font(row_id[r], LV_FONT_DEFAULT, 0);
        lv_obj_align(row_id[r], LV_ALIGN_RIGHT_MID, -44, 0);
        row_value[r] = lv_label_create(box);
        lv_obj_set_style_text_font(row_value[r], FONT_ROW, 0);
        lv_obj_align(row_value[r], LV_ALIGN_RIGHT_MID, 0, 0);
        row_box[r] = box;
    }
    empty = label(list_page, FONT_BODY, COLOR_DIM, 196, 300);
    lv_obj_t *hint = label(list_page, LV_FONT_DEFAULT, COLOR_DIM, 344, 240);
    lv_obj_set_height(hint, LV_SIZE_CONTENT);
    lv_label_set_text(hint, "Turn to choose, click for a chart\n" EXIT_HINT);

    lv_obj_add_flag(chart_page, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(chart_page, chart_tap_cb, LV_EVENT_SHORT_CLICKED, NULL);
    about = label(chart_page, LV_FONT_DEFAULT, COLOR_DIM, 66, 260);
    big = label(chart_page, &font_48, COLOR_TEXT, 84, 200);
    unit = label(chart_page, LV_FONT_DEFAULT, COLOR_DIM, 146, 260);
    lv_label_set_text(unit, "dBm, stronger is higher");
    nearness = label(chart_page, FONT_BODY, COLOR_TEXT, 166, 320);
    chart = lv_chart_create(chart_page);
    lv_obj_set_size(chart, 320, 120);
    lv_obj_align(chart, LV_ALIGN_TOP_MID, 0, 198);
    lv_chart_set_type(chart, LV_CHART_TYPE_LINE);
    lv_chart_set_point_count(chart, BT_SECONDS);
    lv_chart_set_range(chart, LV_CHART_AXIS_PRIMARY_Y, CHART_LOW, CHART_TOP);
    lv_chart_set_div_line_count(chart, 4, 0);
    lv_obj_set_style_bg_color(chart, lv_color_hex(0x0E1216), 0);
    lv_obj_set_style_bg_opa(chart, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(chart, 0, 0);
    lv_obj_set_style_radius(chart, 12, 0);
    lv_obj_set_style_pad_all(chart, 8, 0);
    lv_obj_set_style_line_color(chart, lv_color_hex(0x262C33), LV_PART_MAIN);
    lv_obj_set_style_line_width(chart, 3, LV_PART_ITEMS);
    lv_obj_set_style_size(chart, 0, LV_PART_INDICATOR);  // no dots on the line
    lv_obj_clear_flag(chart, LV_OBJ_FLAG_CLICKABLE);
    line = lv_chart_add_series(chart, ACCENT, LV_CHART_AXIS_PRIMARY_Y);
    caption = label(chart_page, LV_FONT_DEFAULT, COLOR_DIM, 322, 240);
    lv_label_set_text(caption, "The last 90 seconds");
    lv_obj_t *back = label(chart_page, LV_FONT_DEFAULT, COLOR_DIM, 348, 240);
    lv_obj_set_height(back, LV_SIZE_CONTENT);
    lv_label_set_text(back, "Click for the list\n" EXIT_HINT);

    failed = seen == NULL || !bt_scan_start();
    show();
    timer = lv_timer_create(timer_cb, REFRESH_MS, NULL);
}

static void leave(void)
{
    lv_timer_del(timer);
    bt_scan_stop();
}

static void on_input(input_event_t ev)
{
    if (ev == INPUT_CLICK) {
        toggle();
    } else if ((ev == INPUT_ROTATE_RIGHT || ev == INPUT_ROTATE_LEFT) && !charting) {
        choose(LV_CLAMP(0, sel + (ev == INPUT_ROTATE_RIGHT ? 1 : -1), count - 1));
        draw_list();
    }
}

const app_t app_bluetooth = {
    .name = "Bluetooth",
    .icon = ICON_BLUETOOTH,
    .color = 0x2F80ED,
    .enter = enter,
    .leave = leave,
    .on_input = on_input,
};
