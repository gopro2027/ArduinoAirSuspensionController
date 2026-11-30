#include "gps.h"
#include <user_defines.h>

#define GPS_MAX_DATA_AGE_MS 2000 // speed must have been updated with a good fix within this long
#define GPS_MIN_SATELLITES 5
#define GPS_MAX_HDOP 3.0
#define GPS_DEBUG_LOG_MS 5000

#ifdef GPS_RX_PIN

#include <TinyGPSPlus.h>

static TinyGPSPlus gps;
static volatile bool gpsHeard = false;
static volatile int lastSpeedMph = 0;
static volatile unsigned long lastAccurateSpeedMs = 0; // 0 = never had an accurate speed

void gpsInit()
{
    Serial2.setRxBufferSize(1024); // must be before begin, task_motion drains it every ~33ms
    Serial2.begin(GPS_BAUD, SERIAL_8N1, GPS_RX_PIN, GPS_TX_PIN);
}

void gpsLoop()
{
    while (Serial2.available() > 0)
    {
        gps.encode(Serial2.read());
    }

    if (!gpsHeard && gps.passedChecksum() > 0)
    {
        gpsHeard = true;
        Serial.println(F("GPS detected"));
    }

    bool goodFix = gps.location.isValid() && gps.location.age() < GPS_MAX_DATA_AGE_MS &&
                   gps.satellites.isValid() && gps.satellites.age() < GPS_MAX_DATA_AGE_MS && gps.satellites.value() >= GPS_MIN_SATELLITES &&
                   gps.hdop.isValid() && gps.hdop.age() < GPS_MAX_DATA_AGE_MS && gps.hdop.hdop() < GPS_MAX_HDOP;
    if (goodFix && gps.speed.isValid() && gps.speed.age() < GPS_MAX_DATA_AGE_MS)
    {
        lastSpeedMph = (int)gps.speed.mph();
        lastAccurateSpeedMs = millis() - gps.speed.age();
    }

    static unsigned long nextDebugLog = 0;
    if (gpsHeard && millis() >= nextDebugLog)
    {
        nextDebugLog = millis() + GPS_DEBUG_LOG_MS;
        log_i("GPS fix=%d sats=%u hdop=%.1f speed=%.1fmph accurate=%d",
              gps.location.isValid(), gps.satellites.value(), gps.hdop.hdop(), gps.speed.mph(), gpsHasAccurateFix());
    }
}

bool gpsSupported()
{
    return true;
}

bool gpsExists()
{
    return gpsHeard;
}

bool gpsHasAccurateFix()
{
    unsigned long last = lastAccurateSpeedMs;
    return last != 0 && millis() - last < GPS_MAX_DATA_AGE_MS;
}

int gpsGetSpeedMph()
{
    return lastSpeedMph;
}

#else

void gpsInit() {}
void gpsLoop() {}
bool gpsSupported() { return false; }
bool gpsExists() { return false; }
bool gpsHasAccurateFix() { return false; }
int gpsGetSpeedMph() { return 0; }

#endif
