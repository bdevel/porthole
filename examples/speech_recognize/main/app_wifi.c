// Wi-Fi, opened from Settings: the networks nearby, strongest first. Turn to
// choose one and click to join it. An open network, or one it already knows,
// is joined straight away. For one with a password, the Watcher opens a
// hotspot and shows a QR code: the phone joins it, a page opens, and the
// password is typed there. Hold on a saved network for a menu: join it now,
// make it the first choice, or forget it.

#include <stdio.h>
#include <string.h>
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "app.h"
#include "apps.h"
#include "menu.h"
#include "net.h"

#define ROWS        (7)
#define ROW_STEP    (32)
#define ROWS_Y      (4)
#define REFRESH_MS  (400)
#define ROW_BG      lv_color_hex(0x1E2329)
#define FONT_ROW    (&lv_font_montserrat_16)
#define QR_SIZE     (150)

typedef enum { PAGE_LIST, PAGE_PHONE, PAGE_JOINING } page_t;

static page_t page;
static net_ap_t *aps;       // the last scan, and "Other network" after it
static int count, sel, first_row;
static char held[33];       // the saved network the hold menu is for
static const char *notice;  // a moment's message under the title
static int64_t notice_until;
static char joining[33];    // the network being joined
static bool offered;        // the menu after a failed join was shown, for this failure
static lv_obj_t *screen;

static const char *const fail_items[] = { "Save for later", "Try again", "Cancel" };
enum { FAIL_SAVE, FAIL_AGAIN, FAIL_CANCEL };
static const char *const saved_items[] = { "Join now", "Make it first choice", "Forget", "Cancel" };
enum { SAVED_JOIN, SAVED_FIRST, SAVED_FORGET, SAVED_CANCEL };
static lv_obj_t *list_page, *phone_page, *join_page;
static lv_obj_t *title, *status, *row_box[ROWS], *row_name[ROWS], *row_tag[ROWS], *row_bars[ROWS], *empty, *hint;
static lv_obj_t *qr, *qr_box, *phone_text, *phone_small, *join_big, *join_text;
static lv_timer_t *timer;

static lv_obj_t *label(lv_obj_t *parent, const lv_font_t *font, lv_color_t color, int y, int width)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, color, 0);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_width(l, width);
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_label_set_text(l, "");
    lv_obj_align(l, LV_ALIGN_TOP_MID, 0, y);
    return l;
}

