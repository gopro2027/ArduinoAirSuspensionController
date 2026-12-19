#ifndef wheel_h
#define wheel_h

#include <Arduino.h>
#include <Wire.h>
#include <SPI.h>
#include <atomic>
#include <functional>
#include <user_defines.h>
#include "input_type.h"
#include "solenoid.h"
#include "compressor.h"
#include "manifoldSaveData.h"
#include "pressure_sensor.h"
#include "../aiPressureUtil.h" // getPredictedBagPressure / recordLearnSample

#define NUM_WHEEL_THREADS 4

class Wheel
{
private:
    // wheel.cpp
    InputType *pressurePin;
    InputType *levelSensorPin;
    byte thisWheelNum;

    float pressureValue;
    float levelValue;

    int s_AirIn;
    int s_AirOut;

    static std::atomic<bool> flagStartPressureGoalRoutine[NUM_WHEEL_THREADS];
    static std::atomic<bool> flagAbortPressureGoalRoutine[NUM_WHEEL_THREADS]; // set when a new goal replaces a running routine

    float readLevelSensorNormalized();

    // wheel_goal_routine.cpp
    byte pressureGoal;
    unsigned long routineStartTime;
    bool onlyAirUp = false;
    std::function<void()> onPressureGoalComplete;
    void goalRoutine();
    // Fine precision phase: short valve bursts to the exact pressure. True = landed on goal.
    bool achieveFineGoal();
    // Block until the reading holds within `band` for SETTLE_STABLE_MS, then return it (valves closed).
    double waitForStableReading(int band);
    // Open `valve` for `ms`, then close it. Used by the fine phase.
    void openValveForMs(Solenoid *valve, uint32_t ms);

    // wheel_stability.cpp
    // Sensorless levelling per-corner runtime state (see Wheel::heightsensorlessLevelling())
    float slLastSample = 0;             // pressure-stability window reference reading
    unsigned long slParkedSince = 0;    // when continuous parked state began (0 = not parked)
    unsigned long slLastInstabilityDetectedTimeMS = 0;    // when current pressure-stable window began (0 = none)
    // Baseline capture (see Wheel::sensorlessCaptureBaseline())
    bool slBaselineCaptured = false;       // directlySetPressure is valid: set by initPressureGoal, cleared only by a manual valve move // was: captured once per valve-close event
    byte directlySetPressure = 0; // maintain/sensorless target: the last goal from initPressureGoal, or the settled reading after a manual valve move // was: settled reading after any valve movement
    void trackParked();
    void trackPressureStability();
    void pressureCaptureBaseline();
    void markInstability(float current);

    // wheel_maintain.cpp
    unsigned long mpLastFailMs = 0; // maintain stationary tier: last failed initPressureGoal, for the retry cooldown
    unsigned long mpLowSince = 0; // maintain anti-leak: when the reading first fell below the leak line (0 = not below)
    void maintainPressure();
    bool antiLeak(bool heightMode, int minActivation, float current);
    void maintainSettledBaseline(bool heightMode, int minActivation, float current);

    // wheel_sensorless_levelling.cpp
    int8_t slSameDirCount = 0;          // signed run-length of same-direction corrections
    void heightsensorlessLevelling();

    // wheel_manual_offset_sample.cpp
    // Log an offset sample from a manual valve move (watched by valve state each Wheel::loop tick).
    void captureManualOffsetSample();
    bool manualValveWasOpen = false;
    bool manualUp = false;                // direction of the tracked manual move (picks the settle time)
    uint32_t manualSettleUntil = 0;       // while non-zero: valve closed, waiting to read the settled bag
    uint8_t manualFlowBag = 0, manualFlowTank = 0;
    SOLENOID_AI_INDEX manualAiIndex = AI_MODEL_UNDEFINED;

public:
    Wheel();
    Wheel(int solenoidInPin, int solenoidOutPin, InputType *pressurePin, InputType *levelSensorPin, byte thisWheelNum);
    bool initPressureGoal(int newPressure, std::function<void()> onComplete = nullptr);
    bool initPressureGoal(int newPressure, bool onlyAirUp, std::function<void()> onComplete = nullptr);
    void loop();
    void readInputs();
    float readLevelSensorRaw();
    float getSelectedInputValue();
    bool isActive();
    bool isPressureStable();
    bool hasBaseline() { return slBaselineCaptured; }
    Solenoid *getInSolenoid();
    Solenoid *getOutSolenoid();
};

// wheel_sync.cpp
void setupWheelLockSem();
void wheelThreadLock();
void wheelThreadUnlock();
void goalSyncJoin();
void goalSyncLeave();
void goalSyncBarrier(unsigned long timeoutMs);

// wheel_stability.cpp
bool isAnyWheelActive();
bool areAllWheelsStableThisInstant();
void resetValvesClosedTimer();
bool haveValvesBeenClosedForSomeTime(uint32_t additionalTimeMS = 0);
#endif
