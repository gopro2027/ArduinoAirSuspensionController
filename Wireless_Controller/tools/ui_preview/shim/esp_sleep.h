// ESP-IDF sleep calls, for the host UI preview.
//
// There is no sleep to enter here: the browser's frame loop has to keep turning, and a wasm module
// cannot block in esp_light_sleep_start() nor reboot out of esp_deep_sleep_start(). The preview
// supplies its own Fall_Asleep() and Shutdown() -- which PWR_Key.cpp declares weak for exactly
// this -- so these are never reached. They are defined so PWR_Key.cpp compiles unchanged.
#pragma once

#include <stdio.h>
#include <stdint.h>

typedef enum
{
    ESP_SLEEP_WAKEUP_ALL,
    ESP_SLEEP_WAKEUP_TIMER,
    ESP_SLEEP_WAKEUP_GPIO,
} esp_sleep_source_t;

static inline void esp_sleep_enable_timer_wakeup(uint64_t) {}
static inline void esp_sleep_disable_wakeup_source(esp_sleep_source_t) {}
static inline void esp_light_sleep_start(void) { printf("[HOST] esp_light_sleep_start() (ignored)\n"); }
static inline void esp_deep_sleep_start(void) { printf("[HOST] esp_deep_sleep_start() (ignored)\n"); }
