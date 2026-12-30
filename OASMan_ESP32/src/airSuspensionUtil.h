#ifndef airSuspensionUtil_h
#define airSuspensionUtil_h

#include <user_defines.h>
#include "components/manifold.h"
#include "components/compressor.h"
#include "components/wheel.h"
#include "components/AuxillaryOutput.h"
#include "manifoldSaveData.h"
#include "sampleReading.tcc"
#include "components/rf_receiver.h"
#include <FastLED.h>
#include "board_version.h"
#include "components/motion_detect.h"
#include "components/gps.h"

extern InputType *pressureInputs[5];
extern Manifold *manifold;
extern Compressor *compressor;
extern AuxillaryOutput *auxillaryOutput;
extern Wheel *wheel[4];
extern RfReceiver *rfReceiver;
extern bool forceShutoff;

extern Adafruit_ADS1115 ADS1115A;
extern Adafruit_ADS1115 ADS1115B;
extern Adafruit_ADS1115 ADS1115C;
extern Adafruit_ADS1115 ADS1115D;
extern bool ADS1115A_exists;
extern bool ADS1115B_exists;
extern bool ADS1115D_exists;

Manifold *getManifold();
Compressor *getCompressor();
AuxillaryOutput *getAuxillaryOutput();
Wheel *getWheel(int i);
void initializeADS();
void setupManifold();
void loadProfileAirUp(int profileIndex); // wheel_goal_routine.cpp
void accessoryWireSetup();
void accessoryWireLoop();
void ebrakeWireSetup();
void ebrakeWireLoop();
bool isEBrakeOn();
void notifyKeepAlive();
bool isVehicleOn();
bool isVehicleInAStableState();                                  // vehicle_state.cpp
bool isVehicleDefinitelyParked(bool requireBothCarOffAndEbrake); // vehicle_state.cpp
bool isVehicleOffFor(unsigned long ms);
bool isEBrakeOnFor(unsigned long ms);
bool isKeepAliveTimerExpired();
void batteryVoltageLoop();
uint16_t getBatteryMilliVolts();
namespace PressureSensorCalibration // pressure_sensor_calibration.cpp
{
    void learnPressureSensorsRoutine();
}

void setupLEDs();
extern int getBLEConnectedClientCount();                       // defined in ble.h
#endif
