#ifndef PWR_Key_h
#define PWR_Key_h

#include "driver/gpio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <stdbool.h>
#include <stdint.h>

#include "bt/ble.h"

#include "board_driver_util.h"

#include "device_lib_exports.h"


// Long-press thresholds are in loop "ticks" (calls to PWR_Loop)
#define Device_Shutdown_Time 10

void PWR_Init(void);
void PWR_Loop(void);

// Optional lifecycle hooks. Both definitions are weak, so an app that cannot use the real ones
// can supply its own. The host UI preview does: a wasm module has no light sleep to block in and
// no deep sleep to reboot out of, so it records the decision and lets the page act on it.
void Fall_Asleep(void);
void Shutdown(void);

// The wake path, which on hardware runs when esp_light_sleep_start() returns. Exposed for the
// same reason: the preview never blocks in Fall_Asleep(), so the key press that would have woken
// the chip calls this instead.
void onWakeup(void);

 
#endif