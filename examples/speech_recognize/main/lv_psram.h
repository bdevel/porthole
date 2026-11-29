#pragma once

// LVGL allocates its memory pool once with this (see the project CMakeLists),
// so the pool lives in PSRAM and not in scarce internal RAM.
#include <stddef.h>
void *lv_psram_pool_alloc(size_t size);
