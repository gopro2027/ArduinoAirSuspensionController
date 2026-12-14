// Just enough NimBLE for bt/ble.h and ui_scrSettings.h to parse on the host UI preview.
#pragma once

#include <stdint.h>

struct ble_addr_t
{
    uint8_t type;
    uint8_t val[6];
};

class BLERemoteService;
class BLERemoteCharacteristic;
