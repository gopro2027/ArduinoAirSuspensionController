// Browser UI preview: the same real controller UI and simulated manifold as preview_main.cpp, but
// driven by the page instead of a scripted scenario. Compiled to WebAssembly and rendered onto a
// canvas, this is the controller demo on the oasman website -- the firmware UI itself, not a
// re-creation of it.
//
//   tools/ui_preview/web/build.sh            (needs emscripten, or Docker)
//
// The page owns the frame loop: it calls oas_tick() from requestAnimationFrame, so it can stop the
// UI when the demo scrolls out of view or the tab is hidden. There is deliberately no
// emscripten_set_main_loop here.
#include <emscripten.h>

#include <Arduino.h>
#include <lvgl.h>

#include "boot_button.h"
#include "custom_car_storage.h"
#include "device_lib_exports.h"
#include "preview_platform.h"
#include "sim_manifold.h"
#include "ui/ui.h"
#include "utils/touch_lib.h"
#include "utils/util.h"
#include "waveshare/PWR_Key.h"
#include "waveshare/board_driver_util.h"

// Virtual clock, same as the scripted preview: the UI only ever sees time we hand it, so a stalled
// tab resumes mid-animation instead of jumping.
static uint32_t g_now = 0;
uint32_t millis() { return g_now; }

/** How long the OASMan logo stays up before the UI replaces it.
 *
 *  On the device this is not a delay at all: applyRotationAndShowSplashScreen() puts the logo up
 *  and the ESP32 then spends about half a second building the screens behind it, which is how long
 *  you see it for. A desktop does that work in a few milliseconds, so running setup() straight
 *  through leaves the logo gone before the page has painted a single frame.
 *
 *  A second rather than the device's half: someone meeting the demo on a web page has not been
 *  waiting for it to boot and is not looking at it yet, so the logo needs longer to land than it
 *  does in the hand. */
static const uint32_t SPLASH_MS = 1000;

/** False until finishBoot() has run, i.e. while only the splash exists. */
static bool booted = false;

/** When PWR_Loop() is next due. waveshare_loop() runs it every 100 ms and the thresholds in
 *  PWR_Key.h count those calls, so the cadence is what makes a second mean a second. */
static uint32_t pwrNext = 0;

/** The rest of main.cpp setup(), the part that happens behind the splash on the device.
 *
 *  Called from oas_tick() rather than main() so the logo is on screen for real frames. */
static void finishBoot()
{
    loadCustomImagesFromSpiffs();
    ui_init();
    setup_touchscreen_hook();
    set_brightness(getBrightnessFloat()); // the splash drove the backlight to full
    simSetup();
    booted = true;
}

/** RGBA copy of `fb` for the canvas. LVGL renders RGB565 (what the panel takes); ImageData wants
 *  8-bit RGBA, so the conversion happens once per frame rather than per flush. */
static uint8_t rgba[LCD_WIDTH * LCD_HEIGHT * 4];

static double lastNow = -1.0;
static double accumMs = 0.0;

/** Panel-native coordinates for a point the page reports in canvas (screen) coordinates.
 *
 *  readTouch() in preview_platform.cpp maps the panel's native portrait frame onto the rotated
 *  screen, exactly as the CST328 driver does on hardware. The canvas shows the screen, so a click
 *  on it has to be mapped back the other way before it can be handed to that code. This is the
 *  inverse of readTouch()'s switch, case for case. */
static lv_point_t canvasToPanel(int32_t sx, int32_t sy)
{
    switch (getscreenRotation())
    {
    case 1: return {sy, (LCD_WIDTH - 1) - sx};
    case 2: return {(LCD_WIDTH - 1) - sx, (LCD_HEIGHT - 1) - sy};
    case 3: return {(LCD_HEIGHT - 1) - sy, sx};
    default: return {sx, sy};
    }
}

