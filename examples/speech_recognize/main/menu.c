#include "menu.h"

#define MENU_MAX (6)

static lv_obj_t *menu, *rows[MENU_MAX];
static int count, sel;

static void draw(void)
{
    for (int i = 0; i < count; i++) {
        bool on = i == sel;
        lv_obj_set_style_bg_opa(rows[i], on ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
        lv_obj_set_style_text_color(rows[i], on ? lv_color_black() : COLOR_TEXT, 0);
    }
}

static void deleted_cb(lv_event_t *e)
{
    if (lv_event_get_target(e) == menu) {
        menu = NULL;
    }
}

void menu_open(lv_obj_t *parent, const char *title, const char *const *items, int n, int selected, int red)
{
    if (menu) {
        lv_obj_del(menu);
    }
    count = LV_MIN(n, MENU_MAX);
    sel = selected;
    menu = lv_obj_create(parent);
    lv_obj_remove_style_all(menu);
    lv_obj_add_event_cb(menu, deleted_cb, LV_EVENT_DELETE, NULL);
    lv_obj_set_size(menu, 260, LV_SIZE_CONTENT);
    lv_obj_center(menu);
    lv_obj_set_style_bg_color(menu, lv_color_hex(0x1F2A30), 0);
    lv_obj_set_style_bg_opa(menu, LV_OPA_90, 0);
    lv_obj_set_style_radius(menu, 24, 0);
    lv_obj_set_style_pad_all(menu, 14, 0);
    lv_obj_set_style_pad_row(menu, 8, 0);
    lv_obj_set_flex_flow(menu, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(menu, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_clear_flag(menu, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *t = lv_label_create(menu);
    lv_label_set_text(t, title);
    lv_obj_set_style_text_color(t, COLOR_DIM, 0);
    for (int i = 0; i < count; i++) {
        lv_obj_t *r = lv_label_create(menu);
        lv_label_set_text(r, items[i]);
        lv_obj_set_style_text_font(r, FONT_BODY, 0);
        lv_obj_set_style_bg_color(r, i == red ? COLOR_RED : COLOR_TEXT, 0);
        lv_obj_set_style_radius(r, 18, 0);
        lv_obj_set_style_pad_hor(r, 20, 0);
        lv_obj_set_style_pad_ver(r, 7, 0);
        rows[i] = r;
    }
    draw();
}

bool menu_is_open(void)
{
    return menu != NULL;
}

int menu_input(input_event_t ev)
{
    if (menu == NULL) {
        return -1;
    }
    if (ev == INPUT_ROTATE_LEFT || ev == INPUT_ROTATE_RIGHT) {
        sel = (sel + (ev == INPUT_ROTATE_RIGHT ? 1 : count - 1)) % count;
        draw();
    } else if (ev == INPUT_CLICK) {
        lv_obj_del(menu);
        return sel;
    }
    return -1;
}
