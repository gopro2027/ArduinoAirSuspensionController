#ifndef gps_h
#define gps_h

#include <Arduino.h>

void gpsInit();            // open the GPS UART, v5 only (GPS_RX_PIN)
void gpsLoop();            // feed UART bytes to the NMEA parser, called from task_motion
bool gpsSupported();       // true if this board has the GPS (GPS_RX_PIN defined)
bool gpsExists();          // true once a valid NMEA sentence has been received
bool gpsHasAccurateFix();  // valid fix, enough satellites, low HDOP, speed updated recently
int gpsGetSpeedMph();      // last accurate speed, only meaningful while gpsHasAccurateFix()

#endif
