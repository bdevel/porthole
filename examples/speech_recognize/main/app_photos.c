// Photos: browse the pictures the Camera and Draw apps saved. Turn to flip through them,
// click to show or hide the details, hold for a menu (Delete photo, Cancel).

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "sensecap-watcher.h"
#include "alarm.h"
#include "app.h"
#include "apps.h"
#include "jpeg_util.h"
#include "menu.h"

static const char *TAG = "photos";

#define MAX_PHOTOS   (500)
#define NAME_LEN     (13)                // 8.3 name plus the terminator
#define PIXELS_MAX   (640 * 480 * 2)     // the largest still the camera can make

static char (*names)[NAME_LEN];
static int count, index_shown;
static uint8_t *pixels;
static lv_img_dsc_t dsc;
static lv_obj_t *img, *details, *message;
static lv_obj_t *screen;

static const char *const menu_items[] = { "Delete photo", "Cancel" };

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

bool photos_save(const void *jpg, size_t len, char name[PHOTO_NAME_LEN])
{
    int last = 0, n;
    DIR *d = opendir(PHOTOS_DIR);
    if (d) {
        struct dirent *e;
        while ((e = readdir(d)) != NULL) {
            if (sscanf(e->d_name, "IMG%5d.JPG", &n) == 1 && n > last) {
                last = n;
            }
        }
        closedir(d);
    }
    char path[48];
    snprintf(name, PHOTO_NAME_LEN, "IMG%05u.JPG", (unsigned)(last + 1) % 100000);  // 8.3 name, long names are off
    snprintf(path, sizeof(path), PHOTOS_DIR "/%s", name);
    FILE *f = fopen(path, "wb");
    if (f == NULL) {
        ESP_LOGE(TAG, "Could not create %s", path);
        return false;
    }
    bool ok = fwrite(jpg, 1, len, f) == len;
    ok = fclose(f) == 0 && ok;
    if (!ok) {
        ESP_LOGE(TAG, "Could not write %s", path);
        unlink(path);
        return false;
    }
    ESP_LOGI(TAG, "Saved %s (%u bytes)", path, (unsigned)len);
    return true;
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

    struct stat st;
    char when[40];
    bool known = stat(path, &st) == 0;
    bool dated = known && clock_stamp(st.st_mtime, true, when, sizeof(when));
    lv_label_set_text_fmt(details, "%d of %d\n%s%s%s\n%d KB\n" EXIT_HINT, i + 1, count, names[i], dated ? "\n" : "",
                          dated ? when : "", known ? (int)((st.st_size + 1023) / 1024) : 0);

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
    screen = scr;

    img = lv_img_create(scr);
    lv_obj_center(img);
    lv_obj_add_flag(img, LV_OBJ_FLAG_HIDDEN);

    details = lv_label_create(scr);
    lv_label_set_text(details, "");
    lv_obj_set_style_bg_color(details, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(details, LV_OPA_60, 0);
    lv_obj_set_style_text_align(details, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_pad_hor(details, 12, 0);
    lv_obj_set_style_pad_ver(details, 6, 0);
    lv_obj_set_style_radius(details, 12, 0);
    lv_obj_align(details, LV_ALIGN_BOTTOM_MID, 0, -45);
    lv_obj_add_flag(details, LV_OBJ_FLAG_HIDDEN);  // until a click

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
        lv_obj_add_flag(details, LV_OBJ_FLAG_HIDDEN);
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
    if (menu_is_open()) {
        if (menu_input(ev) == 0) {
            delete_shown();
        }
        return;
    }
    // Turning left goes back in time (older photos), right comes forward.
    if (ev == INPUT_ROTATE_LEFT && index_shown + 1 < count) {
        show(index_shown + 1);
    } else if (ev == INPUT_ROTATE_RIGHT && index_shown > 0) {
        show(index_shown - 1);
    } else if (ev == INPUT_LONG_PRESS) {
        // Starts on Cancel, so deleting takes a deliberate turn.
        menu_open(screen, names[index_shown], menu_items, 2, 1, 0);
    } else if (ev == INPUT_CLICK) {
        if (lv_obj_has_flag(details, LV_OBJ_FLAG_HIDDEN)) {
            lv_obj_clear_flag(details, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(details, LV_OBJ_FLAG_HIDDEN);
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
