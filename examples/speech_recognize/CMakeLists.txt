cmake_minimum_required(VERSION 3.5)

# Only main and what it needs are built. Wi-Fi, Bluetooth (for the Bluetooth
# app) and the HTTP API are listed here because nothing else pulls them in.
set(COMPONENTS main esp_wifi esp_netif esp_event nvs_flash esp_http_server esp_http_client json bt)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)

# Give LVGL its memory pool from PSRAM rather than a fixed block of internal
# RAM, which is the scarcest memory on this board. LVGL calls this once at
# start up for LV_MEM_SIZE bytes (CONFIG_LV_MEM_SIZE_KILOBYTES).
idf_build_set_property(COMPILE_DEFINITIONS "LV_MEM_POOL_INCLUDE=\"${CMAKE_CURRENT_LIST_DIR}/main/lv_psram.h\"" APPEND)
idf_build_set_property(COMPILE_DEFINITIONS "LV_MEM_POOL_ALLOC=lv_psram_pool_alloc" APPEND)

project(speech_recognize)
# spiffs_create_partition_image(storage spiffs FLASH_IN_PROJECT)
