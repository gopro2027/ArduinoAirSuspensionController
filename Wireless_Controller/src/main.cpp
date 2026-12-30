#include <Arduino.h>
#include <Preferences.h> // have to include it here or it isn't found in the shared libs

#if defined(OTA_SUPPORTED)
#include <directdownload.h>
#endif
#include <otarollback.h> // not behind OTA_SUPPORTED: any build may be running an unconfirmed image

#include <ui/ui.h>

#include "utils/touch_lib.h"
#include "utils/imu.h"
#include "utils/auto_rotate.h"
#include "utils/wake_on_movement.h"
#include "tasks/tasks.h"

#include "utils/util.h"
#include "boot_button.h"

#ifndef SCREEN_MODE_CIRCLE
#include "custom_car_storage.h"
#endif

SET_LOOP_TASK_STACK_SIZE(12*1024); // the default 1024*8 how now reached it's limit with lvgl. Need to increase accordingly. lv_timer_handler() is the culprit.

unsigned long dimScreenTime = 0;
bool dimmed = false;

void setup()
{

    Serial.begin(115200);
    
    // esp_bt_controller_mem_release(ESP_BT_MODE_BLE);
    esp_bt_controller_mem_release(ESP_BT_MODE_CLASSIC_BT); // should free a tad bit of memory
    // Serial.setDebugOutput(true);
    log_i("Board: %s", BOARD_NAME);
    log_i("CPU: %s rev%d, CPU Freq: %d Mhz, %d core(s)", ESP.getChipModel(), ESP.getChipRevision(), getCpuFrequencyMhz(), ESP.getChipCores());
    log_i("Free heap: %d bytes", ESP.getFreeHeap());
    log_i("Free PSRAM: %d bytes", ESP.getPsramSize());
    log_i("SDK version: %s", ESP.getSdkVersion());

    setupRestSemaphore();

    beginSaveData();

    // Check if in update mode and ignore everything else and just start the web server.
    if (getupdateMode())
    {
        setupdateMode(false);
        const bool allowInsecure = getotaInsecure();
        setotaInsecure(false); // applies to one update only
        Serial.println("Gonna try to download update");
    #if defined(OTA_SUPPORTED)
        downloadUpdate(getwifiSSID(), getwifiPassword(), allowInsecure);
    #else
        (void)allowInsecure;
    #endif
        return;
    }

    setup_tasks();

    board_drivers_init();

    // After board_drivers_init() because it owns I2C_Init(), and before ui_init() because the
    // settings screen asks imuAvailable() whether to show the auto rotate switch. The driver
    // itself is feature-agnostic; auto rotate is just its first consumer.
    imuInit();

#ifndef SCREEN_MODE_CIRCLE
    loadCustomImagesFromSpiffs();
#endif

#ifdef HAS_ROTARY_ENCODER
    knob_config_t knob_cfg = {
        .gpio_encoder_a = ENCODER_PIN_A,
        .gpio_encoder_b = ENCODER_PIN_B,
    };
    g_knob_handle = iot_knob_create(&knob_cfg);
    if (!g_knob_handle)
        log_e("Rotary encoder init failed");
#endif

    ui_init();

    setup_touchscreen_hook();

    dimScreenTime = millis() + getScreenDimTimeMs();

#if defined(OTA_SUPPORTED)
    checkUpdateRolledBack();
    byte updateResult = getupdateResult();
    if (updateResult != UPDATE_STATUS::UPDATE_STATUS_NONE)
    {
        switch (updateResult)
        {
        case UPDATE_STATUS::UPDATE_STATUS_FAIL_FILE_REQUEST:
            showDialog("Update failed (file request)", lv_color_hex(0xFF0000));
            currentScr->showMsgBox("Update failed", "There was an issue obtaining the firmware file", NULL, "OK", []() -> void {}, []() -> void {}, false);
            break;
        case UPDATE_STATUS::UPDATE_STATUS_FAIL_GENERIC:
            showDialog("Update failed (generic)", lv_color_hex(0xFF0000));
            currentScr->showMsgBox("Update failed", "Unknown error installing update", NULL, "OK", []() -> void {}, []() -> void {}, false);
            break;
        case UPDATE_STATUS::UPDATE_STATUS_FAIL_VERSION_REQUEST:
            showDialog("Update failed (version request)", lv_color_hex(0xFF0000));
            currentScr->showMsgBox("Update failed", "Could not retreive the version info", NULL, "OK", []() -> void {}, []() -> void {}, false);
            break;
        case UPDATE_STATUS::UPDATE_STATUS_FAIL_WIFI_CONNECTION:
            showDialog("Update failed (wifi connection)", lv_color_hex(0xFF0000));
            currentScr->showMsgBox("Update failed", "Could not connect to wifi network. Please check your wifi SSID and password", NULL, "OK", []() -> void {}, []() -> void {}, false);
            break;
        case UPDATE_STATUS::UPDATE_STATUS_FAIL_WIFI_PASSWORD:
            showDialog("Update failed (wifi password)", lv_color_hex(0xFF0000));
            currentScr->showMsgBox("Update failed", "The wifi network rejected the password. Please check your wifi password and try again", NULL, "OK", []() -> void {}, []() -> void {}, false);
            break;
        case UPDATE_STATUS::UPDATE_STATUS_FAIL_WIFI_NO_NETWORK:
            showDialog("Update failed (wifi not found)", lv_color_hex(0xFF0000));
            currentScr->showMsgBox("Update failed", "Could not find that wifi network. Please check your wifi SSID and that the network is in range", NULL, "OK", []() -> void {}, []() -> void {}, false);
            break;
        case UPDATE_STATUS::UPDATE_STATUS_FAIL_CORRUPT_DOWNLOAD:
            showDialog("Update failed (corrupt download)", lv_color_hex(0xFF0000));
            currentScr->showMsgBox("Update failed", "The downloaded firmware did not match its checksum, so it was not installed. Your device is untouched. Please try again", NULL, "OK", []() -> void {}, []() -> void {}, false);
            break;
        case UPDATE_STATUS::UPDATE_STATUS_FAIL_WEAK_CONNECTION:
            showDialog("Update failed (weak connection)", lv_color_hex(0xFF0000));
            currentScr->showMsgBox("Update failed", "The download timed out because of a weak or poor connection. Please move closer to your wifi and try again", NULL, "OK", []() -> void {}, []() -> void {}, false);
            break;
        case UPDATE_STATUS::UPDATE_STATUS_FAIL_ROLLED_BACK:
            showDialog("Update reverted", lv_color_hex(0xFF0000));
            currentScr->showMsgBox("Update reverted", "The new firmware did not start up correctly, so your device went back to the previous version", NULL, "OK", []() -> void {}, []() -> void {}, false);
            break;
        case UPDATE_STATUS::UPDATE_STATUS_FAIL_SECURE_CONNECTION:
            showDialog("Update failed (secure connection)", lv_color_hex(0xFF0000));
            currentScr->showMsgBox("Update failed", "Could not verify a secure connection to the update server. If this keeps happening, turn on Allow insecure update in the update settings and try again", NULL, "OK", []() -> void {}, []() -> void {}, false);
            break;
        case UPDATE_STATUS::UPDATE_STATUS_FAIL_ALREADY_UP_TO_DATE:
            showDialog("Update not needed", lv_color_hex(0xFFFF00));
            currentScr->showMsgBox("Update aborted", "You are already on the latest release", NULL, "OK", []() -> void {}, []() -> void {}, false);
            break;
        case UPDATE_STATUS::UPDATE_STATUS_SUCCESS:
        {
            showDialog("Update success!", lv_color_hex(0x00FF00));
            char buf[170];
            snprintf(buf, sizeof(buf), "Welcome to version %s!\nPlease check the manifold update status in the update section of settings to verify the manifold was updated successfully too.", EVALUATE_AND_STRINGIFY(RELEASE_VERSION));
            currentScr->showMsgBox("Update success!", buf, NULL, "OK", []() -> void {}, []() -> void {}, false);
            break;
        }
        default:
            // A status written by a newer firmware than this UI knows about.
            showDialog("Update failed (unknown)", lv_color_hex(0xFF0000));
            currentScr->showMsgBox("Update failed", "Unknown update status", NULL, "OK", []() -> void {}, []() -> void {}, false);
            break;
        }
        setupdateResult(0);
    }
#endif
    set_brightness(getBrightnessFloat());
    bootButtonInit();
}

