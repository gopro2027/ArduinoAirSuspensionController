// Shared platform layer for the host UI previews: the offscreen LVGL display, its RGB565
// framebuffer, and the touch state an entry point drives it with.
//
// preview_main.cpp (scripted screenshots) and web/web_main.cpp (emscripten/browser) both build on
// this. Keeping the display and touch wiring in one place is what stops the two harnesses drifting
// apart -- a fix to the rotation mapping has to land for both or neither.
#pragma once

#include <lvgl.h>

#include "device_lib_exports.h" // LCD_WIDTH/LCD_HEIGHT, touch_and_screen, Lvgl_Init

/** Offscreen panel framebuffer in RGB565, byte-for-byte what the real ST7789 is handed.
 *  Sized for either orientation; only the leading dispW() x dispH() pixels are live. */
extern uint16_t fb[LCD_WIDTH * LCD_HEIGHT];

/** Touch state the entry point writes. readTouch() applies the panel's rotation mapping and hands
 *  the result to LVGL, so these are in the panel's native portrait frame -- the same coordinates
 *  the CST328 reports, not screen coordinates. */
extern lv_point_t touchPoint;
extern bool touchDown;

/** The display's current resolution. Not constant: rotating the UI swaps them. */
int32_t dispW();
int32_t dispH();

/** The power key, as the entry point drives it. PWR_Loop() reads it through
 *  power_key_pressed(), so the real logic decides what a press means: a short one sleeps, a hold
 *  past a second dims the panel as a warning and shuts down on release.
 *
 *  A press while asleep runs the firmware's own onWakeup(), which is what light sleep returning
 *  would have done on the device. */
void previewSetPowerKey(bool down);

/** What the firmware's power code has decided: 0 running, 1 asleep, 2 shut down.
 *
 *  The preview cannot halt the CPU or drop the rails, so this is how the decision leaves the
 *  firmware. A host should blank the panel for either non-zero state, and treat the next press
 *  after a shutdown as a reboot -- which is what waking from deep sleep is on the device. */
int previewPowerState(void);

/** The panel backlight, 0..100 like Set_Backlight()'s own argument, as it was last left. The screen's brightness setting
 *  and the power code's dim-then-off both run through it, so a host that scales its output by
 *  this shows what the device shows. */
uint8_t previewBacklight(void);

/** The BOOT button, as the entry point drives it. host_services.cpp's digitalRead() answers from
 *  this, so the real bootButtonFunctionality() sees a real press: tap to cycle presets, hold to
 *  air up. */
void previewSetBootButton(bool down);
