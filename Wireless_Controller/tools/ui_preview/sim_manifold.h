// Simulated manifold for the host UI preview: stands in for bt/ble.cpp's task, on the UI thread.
#pragma once

#include <stdint.h>

void simSetup();
/** Call every 10 ms of virtual time, like the BLE task loop. */
void simStep(uint32_t now);
/** Raise/clear a status bit, e.g. to screenshot a fault. */
void simSetStatusBit(int bit, bool on);
/** Turn on CONFIG_SAFETY_MODE in the manifold's config and push it, as after a safe boot. */
void simSetSafetyMode();
