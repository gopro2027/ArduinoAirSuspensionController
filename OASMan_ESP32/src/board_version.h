#ifndef board_version_h
#define board_version_h

#include <Arduino.h>

// Full table and rules for new revisions: PCB/ESP32_30PIN_PCB/HW_VERSION_revisions.md
// HW_VERSION divider: top resistor +3V3S -> GPIO39, bottom resistor GPIO39 -> GND. REV1+ use 0.1% resistors
// Ordered so checks like `boardRevision >= BOARD_V5_REV3` work
enum BoardRevision : uint8_t
{
    BOARD_PRE_V5 = 0, // v2-v4 builds, HW_VERSION not read
    BOARD_V5_REV0,    // top 100k (R167) / bottom 10k (R168), 0.300V, V5.0 board
    BOARD_V5_REV1,    // top 10.0k / bottom 1.21k, 0.356V
    BOARD_V5_REV2,    // top 10.0k / bottom 1.47k, 0.423V
    BOARD_V5_REV3,    // top 10.0k / bottom 1.74k, 0.489V
    BOARD_V5_REV4,    // top 10.0k / bottom 2.00k, 0.550V
    BOARD_V5_REV5,    // top 10.0k / bottom 2.37k, 0.632V
    BOARD_V5_REV6,    // top 10.0k / bottom 2.74k, 0.710V
    BOARD_V5_REV7,    // top 10.0k / bottom 3.16k, 0.792V
    BOARD_V5_REV8,    // top 10.0k / bottom 3.57k, 0.868V
    BOARD_V5_REV9,    // top 10.0k / bottom 4.12k, 0.963V
    BOARD_V5_REV10,   // top 10.0k / bottom 4.75k, 1.063V
    BOARD_V5_REV11,   // top 10.0k / bottom 5.49k, 1.170V
    BOARD_V5_REV12,   // top 10.0k / bottom 6.34k, 1.280V
    BOARD_V5_REV13,   // top 10.0k / bottom 7.32k, 1.395V
    BOARD_V5_REV14,   // top 10.0k / bottom 8.45k, 1.511V
    BOARD_V5_REV15,   // top 10.0k / bottom 9.76k, 1.630V
    BOARD_V5_REV16,   // top 10.0k / bottom 11.5k, 1.765V
    BOARD_V5_REV17,   // top 10.0k / bottom 14.0k, 1.925V
    BOARD_V5_REV18,   // top 10.0k / bottom 16.9k, 2.073V
    BOARD_V5_REV19,   // top 10.0k / bottom 21.0k, 2.235V
    BOARD_V5_REV20,   // top 10.0k / bottom 26.7k, 2.401V
};

extern BoardRevision boardRevision;
extern bool boardRevisionUnknown;  // reading matched no slot, boardRevision fell back to BOARD_V5_REV0
extern int boardRevisionMilliVolts; // raw HW_VERSION reading, -1 when not read

void detectBoardRevision();
inline BoardRevision getBoardRevision() { return boardRevision; }

#endif
