// Shadows ESP32_SHARED_LIBS/src/directdownload.h (which pulls WiFi/HTTPClient/Update) for the host UI preview.
// Keep UPDATE_STATUS identical to the real header.
#ifndef directdownload_h
#define directdownload_h

#include "Arduino.h"
#include "WiFi.h" // the real header pulls it in too, and ui_scrSettings.cpp relies on that
#include "user_defines.h"

#ifndef FIRMWARE_RELEASE_NAME
#define FIRMWARE_RELEASE_NAME "controller_ws2p8"
#endif

enum UPDATE_STATUS
{
    UPDATE_STATUS_NONE,
    UPDATE_STATUS_SUCCESS,
    UPDATE_STATUS_FAIL_WIFI_CONNECTION,
    UPDATE_STATUS_FAIL_VERSION_REQUEST,
    UPDATE_STATUS_FAIL_FILE_REQUEST,
    UPDATE_STATUS_FAIL_GENERIC,
    UPDATE_STATUS_FAIL_ALREADY_UP_TO_DATE,
    UPDATE_STATUS_FAIL_WIFI_PASSWORD,
    UPDATE_STATUS_FAIL_WIFI_NO_NETWORK,
    UPDATE_STATUS_FAIL_CORRUPT_DOWNLOAD,
    UPDATE_STATUS_FAIL_WEAK_CONNECTION,
    UPDATE_STATUS_FAIL_ROLLED_BACK,
    UPDATE_STATUS_FAIL_SECURE_CONNECTION
};

extern void setupdateResult(byte value);
extern byte getupdateResult();

void downloadUpdate(String SSID, String PASS, bool allowInsecure = false);
void checkUpdateRolledBack();

#endif