static lv_obj_t *new_page(lv_obj_t *scr)
{
    lv_obj_t *p = lv_obj_create(scr);
    lv_obj_remove_style_all(p);
    lv_obj_set_size(p, LV_PCT(100), LV_PCT(100));
    lv_obj_clear_flag(p, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(p, LV_OBJ_FLAG_HIDDEN);
    return p;
}

static void say(const char *text)
{
    notice = text;
    notice_until = esp_timer_get_time() + 2500000;
}

static bool is_other(int i)
{
    return i == count;  // the row after the networks
}

static void show_page(page_t p)
{
    page = p;
    lv_obj_add_flag(list_page, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(phone_page, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(join_page, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(p == PAGE_LIST ? list_page : p == PAGE_PHONE ? phone_page : join_page, LV_OBJ_FLAG_HIDDEN);
}

/* ---------- the list ---------- */

static void draw_list(void)
{
    char on[33];
    net_ssid(on, sizeof(on));
    lv_label_set_text(title, "Wi-Fi");
    if (notice && esp_timer_get_time() < notice_until) {
        lv_label_set_text(status, notice);
        lv_obj_set_style_text_color(status, COLOR_AMBER, 0);
    } else if (net_connected()) {
        lv_label_set_text_fmt(status, LV_SYMBOL_OK " %s", on);
        lv_obj_set_style_text_color(status, COLOR_GREEN, 0);
    } else {
        lv_label_set_text(status, on[0] ? "Not connected, still trying" : "Not connected");
        lv_obj_set_style_text_color(status, COLOR_DIM, 0);
    }
    lv_label_set_text(empty, count ? "" : (net_scanning() ? "Looking for networks..." : "No networks found"));
    int rows = count + 1;
    first_row = LV_CLAMP(0, LV_MIN(first_row, sel), LV_MAX(rows - ROWS, 0));
    first_row = sel >= first_row + ROWS ? sel - ROWS + 1 : first_row;
    for (int r = 0; r < ROWS; r++) {
        int i = first_row + r;
        if (i >= rows || (count == 0 && net_scanning())) {
            lv_obj_add_flag(row_box[r], LV_OBJ_FLAG_HIDDEN);
            continue;
        }
        bool chosen = i == sel;
        lv_obj_clear_flag(row_box[r], LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_style_bg_color(row_box[r], chosen ? COLOR_TEXT : ROW_BG, 0);
        lv_color_t text = chosen ? lv_color_black() : COLOR_TEXT, dim = chosen ? lv_color_hex(0x505050) : COLOR_DIM;
        lv_obj_set_style_text_color(row_name[r], text, 0);
        lv_obj_set_style_text_color(row_tag[r], dim, 0);
        if (is_other(i)) {
            lv_label_set_text(row_name[r], "Other network");
            lv_label_set_text(row_tag[r], "");
            lv_label_set_text(row_bars[r], "");
            continue;
        }
        const net_ap_t *a = &aps[i];
        bool here = net_connected() && strcmp(a->ssid, on) == 0;
        lv_label_set_text_fmt(row_name[r], "%s%s", here ? LV_SYMBOL_OK " " : "", a->ssid);
        lv_label_set_text(row_tag[r], a->rank == 0 ? "first" : a->known ? "saved" : (a->locked ? "" : "open"));
        int bars = a->rssi >= -55 ? 4 : a->rssi >= -65 ? 3 : a->rssi >= -75 ? 2 : 1;
        static const char *const shown[] = { "", LV_SYMBOL_BULLET, LV_SYMBOL_BULLET LV_SYMBOL_BULLET,
                                             LV_SYMBOL_BULLET LV_SYMBOL_BULLET LV_SYMBOL_BULLET,
                                             LV_SYMBOL_BULLET LV_SYMBOL_BULLET LV_SYMBOL_BULLET LV_SYMBOL_BULLET };
        lv_label_set_text(row_bars[r], shown[bars]);
        lv_obj_set_style_text_color(row_bars[r], chosen ? lv_color_black() : bars >= 3 ? COLOR_GREEN : bars == 2 ? COLOR_AMBER : COLOR_DIM, 0);
    }
}

/* ---------- joining with a phone, or without ---------- */

static void draw_phone(void)
{
    char hotspot[33], pass[16], chosen[33], message[120];
    net_setup_info(hotspot, sizeof(hotspot), pass, sizeof(pass), chosen, sizeof(chosen));
    net_join_state_t js = net_join_state(message, sizeof(message));
    static char shown_code[80];
    char code[80];
    snprintf(code, sizeof(code), "WIFI:T:WPA;S:%s;P:%s;;", hotspot, pass);
    if (hotspot[0] && strcmp(code, shown_code) != 0) {
        lv_qrcode_update(qr, code, strlen(code));
        strlcpy(shown_code, code, sizeof(shown_code));
    }
    lv_label_set_text(title, chosen[0] ? chosen : "Other network");
    lv_color_t color = COLOR_TEXT;
    if (js == JOIN_TRYING) {
        lv_label_set_text(phone_text, "Joining...");
    } else if (js == JOIN_DONE || js == JOIN_SAVED) {
        lv_label_set_text(phone_text, message);
        color = COLOR_GREEN;
    } else if (js == JOIN_FAILED) {
        lv_label_set_text_fmt(phone_text, "%s Try again on your phone, or save it for later.", message);
        color = COLOR_AMBER;
        if (!offered && net_can_save_last() && !menu_is_open()) {
            offered = true;
            menu_open(screen, "It did not join", fail_items, 3, FAIL_SAVE, -1);
        }
    } else if (net_setup_page_was_seen()) {
        lv_label_set_text(phone_text, "Type the password on your phone.");
    } else if (net_setup_phones() > 0) {
        lv_label_set_text(phone_text, "Your phone joined. If no page opens, go to 192.168.4.1");
    } else {
        lv_label_set_text(phone_text, "Scan with your phone's camera");
    }
    if (js != JOIN_FAILED) {
        offered = false;
    }
    lv_obj_set_style_text_color(phone_text, color, 0);
    if (js == JOIN_DONE || js == JOIN_SAVED) {
        lv_label_set_text(phone_small, "Click to go back");
    } else {
        lv_label_set_text_fmt(phone_small, "Hotspot %s\nPassword %s\nClick to cancel", hotspot, pass);
    }
}

static void draw_join(void)
{
    char message[120];
    net_join_state_t js = net_join_state(message, sizeof(message));
    lv_label_set_text(title, joining);
    lv_label_set_text(join_big, js == JOIN_DONE ? LV_SYMBOL_OK : js == JOIN_FAILED ? LV_SYMBOL_CLOSE : LV_SYMBOL_WIFI);
    lv_obj_set_style_text_color(join_big, js == JOIN_DONE ? COLOR_GREEN : js == JOIN_FAILED ? COLOR_AMBER : COLOR_DIM, 0);
    lv_label_set_text(join_text, js == JOIN_TRYING || js == JOIN_NONE ? "Joining..." : message);
}

/* ---------- both ---------- */

static void refresh(void)
{
    if (page == PAGE_LIST) {
        count = net_scan_results(aps, NET_SCAN_MAX);
        sel = LV_MIN(sel, count);
        draw_list();
    } else if (page == PAGE_PHONE) {
        draw_phone();
    } else {
        draw_join();
    }
}

static void tick_cb(lv_timer_t *t)
{
    refresh();
}

static void back_to_list(void)
{
    if (net_setup_active()) {
        net_setup_stop();
    }
    show_page(PAGE_LIST);
    net_scan();
    refresh();
}

static void choose(void)
{
    char on[33];
    net_ssid(on, sizeof(on));
    if (is_other(sel)) {
        joining[0] = '\0';
        net_setup_start("", 0);
        show_page(PAGE_PHONE);
    } else if (sel < count) {
        const net_ap_t *a = &aps[sel];
        strlcpy(joining, a->ssid, sizeof(joining));
        if (net_connected() && strcmp(a->ssid, on) == 0) {
            say("Already connected");
        } else if (!a->locked || a->known) {
            net_join(a->ssid, "");  // open, or the saved password
            show_page(PAGE_JOINING);
        } else {
            net_setup_start(a->ssid, a->channel);
            show_page(PAGE_PHONE);
        }
    }
    refresh();
}

static void on_input(input_event_t ev)
{
    int d = ev == INPUT_ROTATE_RIGHT ? 1 : (ev == INPUT_ROTATE_LEFT ? -1 : 0);
    if (menu_is_open()) {
        int picked = menu_input(ev);
        if (page != PAGE_LIST) {
            if (picked == FAIL_SAVE) {
                net_save_last();
            } else if (picked == FAIL_CANCEL) {
                back_to_list();
            }
        } else if (picked == SAVED_JOIN) {
            strlcpy(joining, held, sizeof(joining));
            net_join(held, "");
            show_page(PAGE_JOINING);
        } else if (picked == SAVED_FIRST) {
            net_prefer(held);
            say("First choice now");
            net_scan();
        } else if (picked == SAVED_FORGET) {
            net_forget(held);
            say("Forgotten");
            net_scan();
        }
        refresh();
        return;
    }
    if (page != PAGE_LIST) {
        if (ev == INPUT_CLICK) {
            back_to_list();
        }
        return;
    }
    if (d) {
        sel = LV_CLAMP(0, sel + d, count);
    } else if (ev == INPUT_CLICK) {
        choose();
    } else if (ev == INPUT_LONG_PRESS && sel < count && aps[sel].known) {
        strlcpy(held, aps[sel].ssid, sizeof(held));
        menu_open(screen, held, saved_items, 4, SAVED_JOIN, SAVED_FORGET);
    } else if (ev == INPUT_LONG_PRESS) {
        say("Hold a saved network for options");
    }
    refresh();
}

static void row_tap_cb(lv_event_t *e)
{
    int i = first_row + (int)(intptr_t)lv_event_get_user_data(e);
    if (page == PAGE_LIST && i <= count && !menu_is_open()) {
        sel = i;
        choose();
    }
}

static void page_tap_cb(lv_event_t *e)
{
    if (!menu_is_open()) {
        back_to_list();
    }
}

static void enter(lv_obj_t *scr)
{
    if (aps == NULL) {
        aps = heap_caps_calloc(NET_SCAN_MAX, sizeof(net_ap_t), MALLOC_CAP_SPIRAM);
    }
    sel = first_row = count = 0;
    offered = false;
    screen = scr;
    notice = NULL;
    list_page = new_page(scr);
    phone_page = new_page(scr);
    join_page = new_page(scr);
    title = label(scr, FONT_TITLE, COLOR_TEXT, 26, 260);
    lv_label_set_long_mode(title, LV_LABEL_LONG_DOT);
    lv_obj_set_height(title, lv_font_get_line_height(FONT_TITLE));

    status = label(list_page, LV_FONT_DEFAULT, COLOR_DIM, 64, 280);
    for (int r = 0; r < ROWS; r++) {
        lv_obj_t *box = lv_obj_create(list_page);
        lv_obj_remove_style_all(box);
        lv_obj_set_size(box, 300, ROW_STEP - 3);
        lv_obj_set_style_bg_opa(box, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(box, 14, 0);
        lv_obj_set_style_pad_hor(box, 14, 0);
        lv_obj_clear_flag(box, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_add_flag(box, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(box, row_tap_cb, LV_EVENT_SHORT_CLICKED, (void *)(intptr_t)r);
        lv_obj_align(box, LV_ALIGN_CENTER, 0, (r - ROWS / 2) * ROW_STEP + ROWS_Y);
        row_name[r] = lv_label_create(box);
        lv_obj_set_style_text_font(row_name[r], FONT_ROW, 0);
        lv_obj_set_size(row_name[r], 170, lv_font_get_line_height(FONT_ROW));
        lv_label_set_long_mode(row_name[r], LV_LABEL_LONG_DOT);
        lv_obj_align(row_name[r], LV_ALIGN_LEFT_MID, 0, 0);
        row_tag[r] = lv_label_create(box);
        lv_obj_set_style_text_font(row_tag[r], LV_FONT_DEFAULT, 0);
        lv_obj_align(row_tag[r], LV_ALIGN_RIGHT_MID, -46, 0);
        row_bars[r] = lv_label_create(box);
        lv_obj_set_style_text_font(row_bars[r], FONT_ROW, 0);
        lv_obj_align(row_bars[r], LV_ALIGN_RIGHT_MID, 0, 0);
        row_box[r] = box;
    }
    empty = label(list_page, FONT_BODY, COLOR_DIM, 190, 300);
    hint = label(list_page, LV_FONT_DEFAULT, COLOR_DIM, 334, 250);
    lv_label_set_text(hint, "Turn to choose, click to join\nHold a saved one for options\n" EXIT_HINT);

    lv_obj_add_flag(phone_page, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(phone_page, page_tap_cb, LV_EVENT_SHORT_CLICKED, NULL);
    qr_box = lv_obj_create(phone_page);
    lv_obj_remove_style_all(qr_box);
    lv_obj_set_size(qr_box, QR_SIZE + 20, QR_SIZE + 20);
    lv_obj_set_style_bg_color(qr_box, lv_color_white(), 0);
    lv_obj_set_style_bg_opa(qr_box, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(qr_box, 12, 0);
    lv_obj_clear_flag(qr_box, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_align(qr_box, LV_ALIGN_TOP_MID, 0, 66);
    qr = lv_qrcode_create(qr_box, QR_SIZE, lv_color_black(), lv_color_white());
    lv_obj_center(qr);
    phone_text = label(phone_page, FONT_BODY, COLOR_TEXT, 246, 300);
    phone_small = label(phone_page, LV_FONT_DEFAULT, COLOR_DIM, 318, 260);

    lv_obj_add_flag(join_page, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(join_page, page_tap_cb, LV_EVENT_SHORT_CLICKED, NULL);
    join_big = label(join_page, &font_48, COLOR_DIM, 120, 200);
    join_text = label(join_page, FONT_BODY, COLOR_TEXT, 200, 300);
    lv_obj_t *back = label(join_page, LV_FONT_DEFAULT, COLOR_DIM, 330, 240);
    lv_label_set_text(back, "Click to go back");

    show_page(PAGE_LIST);
    net_scan();
    refresh();
    timer = lv_timer_create(tick_cb, REFRESH_MS, NULL);
}

static void leave(void)
{
    lv_timer_del(timer);
    timer = NULL;
    if (net_setup_active()) {
        net_setup_stop();
    }
}

const app_t app_wifi = {
    .name = "Wi-Fi",
    .icon = ICON_GEAR,
    .color = 0x2F80ED,
    .enter = enter,
    .leave = leave,
    .on_input = on_input,
};
