// Host stand-ins for everything the UI reaches that lives in files the preview doesn't compile:
// main.cpp, bt/ble.cpp, waveshare/, serial_image_upload.cpp, the ws2p8 drivers and the OTA code.
#include <Arduino.h>
#include <SPIFFS.h>
#include <WiFi.h>

#include <vector>

#include "NimBLEDevice.h"
#include "boot_button.h"      // BootButtonPin, for digitalRead()
#include "device_lib_exports.h"
#include "preview_platform.h"           // previewSetBootButton(), previewSetPowerKey()
#include "waveshare/PWR_Key.h"            // onWakeup(), and the hooks overridden below
#include "waveshare/board_driver_util.h"  // set_brightness()

HostSerial Serial;
HostESP ESP;
HostFS SPIFFS;
HostWiFi WiFi;

void delay(uint32_t) {}
void pinMode(int, int) {}

// The BOOT button. On the device the pin idles HIGH under a pull-up and is pulled LOW while the
// button is held, so that is what digitalRead() reports here; bootButtonFunctionality() reads it
// every loop and never learns it is not a pin.
static bool bootButtonDown = false;
void previewSetBootButton(bool down) { bootButtonDown = down; }
int digitalRead(int pin) { return (pin == BootButtonPin && bootButtonDown) ? LOW : HIGH; }

// ---------------------------------------------------------------- ws2p8 drivers

static uint8_t backlight = 0;
static uint8_t panelRotation = 0;
void Backlight_Init() {}
void Set_Backlight(uint8_t light) { backlight = light; }
void LCD_Init() {}
void LCD_SetRotation(uint8_t r) { panelRotation = r; } // util.cpp's applyScreenRotation resizes the LVGL display itself
void I2C_Init() {}

// The cell voltage the preview reports. On the device this is an ADC reading; here it is one
// healthy mid-charge cell, so the status bar sits in its normal state rather than a warning one.
static const float kPreviewBatteryVolts = 3.98f;
float BAT_Get_Volts() { return kPreviewBatteryVolts; }

// ---------------------------------------------------------------- waveshare/PWR_Key.cpp

// The power key. PWR_Loop() runs here for real and decides what a press means -- under half a
// second is sleep, a second or more is shutdown, and either acts on release. What it cannot do is
// carry the decision out: a wasm module has no light sleep to block in and no deep sleep to
// reboot out of. So the two lifecycle hooks, weak in PWR_Key.cpp for exactly this, are replaced
// below with ones that record what was decided and leave the acting to the host.
static bool powerKeyDown = false;
static int powerState = 0; // 0 running, 1 asleep, 2 shut down

// The latch and the wake sources are the board's power management, which the preview has none of.
void power_key_setup() {}
bool power_key_pressed() { return powerKeyDown; }
void power_latch_on() {}
void power_latch_off() {}
void power_enable_wakeup_lightsleep() {}
void power_disable_wakeup_lightsleep() {}
void power_enable_wakeup_deepsleep() {}

int previewPowerState() { return powerState; }
uint8_t previewBacklight() { return backlight; }

void previewSetPowerKey(bool down)
{
    bool const was = powerKeyDown;
    powerKeyDown = down;
    // On the device the CPU resumes inside Fall_Asleep(), where esp_light_sleep_start() returns
    // and onWakeup() follows it. Here Fall_Asleep() returned immediately, so the press that would
    // have woken the chip runs that path instead. The key is marked down first, so onWakeup()
    // takes its "woken by the key" branch rather than the ten-minute-timer one, which shuts down.
    if (down && !was && powerState == 1)
    {
        powerState = 0;
        onWakeup();
    }
}

void Fall_Asleep(void)
{
    log_i("Falling asleep");
    disconnect(false);
    set_brightness(0);
    powerState = 1;
}

void Shutdown(void)
{
    log_i("Shutting down");
    set_brightness(0);
    powerState = 2;
}

// waveshare/waveshare.cpp
//
// waveshare_loop() is not part of the preview build, so the string it would maintain is set here
// instead. On the device that loop runs the cell voltage through a Li-ion discharge curve and
// formats a PERCENTAGE -- "78%" -- never a voltage. statusbar.cpp reads the string back with
// atoi() to choose the battery icon and its colour, so a string of any other shape parses as its
// leading digits: "3.98V" came out as 3, which painted an empty red battery on a perfectly
// healthy cell. kPreviewBatteryVolts interpolates to 78% on that curve.
static char voltsString[] = "78%";
char *getBatteryVoltageString() { return voltsString; }
bool isBatteryCharging() { return false; }

// ---------------------------------------------------------------- main.cpp

bool isScreenDimmed() { return false; }
void wakeScreenFromDim() {}

// ---------------------------------------------------------------- bt/ble.cpp

std::vector<ble_addr_t> authblacklist;
const char *ble_getMAC() { return "aa:bb:cc:dd:ee:ff"; }
void disconnect(bool) { printf("[HOST] disconnect() requested (ignored)\n"); }

// ---------------------------------------------------------------- serial_image_upload.cpp

bool serialImageUploadRun()
{
    printf("[HOST] serialImageUploadRun() (no serial on host)\n");
    return false;
}

// ---------------------------------------------------------------- OTA (directdownload.cpp, otarollback.cpp)

void downloadUpdate(String, String, bool) { printf("[HOST] downloadUpdate() (ignored)\n"); }
void checkUpdateRolledBack() {}
void otaVerifyLoop() {}
bool otaVerifyIsPending() { return false; }
void otaVerifyConfirmNow() {}
