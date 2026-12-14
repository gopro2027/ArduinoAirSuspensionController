// Fake WiFi scan for the host UI preview: an async scan that finishes with three networks.
#pragma once

#include <Arduino.h>

enum wifi_mode_t
{
    WIFI_OFF,
    WIFI_STA
};
#define WIFI_SCAN_RUNNING (-1)
#define WIFI_SCAN_FAILED (-2)

class HostWiFi
{
public:
    void mode(wifi_mode_t) {}
    int16_t scanNetworks(bool async = false, bool = false)
    {
        scanned_ = true;
        return async ? WIFI_SCAN_RUNNING : 3;
    }
    int16_t scanComplete() { return scanned_ ? 3 : WIFI_SCAN_FAILED; }
    String SSID(int i)
    {
        static const char *names[] = {"HomeNetwork", "Garage-5G", "Phone Hotspot"};
        return i >= 0 && i < 3 ? String(names[i]) : String();
    }
    int32_t RSSI(int i) { return -40 - 15 * i; }
    void scanDelete() { scanned_ = false; }

private:
    bool scanned_ = false;
};
extern HostWiFi WiFi;
