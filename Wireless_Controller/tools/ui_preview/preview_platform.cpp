// See preview_platform.h. Lifted verbatim out of preview_main.cpp so the browser harness in web/
// shares one copy of the display and touch wiring.
#include "preview_platform.h"

#include <Arduino.h>

#include "utils/util.h" // getscreenRotation()

uint16_t fb[LCD_WIDTH * LCD_HEIGHT];
lv_point_t touchPoint = {0, 0};
bool touchDown = false;

int32_t dispW() { return lv_display_get_horizontal_resolution(lv_display_get_default()); }
int32_t dispH() { return lv_display_get_vertical_resolution(lv_display_get_default()); }

static void flush(lv_display_t *disp, const lv_area_t *a, uint8_t *px)
{
    const uint16_t *src = (const uint16_t *)px;
    const int32_t w = dispW();
    for (int32_t y = a->y1; y <= a->y2; y++)
        for (int32_t x = a->x1; x <= a->x2; x++)
            fb[y * w + x] = *src++;
    lv_display_flush_ready(disp);
}

/** The panel reports touches in its native portrait frame; touch_lib.cpp's hook rotates them. */
static void readTouch(lv_indev_t *, lv_indev_data_t *data)
{
    // Like the ws2p8 Lvgl_Touchpad_Read: the point is only written while pressed, so on release
    // LVGL keeps the last (already rotated) point.
    data->state = touchDown ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
    if (!touchDown)
        return;
    const int32_t x = touchPoint.x, y = touchPoint.y;
    switch (getscreenRotation())
    {
    case 1: data->point = {(LCD_WIDTH - 1) - y, x}; break;
    case 2: data->point = {(LCD_WIDTH - 1) - x, (LCD_HEIGHT - 1) - y}; break;
    case 3: data->point = {y, (LCD_HEIGHT - 1) - x}; break;
    default: data->point = touchPoint; break;
    }
}

/** ws2p8 LVGL_Driver.cpp's Lvgl_Init, minus the hardware: called by the real board_drivers_init(). */
touch_and_screen Lvgl_Init()
{
    lv_init();
    lv_display_t *disp = lv_display_create(LCD_WIDTH, LCD_HEIGHT);
    static uint8_t buf[LCD_WIDTH * LCD_HEIGHT * 2];
    lv_display_set_buffers(disp, buf, nullptr, sizeof(buf), LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(disp, flush);
    lv_indev_t *indev = lv_indev_create();
    lv_indev_set_type(indev, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(indev, readTouch);
    return {indev, disp};
}
