// Photos: browse the pictures the Camera app saved. Turn to flip through them,
// click to hide or show the labels, hold for a menu (Delete photo, Cancel).

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include <unistd.h>
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "sensecap-watcher.h"
#include "app.h"
#include "apps.h"
#include "jpeg_util.h"

static const char *TAG = "photos";

#define MAX_PHOTOS   (500)
#define NAME_LEN     (13)                // 8.3 name plus the terminator
#define PIXELS_MAX   (640 * 480 * 2)     // the largest still the camera can make

static char (*names)[NAME_LEN];
static int count, index_shown;
static uint8_t *pixels;
static lv_img_dsc_t dsc;
static lv_obj_t *img, *counter, *message;
static bool labels_hidden;
static lv_obj_t *screen;

/* Hold menu */
static const char *menu_items[] = { "Delete photo", "Cancel" };
#define MENU_COUNT (2)
static lv_obj_t *menu, *menu_rows[MENU_COUNT];
static int menu_sel;

static int cmp_desc(const void *a, const void *b)
{
    return strcmp((const char *)b, (const char *)a);  // newest (highest number) first
}

static void load_list(void)
{
    count = 0;
    DIR *d = opendir(PHOTOS_DIR);
    if (d == NULL) {
        return;
    }
    struct dirent *e;
    while ((e = readdir(d)) != NULL && count < MAX_PHOTOS) {
        size_t n = strlen(e->d_name);
        if (n < NAME_LEN && n > 4 && strcasecmp(e->d_name + n - 4, ".JPG") == 0) {
            strcpy(names[count++], e->d_name);
        }
    }
    closedir(d);
    qsort(names, count, NAME_LEN, cmp_desc);
}

static void show_message(const char *text)
{
    lv_label_set_text(message, text);
    lv_obj_clear_flag(message, LV_OBJ_FLAG_HIDDEN);
}

static void show(int i)
{
    index_shown = i;
    char path[48];
    snprintf(path, sizeof(path), PHOTOS_DIR "/%s", names[i]);

    char buf[32];
    snprintf(buf, sizeof(buf), "%d of %d", i + 1, count);
    lv_label_set_text(counter, buf);

    FILE *f = fopen(path, "rb");
    if (f == NULL) {
        show_message("Could not open photo");
        return;
    }
    fseek(f, 0, SEEK_END);
    long len = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *jpg = len > 0 ? heap_caps_malloc(len, MALLOC_CAP_SPIRAM) : NULL;
    bool read_ok = jpg && fread(jpg, 1, len, f) == (size_t)len;
    fclose(f);

    int w = 0, h = 0;
    esp_err_t err = read_ok ? jpeg_decode_rgb565(jpg, len, pixels, PIXELS_MAX, &w, &h) : ESP_FAIL;
    heap_caps_free(jpg);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Could not show %s: %s", path, esp_err_to_name(err));
        lv_obj_add_flag(img, LV_OBJ_FLAG_HIDDEN);
        show_message(err == ESP_ERR_INVALID_SIZE ? "Photo is too large" : "Could not read photo");
        return;
    }

    dsc.header.w = w;
    dsc.header.h = h;
    dsc.data_size = w * h * 2;
    dsc.data = pixels;
    lv_img_cache_invalidate_src(&dsc);
    lv_img_set_src(img, &dsc);
    // Shrink anything bigger than the screen so it fits.
    int zoom = 256;
    if (w > DRV_LCD_H_RES || h > DRV_LCD_V_RES) {
        zoom = 256 * LV_MIN(DRV_LCD_H_RES * 100 / w, DRV_LCD_V_RES * 100 / h) / 100;
    }
    lv_img_set_zoom(img, zoom);
    lv_obj_clear_flag(img, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(message, LV_OBJ_FLAG_HIDDEN);
}

