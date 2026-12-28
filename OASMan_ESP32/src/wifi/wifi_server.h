#ifndef wifi_server_h
#define wifi_server_h

#include <Arduino.h>
#include <BTOas.h>

// Wi-Fi client ids sit above every BLE connection handle (BLE LE handles are <= 0x0EFF)
#define WIFI_CLIENT_ID_BASE 0xF000
#define WIFI_MAX_CLIENTS 2

inline bool isWifiClient(uint16_t id)
{
    return id >= WIFI_CLIENT_ID_BASE;
}

// Called from the BTstack thread; never block
void wifiQueueRest(uint16_t client, BTOasPacket *packet);
void wifiQueueStatus(uint16_t client, const uint8_t *statusPacket);
void wifiKickClient(uint16_t client);

void task_wifi(void *parameters);

#endif