// auto lv_last_tick = millis();
static int lastFreeHeap = 0;
static unsigned long lastMemLog = 0;

bool isScreenDimmed()
{
    return dimmed;
}

void wakeScreenFromDim() {
    auto const now = millis();
    if (dimmed)
    {
        set_brightness(getBrightnessFloat());
        dimmed = false;
    }
    dimScreenTime = now + getScreenDimTimeMs();
}

void loop()
{
    auto const now = millis();

    otaVerifyLoop();

    bootButtonFunctionality();

    // Dev memory logging every 5 seconds
    if (now - lastMemLog >= 5000) {
        lastMemLog = now;
        int currentFreeHeap = ESP.getFreeHeap();
        int delta = (lastFreeHeap > 0) ? (currentFreeHeap - lastFreeHeap) : 0;
        lastFreeHeap = currentFreeHeap;

        // Stack monitoring - get high water mark (minimum free stack space ever seen)
        // Low values (< 512 bytes) indicate risk of stack overflow
        UBaseType_t stackHighWaterMark = uxTaskGetStackHighWaterMark(NULL);

        printf("[MEM] Heap Free: %d | Min: %lu | MaxAlloc: %lu | Delta: %d | Stack Free: %u bytes\n",
              currentFreeHeap, ESP.getMinFreeHeap(), ESP.getMaxAllocHeap(), delta, stackHighWaterMark);
    }

    if (isTouched())
    {
        wakeScreenFromDim();
    }

    if (dimScreenTime < now && dimmed == false)
    {
        set_brightness(0.01f);
        dimmed = true;
    }

    // screen code
    screenLoop();
    dialogLoop();
    safetyModeMsgBoxCheck();

    // Rebuilds the whole UI when it fires, so it has to run on this task (LVGL is
    // single-threaded here) and outside any LVGL event callback.
    autoRotateLoop();

    // After the dim check above, so it sees the dim edge in the iteration it happens.
    wakeOnMovementLoop();


    // Update the ticker
    // lv_tick_inc(now - lv_last_tick);
    // lv_last_tick = now;
    // Update the UI
    // Sleep only until LVGL next needs to run, clamped to [1,5]ms so the BLE/Waveshare/IDLE
    // tasks always get CPU time. The upper clamp also covers LV_NO_TIMER_READY (UINT32_MAX).
    uint32_t lv_idle_ms = lv_timer_handler(); // ; was: lv_timer_handler() + fixed vTaskDelay(5)
    if (lv_idle_ms > 5)
        lv_idle_ms = 5;
    else if (lv_idle_ms < 1)
        lv_idle_ms = 1;
    vTaskDelay(pdMS_TO_TICKS(lv_idle_ms));
}