static void enter(lv_obj_t *scr)
{
    if (names == NULL) {
        names = heap_caps_malloc(MAX_PHOTOS * NAME_LEN, MALLOC_CAP_SPIRAM);
        pixels = jpeg_alloc_pixels(PIXELS_MAX);
    }
    dsc = (lv_img_dsc_t){ .header.cf = LV_IMG_CF_TRUE_COLOR };
    labels_hidden = false;
    screen = scr;
    menu = NULL;

    img = lv_img_create(scr);
    lv_obj_center(img);
    lv_obj_add_flag(img, LV_OBJ_FLAG_HIDDEN);

    counter = lv_label_create(scr);
    lv_label_set_text(counter, "");
    lv_obj_set_style_bg_color(counter, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(counter, LV_OPA_60, 0);
    lv_obj_set_style_pad_hor(counter, 12, 0);
    lv_obj_set_style_pad_ver(counter, 6, 0);
    lv_obj_set_style_radius(counter, 12, 0);
    lv_obj_align(counter, LV_ALIGN_BOTTOM_MID, 0, -45);

    message = lv_label_create(scr);
    lv_obj_set_width(message, 280);
    lv_obj_set_style_text_align(message, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(message, LV_LABEL_LONG_WRAP);
    lv_obj_align(message, LV_ALIGN_CENTER, 0, 70);
    lv_obj_add_flag(message, LV_OBJ_FLAG_HIDDEN);

    if (names == NULL || pixels == NULL) {
        show_message("Out of memory");
        return;
    }
    if (!sdcard_ok) {
        show_message("No SD card");
        return;
    }
    load_list();
    ESP_LOGI(TAG, "%d photos in %s", count, PHOTOS_DIR);
    if (count == 0) {
        lv_obj_t *icon = icon_obj_create(scr, 160, ICON_PHOTOS, COLOR_DIM);
        lv_obj_align(icon, LV_ALIGN_CENTER, 0, -40);
        show_message("No photos yet.\nTake some with the Camera app.");
        return;
    }
    show(0);
}

static void menu_draw(void)
{
    for (int i = 0; i < MENU_COUNT; i++) {
        bool on = i == menu_sel;
        lv_obj_set_style_bg_opa(menu_rows[i], on ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
        lv_obj_set_style_text_color(menu_rows[i], on ? lv_color_black() : COLOR_TEXT, 0);
    }
}

static void menu_open(void)
{
    menu = lv_obj_create(screen);
    lv_obj_remove_style_all(menu);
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
    lv_label_set_text(t, names[index_shown]);
    lv_obj_set_style_text_color(t, COLOR_DIM, 0);
    for (int i = 0; i < MENU_COUNT; i++) {
        lv_obj_t *r = lv_label_create(menu);
        lv_label_set_text(r, menu_items[i]);
        lv_obj_set_style_text_font(r, FONT_BODY, 0);
        lv_obj_set_style_bg_color(r, i == 0 ? COLOR_RED : COLOR_TEXT, 0);
        lv_obj_set_style_radius(r, 18, 0);
        lv_obj_set_style_pad_hor(r, 20, 0);
        lv_obj_set_style_pad_ver(r, 7, 0);
        menu_rows[i] = r;
    }
    menu_sel = MENU_COUNT - 1;  // start on Cancel, deleting takes a deliberate turn
    menu_draw();
}

static void menu_close(void)
{
    if (menu) {
        lv_obj_del(menu);
        menu = NULL;
    }
}

static void delete_shown(void)
{
    char path[48];
    snprintf(path, sizeof(path), PHOTOS_DIR "/%s", names[index_shown]);
    if (unlink(path) != 0) {
        ESP_LOGW(TAG, "Could not delete %s", path);
        show_message("Could not delete");
        return;
    }
    ESP_LOGI(TAG, "Deleted %s", path);
    memmove(names[index_shown], names[index_shown + 1], (count - index_shown - 1) * NAME_LEN);
    count--;
    if (count == 0) {
        lv_obj_add_flag(img, LV_OBJ_FLAG_HIDDEN);
        lv_label_set_text(counter, "");
        show_message("No photos left.\nTake some with the Camera app.");
        return;
    }
    show(LV_MIN(index_shown, count - 1));  // the next older one, or the last
}

static void on_input(input_event_t ev)
{
    if (count == 0) {
        return;
    }
    if (menu) {
        if (ev == INPUT_ROTATE_LEFT || ev == INPUT_ROTATE_RIGHT) {
            menu_sel = (menu_sel + 1) % MENU_COUNT;
            menu_draw();
        } else if (ev == INPUT_CLICK) {
            bool del = menu_sel == 0;
            menu_close();
            if (del) {
                delete_shown();
            }
        }
        return;
    }
    // Turning left goes back in time (older photos), right comes forward.
    if (ev == INPUT_ROTATE_LEFT && index_shown + 1 < count) {
        show(index_shown + 1);
    } else if (ev == INPUT_ROTATE_RIGHT && index_shown > 0) {
        show(index_shown - 1);
    } else if (ev == INPUT_LONG_PRESS) {
        menu_open();
    } else if (ev == INPUT_CLICK) {
        labels_hidden = !labels_hidden;
        if (labels_hidden) {
            lv_obj_add_flag(counter, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_clear_flag(counter, LV_OBJ_FLAG_HIDDEN);
        }
    }
}

const app_t app_photos = {
    .name = "Photos",
    .icon = ICON_PHOTOS,
    .color = 0xFFB300,
    .enter = enter,
    .leave = NULL,
    .on_input = on_input,
};
