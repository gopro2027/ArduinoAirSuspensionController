// Host stand-ins for everything the UI reaches that lives in files the preview doesn't compile:
// main.cpp, bt/ble.cpp, waveshare/, serial_image_upload.cpp, the ws2p8 drivers and the OTA code.
#include <Arduino.h>
#include <SPIFFS.h>
#include <WiFi.h>

#include <vector>

#include "NimBLEDevice.h"
#include "device_lib_exports.h"

HostSerial Serial;
HostESP ESP;
HostFS SPIFFS;
HostWiFi WiFi;

void delay(uint32_t) {}
void pinMode(int, int) {}
int digitalRead(int) { return HIGH; } // BOOT button released

// ---------------------------------------------------------------- ws2p8 drivers

static uint8_t backlight = 0;
static uint8_t panelRotation = 0;
void Backlight_Init() {}
void Set_Backlight(uint8_t light) { backlight = light; }
void LCD_Init() {}
void LCD_SetRotation(uint8_t r) { panelRotation = r; } // util.cpp's applyScreenRotation resizes the LVGL display itself
void I2C_Init() {}
float BAT_Get_Volts() { return 3.98f; }

// waveshare/waveshare.cpp
static char voltsString[] = "3.98V";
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
