// Startup: mounts the SD card, starts the display and opens the home screen.
//
// The wake word code below (feed_Task, detect_Task, wakeup_init) is not used
// yet. It is kept for trying on device speech recognition later.

#include <stdio.h>
#include <stdlib.h>
#include <stdbool.h>
#include <string.h>
#include <sys/stat.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "esp_wn_iface.h"
#include "esp_wn_models.h"
#include "esp_afe_sr_models.h"
#include "model_path.h"

#include "sensecap-watcher.h"
#include "apps.h"
#include "radio.h"
#include "settings.h"
#include "voice.h"
#include "lv_psram.h"
#include "messages.h"
#include "net.h"

static const char *TAG = "main";

// Set to 1 to run a self test at startup that goes through every app without
// touching the knob, and logs what happens. Watch it with `make monitor`.
// 3 plays each radio station for 10 seconds.
// 2 runs only the hold to talk test: once on Wi-Fi it opens Messages and holds
// the knob for 6 seconds, so something can be said to the Watcher meanwhile.
#define SELF_TEST (0)

static void wait_ms(int ms)
{
    vTaskDelay(pdMS_TO_TICKS(ms));
}

static void self_test(void)
{
    ESP_LOGI(TAG, "Self test: recorder, hold for 2 s then let go");
    app_manager_open(1);
    wait_ms(1500);
    app_manager_inject(INPUT_PRESS_DOWN);
    wait_ms(2000);
    app_manager_inject(INPUT_PRESS_UP);
    wait_ms(4000);
    ESP_LOGI(TAG, "Self test: recorder, play the newest from the list");
    app_manager_inject(INPUT_CLICK);
    wait_ms(3500);
    ESP_LOGI(TAG, "Self test: recorder, going home");
    app_manager_go_home();
    ESP_LOGI(TAG, "Self test: recorder, back home");

    ESP_LOGI(TAG, "Self test: messages, a local message and a question");
    message_in_t *m = calloc(1, sizeof(*m));  // too big for this task's stack
    m->has_light = true;
    m->light = 0x00ACC1;
    strlcpy(m->title, "Self test", sizeof(m->title));
    strlcpy(m->text, "This message was added on the device.", sizeof(m->text));
    strlcpy(m->from, "Watcher", sizeof(m->from));
    messages_add(m, "none");
    free(m);
    wait_ms(1500);
    char choices[2][ASK_CHOICE_LEN] = { "Yes", "No" };
    ask_show("Did the banner show?", choices, 2, "none");
    wait_ms(1000);
    app_manager_inject(INPUT_CLICK);
    ESP_LOGI(TAG, "Self test: question answer %d (0 expected)", ask_wait(3000));
    app_manager_open(0);
    wait_ms(1500);

    ESP_LOGI(TAG, "Self test: camera, take a photo");
    app_manager_open(2);
    wait_ms(3000);
    app_manager_inject(INPUT_CLICK);
    wait_ms(2000);
    ESP_LOGI(TAG, "Self test: photos, delete the photo just taken from the hold menu");
    app_manager_open(3);
    wait_ms(1500);
    app_manager_inject(INPUT_LONG_PRESS);
    wait_ms(500);
    app_manager_inject(INPUT_ROTATE_RIGHT);  // from Cancel to Delete photo
    wait_ms(300);
    app_manager_inject(INPUT_CLICK);
    wait_ms(1500);
    ESP_LOGI(TAG, "Self test: settings, scroll through the rows");
    app_manager_open(5);
    for (int i = 0; i < 6; i++) {
        wait_ms(300);
        app_manager_inject(INPUT_ROTATE_RIGHT);
    }
    wait_ms(1000);
    ESP_LOGI(TAG, "Self test: sounds, play the sweep and then a chime");
    app_manager_open(4);
    wait_ms(500);
    app_manager_inject(INPUT_CLICK);
    wait_ms(9500);  // the sweep is 8 s, a click while playing would stop it
    for (int i = 0; i < 4; i++) {
        app_manager_inject(INPUT_ROTATE_RIGHT);
    }
    wait_ms(300);
    app_manager_inject(INPUT_CLICK);
    wait_ms(2000);
    ESP_LOGI(TAG, "Self test: done, back to home");
    app_manager_go_home();
}

static void voice_test(void)
{
    for (int i = 0; i < 120 && (!net_connected() || settings_listener_age() < 0); i++) {
        wait_ms(500);  // Wi-Fi, then a check in from `watcher listen` (every 30 s)
    }
    ESP_LOGI(TAG, "Voice test: holding the knob for 6 s, speak now");
    app_manager_open(0);
    wait_ms(1000);
    app_manager_inject(INPUT_PRESS_DOWN);
    wait_ms(6000);
    app_manager_inject(INPUT_PRESS_UP);
    ESP_LOGI(TAG, "Voice test: released");
}