extern "C"
{
    /** Current screen size. Both change when the user picks Landscape in Screen Settings, so the
     *  page re-reads them every frame and resizes the canvas when they move. */
    EMSCRIPTEN_KEEPALIVE int oas_width(void) { return (int)dispW(); }
    EMSCRIPTEN_KEEPALIVE int oas_height(void) { return (int)dispH(); }

    /** Pointer into the wasm heap holding oas_width() x oas_height() RGBA pixels. Only valid until
     *  the heap grows, so the page must re-read it each frame rather than caching the view. */
    EMSCRIPTEN_KEEPALIVE uint8_t *oas_framebuffer(void) { return rgba; }

    /** The BOOT button on the side of the case: tap to cycle presets, hold to air up. The page
     *  reports the press; bootButtonFunctionality() decides what it means. */
    EMSCRIPTEN_KEEPALIVE void oas_button(int down) { previewSetBootButton(down != 0); }

    /** The power key: the lower of the two on the case's top right. A short press sleeps, a hold
     *  past a second shuts down. PWR_Loop() decides which, exactly as it does on the device. */
    EMSCRIPTEN_KEEPALIVE void oas_power(int down) { previewSetPowerKey(down != 0); }

    /** 0 running, 1 asleep, 2 shut down. The page blanks the panel for either non-zero state, and
     *  treats the next press after a shutdown as a reboot -- restarting this module, which is what
     *  waking from deep sleep does on the device. */
    EMSCRIPTEN_KEEPALIVE int oas_power_state(void) { return previewPowerState(); }

    /** Panel backlight, as a percentage: Set_Backlight()'s own 0..100, not a byte. Scaling the
     *  canvas by it gives the page the brightness setting in Screen Settings and the power code's
     *  dim-as-a-warning, both for free. */
    EMSCRIPTEN_KEEPALIVE int oas_brightness(void) { return (int)previewBacklight(); }

    /** A press, a drag or a release, in canvas coordinates. */
    EMSCRIPTEN_KEEPALIVE void oas_pointer(int x, int y, int down)
    {
        touchPoint = canvasToPanel(x, y);
        touchDown = down != 0;
    }

    /** One animation frame: advance the UI by however long really elapsed, then refresh `rgba`.
     *
     *  Time is spent in the same 5 ms steps as the scripted preview's run(), with the BLE task's
     *  10 ms cadence on top, so the UI advances exactly as it does on the device. The leftover
     *  carries to the next frame; without that, a 16.7 ms frame would lose 1.7 ms every time and
     *  the clock would drift ~10% slow. */
    EMSCRIPTEN_KEEPALIVE void oas_tick(void)
    {
        const double now = emscripten_get_now();
        if (lastNow < 0.0)
            lastNow = now; // first frame: no elapsed time to replay
        accumMs += now - lastNow;
        lastNow = now;

        // A hidden tab, a paused demo or a slow first paint can leave a huge gap. Replaying it
        // would burn seconds of CPU catching up on animations nobody saw, so cap it: the UI
        // resumes where it left off rather than fast-forwarding.
        if (accumMs > 50.0)
            accumMs = 50.0;

        while (accumMs >= 5.0)
        {
            accumMs -= 5.0;
            g_now += 5;
            lv_tick_inc(5);

            if (!booted)
            {
                // Only the splash exists yet: there are no screens to loop over, no manifold to
                // simulate, and no power key either -- the device is busy booting as well, and
                // onWakeup() would reach for a dialog that has not been built.
                if (g_now >= SPLASH_MS)
                    finishBoot();
                lv_timer_handler();
                continue;
            }

            if (g_now % 10 == 0)
                simStep(g_now);
            bootButtonFunctionality(); // loop() calls this every iteration, ahead of the UI
            if (g_now >= pwrNext)
            {
                PWR_Loop(); // waveshare_loop()'s 100 ms cadence, reproduced
                pwrNext = g_now + 100;
            }
            screenLoop();
            dialogLoop();
            safetyModeMsgBoxCheck();
            lv_timer_handler();
        }

        const int32_t count = dispW() * dispH();
        for (int32_t i = 0; i < count; i++)
        {
            const uint16_t c = fb[i];
            const uint8_t r5 = (c >> 11) & 0x1F, g6 = (c >> 5) & 0x3F, b5 = c & 0x1F;
            // Bit replication, not a multiply: it is exact at both ends of the range (0 -> 0,
            // 31 -> 255) and needs no division.
            rgba[i * 4 + 0] = (uint8_t)((r5 << 3) | (r5 >> 2));
            rgba[i * 4 + 1] = (uint8_t)((g6 << 2) | (g6 >> 4));
            rgba[i * 4 + 2] = (uint8_t)((b5 << 3) | (b5 >> 2));
            rgba[i * 4 + 3] = 0xFF;
        }
    }
}

int main(void)
{
    setvbuf(stdout, nullptr, _IONBF, 0);

    // main.cpp setup(), in the same order, minus the hardware-only steps. board_drivers_init()
    // calls the Lvgl_Init() in preview_platform.cpp, which creates the offscreen display, and
    // leaves the splash on screen. Everything after it is finishBoot()'s, so the logo gets its
    // half second of real frames rather than being built over inside this call.
    setupRestSemaphore();
    beginSaveData();
    board_drivers_init();
    PWR_Init(); // waveshare_init() does this on the device, before the UI comes up

    // No main loop: the page drives oas_tick(). Returning from main() leaves the runtime alive
    // (EXIT_RUNTIME is off), so the exported functions stay callable.
    return 0;
}
