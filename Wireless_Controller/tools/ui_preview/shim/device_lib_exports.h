// Replaces device_libs/ws2p8/device_lib_exports.h for the host UI preview: same panel and capability
// flags, driver functions implemented in tools/ui_preview/host_services.cpp.
#pragma once

#include <Arduino.h>
#include <lvgl.h>

#define LCD_WIDTH 240
#define LCD_HEIGHT 320

#define SUPPORTS_ROTATION 1

// HAS_IMU left undefined: the preview has no sensor, so imuAvailable() is false (the settings
// rows it gates are hidden, as on a ws2p8 whose IMU doesn't answer).

#define DEVICE_DPI 143

// ws2p8 driver API (Display_ST7789.h, LVGL_Driver.h, I2C_Driver.h, BAT_Driver.h)
void Backlight_Init(void);
void Set_Backlight(uint8_t Light);
void LCD_Init(void);
void LCD_SetRotation(uint8_t rotation);
void I2C_Init(void);
float BAT_Get_Volts(void);

// Power key and latch, as PWR_Key.cpp reaches them. On a ws2p8 these sit on the board's power
// management; host_services.cpp answers them from previewSetPowerKey().
void power_key_setup(void);
bool power_key_pressed(void);
void power_latch_on(void);
void power_latch_off(void);
void power_enable_wakeup_lightsleep(void);
void power_disable_wakeup_lightsleep(void);
void power_enable_wakeup_deepsleep(void);

struct touch_and_screen
{
    lv_indev_t *touch;
    lv_display_t *screen;
};
touch_and_screen Lvgl_Init(void);