static void radio_test(void)
{
    for (int i = 0; i < 60 && !net_connected(); i++) {
        wait_ms(500);
    }
    app_manager_open(5);
    for (int station = 0; station < radio_station_count; station++) {
        ESP_LOGI(TAG, "Radio test: %s for 10 s", radio_stations[station].name);
        radio_play(station);
        for (int t = 0; t < 10; t++) {
            wait_ms(1000);
            char title[128];
            radio_title(title, sizeof(title));
            ESP_LOGI(TAG, "Radio test: %d s, state %d, title \"%s\"", t + 1, radio_state(), title);
        }
    }
    ESP_LOGI(TAG, "Radio test: C89.5 again, turn the volume, click, then double click home");
    radio_play(2);
    wait_ms(6000);
    for (int i = 0; i < 4; i++) {
        app_manager_inject(INPUT_ROTATE_RIGHT);
        wait_ms(300);
    }
    for (int i = 0; i < 4; i++) {
        app_manager_inject(INPUT_ROTATE_LEFT);
        wait_ms(300);
    }
    app_manager_inject(INPUT_CLICK);  // stop
    wait_ms(1500);
    app_manager_inject(INPUT_DOUBLE_CLICK);
    wait_ms(1500);
    ESP_LOGI(TAG, "Radio test: home screen is %s", app_manager_active() == NULL ? "showing" : "NOT showing");
    radio_stop();
    ESP_LOGI(TAG, "Radio test: stopped");
}

bool sdcard_ok = false;

void *lv_psram_pool_alloc(size_t size)
{
    void *p = heap_caps_malloc(size, MALLOC_CAP_SPIRAM);
    assert(p != NULL);
    return p;
}

// Like bsp_lvgl_init(), but with small drawing buffers in DMA capable internal
// RAM. The BSP default draws the whole screen into PSRAM, which the SPI DMA
// cannot read, so every transfer needs a bounce buffer from internal RAM. With
// Wi-Fi and the microphone running there is not always one to be had, a
// transfer fails, and the UI freezes waiting for it.
#define DRAW_ROWS (24)  // 412 x 24 x 2 bytes fits one LCD transfer (412*412*2/16)

static lv_disp_t *display_init(void)
{
    bsp_display_cfg_t cfg = {
        .lvgl_port_cfg = ESP_LVGL_PORT_INIT_CONFIG(),
        .buffer_size = DRV_LCD_H_RES * DRAW_ROWS,
        .double_buffer = true,
        .flags = { .buff_dma = true, .buff_spiram = false },
    };
    cfg.lvgl_port_cfg.task_priority = CONFIG_LVGL_PORT_TASK_PRIORITY;
    cfg.lvgl_port_cfg.task_affinity = CONFIG_LVGL_PORT_TASK_AFFINITY;
    cfg.lvgl_port_cfg.task_stack = CONFIG_LVGL_PORT_TASK_STACK_SIZE;
    cfg.lvgl_port_cfg.task_max_sleep_ms = CONFIG_LVGL_PORT_TASK_MAX_SLEEP_MS;
    cfg.lvgl_port_cfg.timer_period_ms = CONFIG_LVGL_PORT_TIMER_PERIOD_MS;
    return bsp_lvgl_init_with_cfg(&cfg);
}

static void log_memory(const char *when)
{
    ESP_LOGI(TAG, "Memory %s: internal %u free (DMA block %u), PSRAM %u free", when,
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
}

static esp_afe_sr_iface_t *afe_handle = NULL;
static esp_afe_sr_data_t *afe_data = NULL;
static volatile int task_flag = 0;

void feed_Task(void *arg)
{
    esp_afe_sr_data_t *afe_data = arg;
    int audio_chunksize = afe_handle->get_feed_chunksize(afe_data);
    int feed_channel = bsp_get_feed_channel();
    // assert(nch<feed_channel);
    int16_t *i2s_buff = malloc(audio_chunksize * sizeof(int16_t) * feed_channel);
    assert(i2s_buff);

    while (task_flag)
    {
        bsp_get_feed_data(false, i2s_buff, audio_chunksize * sizeof(int16_t) * feed_channel);
        afe_handle->feed(afe_data, i2s_buff);
    }
    if (i2s_buff)
    {
        free(i2s_buff);
        i2s_buff = NULL;
    }
    vTaskDelete(NULL);
}

void detect_Task(void *arg)
{
    esp_afe_sr_data_t *afe_data = arg;
    int afe_chunksize = afe_handle->get_fetch_chunksize(afe_data);
    int16_t *buff = malloc(afe_chunksize * sizeof(int16_t));
    assert(buff);
    printf("------------detect start------------\n");
    while (task_flag)
    {
        afe_fetch_result_t *res = afe_handle->fetch(afe_data);
        if (!res || res->ret_value == ESP_FAIL)
        {
            printf("fetch error!\n");
            break;
        }

        if (res->wakeup_state == WAKENET_DETECTED)
        {
            printf("wakeword detected\n");
            printf("model index:%d, word index:%d\n", res->wakenet_model_index, res->wake_word_index);
            printf("-----------LISTENING-----------\n");
        }
    }
    if (buff)
    {
        free(buff);
        buff = NULL;
    }
    vTaskDelete(NULL);
}

static void __attribute__((unused)) wakeup_init(void)
{
    ESP_ERROR_CHECK(bsp_codec_init());
    srmodel_list_t *models = esp_srmodel_init("model");
    char *wn_name = NULL;
    char *wn_name_2 = NULL;
    if (models != NULL)
    {
        for (int i = 0; i < models->num; i++)
        {
            if (strstr(models->model_name[i], ESP_WN_PREFIX) != NULL)
            {
                if (wn_name == NULL)
                {
                    wn_name = models->model_name[i];
                    printf("The first wakenet model: %s\n", wn_name);
                }
                else if (wn_name_2 == NULL)
                {
                    wn_name_2 = models->model_name[i];
                    printf("The second wakenet model: %s\n", wn_name_2);
                }
            }
        }
    }
    else
    {
        printf("Please enable wakenet model and select wake word by menuconfig!\n");
        return;
    }

    afe_handle = (esp_afe_sr_iface_t *)&ESP_AFE_SR_HANDLE;
    afe_config_t afe_config = AFE_CONFIG_DEFAULT();
    afe_config.aec_init = false;
    afe_config.pcm_config.total_ch_num = 1;
    afe_config.pcm_config.mic_num = 1;
    afe_config.pcm_config.ref_num = 0;

    afe_config.memory_alloc_mode = AFE_MEMORY_ALLOC_MORE_PSRAM;
    afe_config.wakenet_init = true;
    afe_config.wakenet_model_name = wn_name;
    afe_config.wakenet_model_name_2 = wn_name_2;
    afe_config.voice_communication_init = false;
    afe_data = afe_handle->create_from_config(&afe_config);

    task_flag = 1;
    xTaskCreatePinnedToCore(&feed_Task, "feed", 8 * 1024, (void *)afe_data, 5, NULL, 0);
    xTaskCreatePinnedToCore(&detect_Task, "detect", 4 * 1024, (void *)afe_data, 5, NULL, 1);
}

void app_main(void)
{
    // The SD card shares an SPI bus with the Himax AI chip (the camera).
    // Creating the Himax client first sets up both chip selects, so the Himax
    // stays off the bus while the SD card is mounted. The SD card also has to
    // be mounted before the display starts, as in the factory firmware.
    bsp_io_expander_init();
    bsp_sscma_client_init();

    sdcard_ok = bsp_sdcard_is_inserted() && bsp_sdcard_init_default() == ESP_OK;
    if (sdcard_ok) {
        struct stat st;
        if (stat(PHOTOS_DIR, &st) != 0 && mkdir(PHOTOS_DIR, 0775) != 0) {
            ESP_LOGE(TAG, "Could not create %s, the SD card may not be writable", PHOTOS_DIR);
        }
    } else {
        ESP_LOGW(TAG, "No SD card, recordings and photos will not be saved");
    }

    lv_disp_t *disp = display_init();
    assert(disp != NULL);
    settings_load();  // needs the SD card and the display

    ESP_ERROR_CHECK(bsp_codec_init());  // shared by the recorder and sounds apps
    recorder_init();
    camera_init();
    sounds_init();
    voice_init();
    radio_init();

    messages_init();

    static const app_t *const apps[] = { &app_messages, &app_recorder, &app_camera, &app_photos, &app_sounds, &app_radio, &app_settings };
    app_manager_start(apps, sizeof(apps) / sizeof(apps[0]));

    net_start();  // Wi-Fi and the API, if 'make wifi' has been run
    log_memory("after startup");
    if (SELF_TEST == 1) {
        self_test();
    } else if (SELF_TEST == 2) {
        voice_test();
    } else if (SELF_TEST == 3) {
        radio_test();
    }

    (void)wakeup_init;  // see the note at the top of this file
}
