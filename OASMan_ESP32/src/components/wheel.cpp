#include "wheel.h"
#include "manifold.h"

#define NUM_WHEEL_THREADS 4
std::atomic<bool> flagStartPressureGoalRoutine[NUM_WHEEL_THREADS];
std::atomic<bool> flagAbortPressureGoalRoutine[NUM_WHEEL_THREADS]; // set when a new goal replaces a running routine

void wheelThreadLock();
void wheelThreadUnlock();

extern bool isVehicleInAStableState(); // defined in airSuspensionUtil.cpp
extern bool isAnyWheelActive();            // defined in airSuspensionUtil.cpp

int getMinValveOpenPSI()
{
    return 0;
}

Wheel::Wheel() {}

Wheel::Wheel(int solenoidInPin, int solenoidOutPin, InputType *pressurePin, InputType *levelSensorPin, byte thisWheelNum)
{
    this->pressurePin = pressurePin;
    this->levelSensorPin = levelSensorPin;
    this->thisWheelNum = thisWheelNum;
    this->s_AirIn = solenoidInPin;
    this->s_AirOut = solenoidOutPin;
    this->pressureValue = 0;
    this->pressureGoal = 0;
    this->routineStartTime = 0;
    // this->flagStartPressureGoalRoutine = false;
    flagStartPressureGoalRoutine[thisWheelNum] = false;
    flagAbortPressureGoalRoutine[thisWheelNum] = false;
}

Solenoid *Wheel::getInSolenoid()
{
    return getManifold()->get(this->s_AirIn);
}

Solenoid *Wheel::getOutSolenoid()
{
    return getManifold()->get(this->s_AirOut);
}

InputType *Wheel::getPressurePin()
{
    return this->pressurePin;
}

float analogToRange(int nativeAnalogValue)
{
    float floored = float(nativeAnalogValue) - pressureZeroAnalogValue;  // chop off the 0 value
    float totalRange = pressureMaxAnalogValue - pressureZeroAnalogValue; // get the total analog voltage difference between min and max
    float normalized = floored / totalRange;                             // 0 to 1 where 0 is 0psi and 1 is max psi
    return normalized;
}

float analogToPressure(int nativeAnalogValue)
{
    return analogToRange(nativeAnalogValue) * getpressureSensorMax(); // multiply out 0 to 1 by our max psi
}

float analogToHeightPercentage(int nativeAnalogValue)
{
    return analogToRange(nativeAnalogValue) * getHeightSensorMax(); // multiply out 0 to 1 by 100 to get a percentage
}

// Testing function, convert pressure value back to analog value, exact reverse of analogToPressure
float pressureToAnalog(float psi)
{
    float totalRange = pressureMaxAnalogValue - pressureZeroAnalogValue; // get the total analog voltage difference between min and max
    return (psi / getpressureSensorMax()) * totalRange + pressureZeroAnalogValue;
}

float readPinPressure(InputType *pin, bool heightMode)
{
    if (heightMode == false)
    {
        return analogToPressure(pin->analogRead());
    }
    else
    {
        return analogToHeightPercentage(pin->analogRead());
    }
}

// Raw (pre-normalization, pre-invert) height sensor reading, used to capture calibration points
float Wheel::readLevelSensorRaw()
{
    return readPinPressure(this->levelSensorPin, true);
}

// Normalize a raw 0-100 height reading into 0-100 between the per-wheel calibrated
// min/max points. Defaults (min=0, max=100) make this an identity mapping.
float Wheel::readLevelSensorNormalized()
{
    float calMin = getheightCalMin(this->thisWheelNum);
    float calMax = getheightCalMax(this->thisWheelNum);

    float reading = this->readLevelSensorRaw(); // always 0 to 100

    bool inverted = calMin > calMax;

    if (inverted) {
        float tmp = calMin;
        calMin = calMax;
        calMax = tmp;
    }

    float range = calMax - calMin;
    
    if (fabsf(range) < 0.001f)
    {
        return reading; // degenerate calibration, skip normalization
    }
    float normalized = ((reading - calMin) / range) * getHeightSensorMax();
    if (normalized < 0.0f)
    {
        normalized = 0.0f;
    }
    if (normalized > getHeightSensorMax())
    {
        normalized = getHeightSensorMax();
    }
    if (inverted) {
        normalized = getHeightSensorMax() - normalized;
    }
    return normalized;
}

void Wheel::readInputs()
{
    this->pressureValue = readPinPressure(this->pressurePin, false);
    if (getheightSensorMode())
    {
        this->levelValue = readLevelSensorNormalized();
    }
}

float Wheel::getSelectedInputValue()
{
    float value = getheightSensorMode() ? this->levelValue : this->pressureValue;
    if (value < 0)
    {
        return 0;
    }
    else
    {
        return value;
    }
}

bool Wheel::isActive()
{
    return getInSolenoid()->isOpen() || getOutSolenoid()->isOpen() || flagStartPressureGoalRoutine[thisWheelNum].load();
}

bool Wheel::initPressureGoal(int newPressure, bool onlyAirUp, std::function<void()> onComplete)
{

    if (newPressure > (getheightSensorMode() ? getHeightSensorMax() * 1.03f : getbagMaxPressure()))
    {
        // hardcode not to go above set psi
        return false;
    }
    int pressureDif = newPressure - this->getSelectedInputValue(); // negative if airing out, positive if airing up
    if (abs(pressureDif) > getMinValveOpenPSI())
    {
        // okay we need to set the values, but only if we are airing out or if the tank has more pressure than what is currently in the bags
        bool tankIsLowerThanBag = false;
        if (getheightSensorMode() == false)
        {
            // it's in pressure mode, check if tank is less than whats currently in the bag and if it is then tankIsLowerThanBag is true.
            // we don't care about the goal because we still want to try to reach the goal even if the tank isn't capable. We do care if tank is more than the bag though because if it's less than the bag then it will actually air out.
            if (getCompressor()->getTankPressure() < this->getSelectedInputValue())
            {
                tankIsLowerThanBag = true;
            }
        }
        if (pressureDif < 0 || !tankIsLowerThanBag)
        {
            wheelThreadLock();
            if (flagStartPressureGoalRoutine[thisWheelNum].load())
            {
                flagAbortPressureGoalRoutine[thisWheelNum] = true; // abort the running routine so it restarts on the new goal
            }
            this->pressureGoal = newPressure;
            this->routineStartTime = millis();
            this->onlyAirUp = onlyAirUp;
            this->onPressureGoalComplete = onComplete;
            this->directlySetPressure = (byte)newPressure; // the user's goal is the maintain target, even if the routine lands short
            this->slBaselineCaptured = true;
            flagStartPressureGoalRoutine[thisWheelNum] = true;
            wheelThreadUnlock();
            return true;
        }
    }
    return false;
}

bool Wheel::initPressureGoal(int newPressure, std::function<void()> onComplete)
{
    return this->initPressureGoal(newPressure, false, onComplete);
}

// height sensor: AA-ROT-120 https://www.aliexpress.us/item/3256807527882480.html https://www.amazon.com/Height-Sensor-Suspension-Leveling-AA-ROT-120/dp/B08DJ3HX1B https://www.aliexpress.us/item/3256806751644782.html
// Output voltage UA:0.5-4.5

int wheelLoopBittset = 0;

static SemaphoreHandle_t wheelLockSem;
void setupWheelLockSem()
{
    wheelLockSem = xSemaphoreCreateMutex();
}

void wheelThreadLock()
{
    while (xSemaphoreTake(wheelLockSem, 1) != pdTRUE)
    {
        delay(1);
    }
}

void wheelThreadUnlock()
{
    xSemaphoreGive(wheelLockSem);
}

static int goalSyncClubSize = 0;
static int goalSyncWaiting = 0;
static int goalSyncGeneration = 0;

// Barrier wait cap (backstop only). INVARIANT: a wheel only ever waits at the barrier with its valve
// CLOSED, so waiting is always harmless; the cap just exceeds the slowest single fill (~5000ms).
// Full rationale: docs/goal-sync-barrier.md.
#ifndef GOAL_SYNC_BARRIER_TIMEOUT_MS
#define GOAL_SYNC_BARRIER_TIMEOUT_MS 6000 // was: split 6000 (pressure) / 100 (height)
#endif

static void goalSyncJoin()
{
    wheelThreadLock();
    goalSyncClubSize++;
    wheelThreadUnlock();
}

static void goalSyncLeave()
{
    wheelThreadLock();
    if (goalSyncClubSize > 0)
    {
        goalSyncClubSize--;
    }
    if (goalSyncWaiting > 0 && (goalSyncClubSize == 0 || goalSyncWaiting >= goalSyncClubSize))
    {
        goalSyncWaiting = 0;
        goalSyncGeneration++;
    }
    wheelThreadUnlock();
}

static void goalSyncBarrier(unsigned long timeoutMs)
{
    wheelThreadLock();
    const int gen = goalSyncGeneration;
    goalSyncWaiting++;
    if (goalSyncClubSize > 0 && goalSyncWaiting >= goalSyncClubSize)
    {
        goalSyncWaiting = 0;
        goalSyncGeneration++;
        wheelThreadUnlock();
        return;
    }
    wheelThreadUnlock();

    const unsigned long startMs = millis();
    for (;;)
    {
        wheelThreadLock();
        bool done = (goalSyncGeneration != gen);
        if (!done && goalSyncClubSize > 0 && goalSyncWaiting >= goalSyncClubSize)
        {
            goalSyncWaiting = 0;
            goalSyncGeneration++;
            done = true;
        }
        if (!done && goalSyncClubSize == 0)
        {
            goalSyncWaiting = 0;
            goalSyncGeneration++;
            done = true;
        }
        if (!done && (millis() - startMs) >= timeoutMs)
        {
            goalSyncWaiting = 0;
            goalSyncGeneration++;
            done = true;
        }
        wheelThreadUnlock();
        if (done)
        {
            return;
        }
        delay(1);
    }
}

static const int8_t FLOW_NONE = 0;
static const int8_t FLOW_UP = 1;
static const int8_t FLOW_DOWN = -1;

// Per-mode tuning: pressure works in psi, level in height %. Everything else in the loop is shared.
struct ModeTuning
{
    int deadband;
    int settleBand;
    int fineThreshold;
    double fineMsPerUnit;
    double fineMinMs;
    double fineMaxMs;
};

static ModeTuning getModeTuning(bool heightMode)
{
    if (heightMode)
    {
        return {LEVEL_DEADBAND_PERCENTAGE, SETTLE_STABLE_BAND_LEVEL, FINE_PULSE_THRESHOLD_LEVEL,
                FINE_PULSE_MS_PER_LEVEL, FINE_PULSE_MIN_MS_LEVEL, FINE_PULSE_MAX_MS_LEVEL};
    }
    return {PRESSURE_DEADBAND_PSI, SETTLE_STABLE_BAND_PSI, FINE_PULSE_THRESHOLD_PSI,
            FINE_PULSE_MS_PER_PSI, FINE_PULSE_MIN_MS, FINE_PULSE_MAX_MS};
}

// Block until the selected input reading holds within `band` for SETTLE_STABLE_MS (SETTLE_MAX_WAIT_MS
// backstop); returns the final reading. Valve(s) must already be closed -- this IS the true settled value.
double Wheel::waitForStableReading(int band)
{
    const uint32_t start = millis();
    this->readInputs();
    double reference = this->getSelectedInputValue();
    uint32_t stableSince = millis();
    for (;;)
    {
        delay(1);
        this->readInputs();
        double v = this->getSelectedInputValue();
        if (fabs(v - reference) > (double)band)
        {
            reference = v; // still moving -> restart the stability window
            stableSince = millis();
        }
        if (millis() - stableSince >= SETTLE_STABLE_MS)
        {
            return v; // held steady long enough -> settled
        }
        if (millis() - start >= SETTLE_MAX_WAIT_MS)
        {
            return v; // backstop: never block on a settle forever
        }
    }
}

// Open `valve` for `ms`, then close it. Used by the fine phase.
void Wheel::openValveForMs(Solenoid *valve, uint32_t ms)
{
    valve->open();
    delay(ms);
    valve->close();
}

// Precision (fine) phase: hone in on the EXACT goal with short valve bursts read off the accurate
// valve-closed reading. Bursts start sized to the error and shrink by FINE_PULSE_OVERSHOOT_SHRINK each time
// the reading crosses the goal (anti-oscillation). No thread sync (bursts are quick and local). Runs in both
// modes -- only the tuning differs. Exit conditions + full design: AI_TRAINING.md.
bool Wheel::achieveFineGoal()
{
    const ModeTuning modeTune = getModeTuning(getheightSensorMode());
    int8_t prevDir = FLOW_NONE;
    double burstMs = 0.0;
    bool sized = false;
    int stallCount = 0;
    int lastErr = 0;

    for (;;)
    {
        if (millis() > this->routineStartTime + ROUTINE_TIMEOUT_MS || flagAbortPressureGoalRoutine[thisWheelNum].load())
        {
            return false;
        }

        double trueVal = this->waitForStableReading(modeTune.settleBand);
        int err = this->pressureGoal - (int)lround(trueVal);
        if (abs(err) <= modeTune.deadband)
        {
            return true; // landed on goal (deadband 0 -> exact value)
        }

        int8_t dir = (err > 0) ? FLOW_UP : FLOW_DOWN;
        if (dir == FLOW_DOWN && this->onlyAirUp)
        {
            return true; // air-up-only goal (maintain anti-leak) never vents; accept where we are
        }

        // Stuck detector: the true reading isn't moving between bursts (tank/bag exhausted) -> give up rather
        // than pulse to the routine timeout. Reset whenever it does move (normal convergence / crossings).
        if (sized && err == lastErr)
        {
            if (++stallCount >= FINE_PULSE_MAX_TRIES)
            {
                return false;
            }
        }
        else
        {
            stallCount = 0;
        }
        lastErr = err;

        if (!sized)
        {
            burstMs = (double)abs(err) * modeTune.fineMsPerUnit; // start proportional to the remaining error
            if (burstMs < modeTune.fineMinMs) burstMs = modeTune.fineMinMs;
            if (burstMs > modeTune.fineMaxMs) burstMs = modeTune.fineMaxMs;
            sized = true;
        }
        else if (dir != prevDir)
        {
            burstMs *= FINE_PULSE_OVERSHOOT_SHRINK; // crossed the goal -> damp the oscillation
            if (burstMs < 1.0)
            {
                return false; // can't resolve any finer than this
            }
        }
        prevDir = dir;

        Solenoid *valve = (dir == FLOW_UP) ? getInSolenoid() : getOutSolenoid();
        (dir == FLOW_UP ? getOutSolenoid() : getInSolenoid())->close();
        bool canOpen = true;
#if SIX_VALVE_MANIFOLD == true
        canOpen = getManifold()->canOpenDirectionSixValveThreadSafe(valve);
#endif
        if (canOpen)
        {
            this->openValveForMs(valve, (uint32_t)burstMs);
        }
        else
        {
            delay(1); // couldn't open (six-valve contention) -> yield and retry
        }
    }
}

// Coarse closed-loop control shared by pressure and level mode: commit a direction from the true
// (valve-closed) reading, hold the valve open while the learned model recovers the true value from the
// live reading, close at goal, settle, and re-decide (bidirectional). Near goal it hands off to
// achieveFineGoal for the exact landing. Both modes learn and predict through the same 4 models -- the
// stored samples just hold height % instead of psi while in level mode. Full design: AI_TRAINING.md.
void Wheel::goalRoutine() {
    if (flagStartPressureGoalRoutine[thisWheelNum].load())
    {
        delay(100); // wait for all threads to sync on first call

        int8_t dir = FLOW_NONE;                // committed coarse move direction
        Solenoid *valve = nullptr;
        SOLENOID_AI_INDEX aiIndex = AI_MODEL_UNDEFINED;
        bool valveWasOpened = false;
        uint8_t sampleRawBag = 0, sampleRawTank = 0; // flowing readings captured at close

        goalSyncJoin();

        for (;;)
        {
            const bool heightMode = getheightSensorMode();
            const ModeTuning modeTune = getModeTuning(heightMode);

            // 10 second timeout in case the tank doesn't have enough air, a sensor is stuck, etc.
            if (millis() > this->routineStartTime + ROUTINE_TIMEOUT_MS || flagAbortPressureGoalRoutine[thisWheelNum].load())
            {
                break;
            }

            this->readInputs();

            if (dir == FLOW_NONE)
            {
                // Valve is closed here, so the reading is the TRUE value. Decide: finish, hand off to the
                // fine precision phase, or commit a coarse fill/dump direction.
                int rawDif = this->pressureGoal - (int)lround(this->getSelectedInputValue());
                if (abs(rawDif) <= modeTune.deadband)
                {
                    break; // at goal
                }
                // Near goal the live-reading prediction can't land precisely, so hand off to the fine
                // burst routine, which works only off accurate valve-closed readings.
                if (abs(rawDif) <= modeTune.fineThreshold)
                {
                    this->achieveFineGoal();
                    break;
                }
                if (rawDif > 0)
                {
                    dir = FLOW_UP;
                }
                else if (!this->onlyAirUp)
                {
                    dir = FLOW_DOWN;
                }
                else
                {
                    break;
                }
                valve = (dir == FLOW_UP) ? getInSolenoid() : getOutSolenoid();
                (dir == FLOW_UP ? getOutSolenoid() : getInSolenoid())->close();
                aiIndex = valve->getAIIndex();
            }

            // Coarse drive: hold the valve open and recover the true value from the live reading; stop when
            // it reaches goal.
            double raw = this->getSelectedInputValue();
            double rawTank = getCompressor()->readTankPressureNow();
            double actual = getPredictedBagPressure(aiIndex, raw, rawTank);

            bool reached = (dir == FLOW_UP) ? (actual >= this->pressureGoal - modeTune.deadband)
                                            : (actual <= this->pressureGoal + modeTune.deadband);
            // In-loop safety ceiling (pressure mode only): never fill past the bag max.
            // TODO: Have this bag pressure check for height mode too. Future improvement.
            bool overCeiling = !heightMode && (dir == FLOW_UP) && (actual >= (double)getbagMaxPressure());

            if (reached || overCeiling)
            {
                valve->close();
                // remember the flowing readings for the offset sample logged after the settle
                sampleRawBag = (uint8_t)lround(raw);
                sampleRawTank = (uint8_t)lround(rawTank);
                if (overCeiling)
                {
                    break; // safety: stop now, no settle/verify
                }
                // Rendezvous with the valve GUARANTEED closed (INVARIANT: never wait at the barrier with a
                // valve open). A corner that reaches goal early blocks here -- valve closed, harmless -- until
                // every other active corner has also closed; corners still flowing haven't reached this line.
                goalSyncBarrier(GOAL_SYNC_BARRIER_TIMEOUT_MS);

                // Settle to a stable true reading, log the offset sample, then re-decide (bidirectional:
                // continue, reverse, or -- next iteration -- hand off to the fine phase).
                double settled = this->waitForStableReading(modeTune.settleBand);
                if (valveWasOpened)
                {
                    recordLearnSample(aiIndex, sampleRawBag, (uint8_t)lround(settled), sampleRawTank);
                }
                valveWasOpened = false;
                dir = FLOW_NONE;
            }
            else
            {
                bool canOpen = true;
#if SIX_VALVE_MANIFOLD == true
                canOpen = getManifold()->canOpenDirectionSixValveThreadSafe(valve);
#endif
                if (canOpen)
                {
                    valve->open();
                    valveWasOpened = true;
                }
            }

            // Always yield the CPU each tick (the flow-based loop has no other built-in delay).
            delay(1);
        }

        // Close both valves before the exit rendezvous so this thread never waits at the
        // barrier with a valve open (the routine-timeout break above can fire mid-fill).
        getInSolenoid()->close();
        getOutSolenoid()->close();

        // Rendezvous: every active corner has finished the main routine and closed its valves -> all idle.
        // Only sync up if we aren't being qued to abort though, because for example if 3 corners are aborting and one isn't, we don't want those 3 that are aborting to wait up here for 6 seconds while the one that didn't have flagAbortPressureGoalRoutine set never finishes.
        // So this check here ensures that an aborted thread is given the fast pass through and does not trigger hit sync barriers.
        if (!flagAbortPressureGoalRoutine[thisWheelNum].load())
        {
            goalSyncBarrier(GOAL_SYNC_BARRIER_TIMEOUT_MS);
        }

        // Final cross-corner re-check: a sibling finishing later can nudge an already-done corner (through
        // the shared manifold in pressure mode, through the chassis in level mode), so with everyone idle,
        // re-read and re-correct for FINAL_RECHECK_ROUNDS synchronized rounds (a barrier per round keeps the
        // reads clean). See AI_TRAINING.md.
        const ModeTuning modeTune = getModeTuning(getheightSensorMode());
        for (int rc = 0; rc < FINAL_RECHECK_ROUNDS && !flagAbortPressureGoalRoutine[thisWheelNum].load(); rc++)
        {
            double trueVal = this->waitForStableReading(modeTune.settleBand);
            if (abs(this->pressureGoal - (int)lround(trueVal)) > modeTune.deadband)
            {
                this->achieveFineGoal();
            }
            getInSolenoid()->close();
            getOutSolenoid()->close();
            goalSyncBarrier(GOAL_SYNC_BARRIER_TIMEOUT_MS); // re-sync (all idle) before the next round's read
        }

        // goalRoutine blocks this thread, so reset sensorless baseline / instability manually.
        this->slValvesClosedSince = millis(); // keep the goal as the baseline, just restart the settle window
        markInstability(this->getSelectedInputValue());

        goalSyncLeave();

        std::function<void()> cb = nullptr;
        wheelThreadLock();
        if (!flagAbortPressureGoalRoutine[thisWheelNum].exchange(false)) // aborted: leave the start flag set so the next loop restarts on the new goal
        {
            flagStartPressureGoalRoutine[thisWheelNum] = false;
            cb.swap(this->onPressureGoalComplete);
        }
        wheelThreadUnlock();

        if (cb)
        {
            cb(); // called unlocked: the callback may call initPressureGoal
        }
    }
}

void Wheel::maintainPressure() {
    #if BOARD_ALWAYS_ON_ACC_UNUSED_USE_BT_CONN_AS_VEHICLE_ON 
    if (!isVehicleOn())
    {
        return;
    }
    #endif

    // Maintain: stationary tier corrects both ways once parked; anti-leak tier airs up (only) right away on a big drop.
    if (!getmaintainPressure() || this->isActive())
    {
        this->mpLowSince = 0;
        return; // feature is disabled or the wheel is active, so return here
    }

    const bool heightMode = getheightSensorMode();
    const int minActivation = heightMode ? MAINTAIN_PRESSURE_MIN_ACTIVATION_LEVEL : MAINTAIN_PRESSURE_MIN_ACTIVATION_PSI;
    const float current = this->getSelectedInputValue();

    if (this->antiLeak(heightMode, minActivation, current)) return; // below the leak line (confirming or just fired) -> anti-leak wins, skip the parked tier
    this->maintainSettledBaseline(heightMode, minActivation, current);
}

// Anti-leak tier: returns true while the corner is below the leak line (the parked tier is skipped).
bool Wheel::antiLeak(bool heightMode, int minActivation, float current)
{
    // Target is the settled baseline, or the last goal if the bag never settles (a leaking bag rarely does).
    int leakTarget = 0;
    if (this->slBaselineCaptured)                      leakTarget = this->directlySetPressure;
    else if (haveValvesBeenClosedForSomeTime(10000))   leakTarget = this->pressureGoal;

    // Sustained big drop -> air up now, no stability wait. Never vents, never auto-disables.
    if (leakTarget > minActivation && (leakTarget - current /*dif*/) >= (heightMode ? ANTI_LEAK_THRESHOLD_LEVEL : ANTI_LEAK_THRESHOLD_PSI))
    {
        if (this->mpLowSince == 0)     this->mpLowSince = millis();
        else if (millis() - this->mpLowSince >= ANTI_LEAK_CONFIRM_MS)
        {
            this->mpLowSince = 0; // re-arm: a failed init (e.g. tank below bag) retries after another confirm window
            if (!this->initPressureGoal(leakTarget, true))   Serial.println("Maintain anti-leak: failed to init pressure goal, will retry");
        }
        return true;
    }
    this->mpLowSince = 0;
    return false;
}

// Stationary tier: only on a real settled baseline, small deviation either way, once parked long enough and settled.
void Wheel::maintainSettledBaseline(bool heightMode, int minActivation, float current)
{
    if (!this->slBaselineCaptured || this->directlySetPressure <= minActivation)
    {
        return;
    }
    float dif = this->directlySetPressure - current; // positive = below target
    bool parkedLongEnough = (millis() - this->slParkedSince) >= SENSORLESS_LEVEL_PARKED_DWELL_MS; // trackParked() resets this whenever not stationary
    bool retryReady = (millis() - this->mpLastFailMs) >= MAINTAIN_RETRY_COOLDOWN_MS;
    if (parkedLongEnough &&   isPressureStable()    && retryReady && fabs(dif) >= (heightMode ? MAINTAIN_STABLE_THRESHOLD_LEVEL : MAINTAIN_STABLE_THRESHOLD_PSI))
    {
        if (!this->initPressureGoal(this->directlySetPressure, false))
        {
            Serial.println("Maintain pressure: failed to init pressure goal, will retry"); // was: auto-disabled maintain + requestSendConfigBT()
            this->mpLastFailMs = millis();
        }
    }
}

void Wheel::trackParked()
{
    if (!isVehicleInAStableState())
    {
        this->slParkedSince = millis(); // not parked -> restart the parked dwell clock
    }
}

void Wheel::markInstability(float current) {
    this->slLastInstabilityDetectedTimeMS = millis();
    this->slLastSample = current;
}

void Wheel::heightsensorlessLevelling() {
    // Sensorless levelling code
    // Holds ride HEIGHT without height sensors by inferring weight change from a sustained, stable
    // per-corner pressure change while parked. When a corner's settled pressure deviates from its
    // user-commanded baseline (directlySetPressure) by more than a threshold, command a correction
    // newTarget = 2*current - start (adding air also raises pressure, hence the 2x). Only height
    // is restored; we then re-baseline to the new commanded target. Tunables in user_defines.h.
    // NOTE: height-sensor mode already levels directly, so this only applies in pressure mode.
    if (getsensorlessLeveling() && !getheightSensorMode())
    {
        float current = this->getSelectedInputValue();

        // Two independent gates must BOTH be satisfied before acting:
        //  1. Stable for adjustments: isVehicleInAStableState() (GPS/IMU, else all-wheels-stable)
        //     continuously for SENSORLESS_LEVEL_PARKED_DWELL_MS.
        //  2. Pressure stable: the reading has stayed within the band for SENSORLESS_LEVEL_PRESSURE_STABLE_MS.
        // Pressure is only readable with valves closed and no fill routine running.
        bool parkedLongEnough = ((millis() - this->slParkedSince) >= SENSORLESS_LEVEL_PARKED_DWELL_MS); // 1. make sure we are parked for SENSORLESS_LEVEL_PARKED_DWELL_MS

        // Non-moving long enough AND pressure settled long enough AND past cooldown -> evaluate.
        if (parkedLongEnough && 
            isPressureStable() && // we want to check stability here too, because we only want to execute height levelling if the car is stable.
            this->slBaselineCaptured) // 4. make sure we have captured a baseline that we like
        {
            int start = this->directlySetPressure;
            int delta = (int)current - start;
            // don't run if out pressure is below 10psi. 
            if (start > 10 && abs(delta) >= SENSORLESS_LEVEL_THRESHOLD_PSI)
            {
                // newTarget = 2*current - start, with the step clamped to bound 2x noise amplification
                int step = constrain(2 * delta, -SENSORLESS_LEVEL_MAX_STEP_PSI, SENSORLESS_LEVEL_MAX_STEP_PSI);
                int newTarget = constrain(start + step, 0, (int)getbagMaxPressure());

                // Fault-latch: repeated same-direction corrections look like a slow leak or thermal
                // drift (not real weight changes). Auto-disable to prevent ratcheting to the ceiling.
                int dir = (delta > 0) ? 1 : -1;
                if (this->slSameDirCount != 0 && ((this->slSameDirCount > 0) == (dir > 0)))
                    this->slSameDirCount += dir;
                else
                    this->slSameDirCount = dir;

                if (abs(this->slSameDirCount) >= SENSORLESS_LEVEL_FAULT_LIMIT)
                {
                    setsensorlessLeveling(false);
                    requestSendConfigBT(); // because we setsensorlessLeveling, ask BLE task to re-broadcast config so UIs reflect OFF
                    this->slSameDirCount = 0; // reset this corner; feature is now globally off (other corners keep their own run-length)
                    Serial.println("Sensorless levelling auto-disabled: repeated same-direction corrections (leak/drift suspected)");
                }
                else
                {
                    this->slLastCorrection = millis();
                    bool success = this->initPressureGoal(newTarget); // raises OR lowers (air-out) per sign of delta.
                    if (!success) {
                        setsensorlessLeveling(false);
                        requestSendConfigBT(); // because we setsensorlessLeveling, ask BLE task to re-broadcast config so UIs reflect OFF
                        Serial.println("Sensorless levelling auto-disabled: failed to init pressure goal");
                    }
                }
            }
        }
    }
}

bool Wheel::isPressureStable() {
    return ((millis() - this->slLastInstabilityDetectedTimeMS) >= SENSORLESS_LEVEL_PRESSURE_STABLE_MS);
}

void Wheel::trackPressureStability() {
    float current = this->getSelectedInputValue();
    if (fabs(current - this->slLastSample) > (getheightSensorMode() ? SENSORLESS_LEVEL_STABILITY_BAND_LEVEL : SENSORLESS_LEVEL_STABILITY_BAND_PSI))
    {
        markInstability(current);
    }
}

bool Wheel::haveValvesBeenClosedForSomeTime(uint32_t additionalTimeMS) {
    return ((millis() - this->slValvesClosedSince) >= (SENSORLESS_LEVEL_BASELINE_SETTLE_MS + additionalTimeMS));
}

void Wheel::pressureCaptureBaseline()
{
    // grab the baseline value 2 seconds after all valves have closed. We gate on stability because we don't want to accidentally store a baseline from an unstable reading.
    // we specifically use isAnyWheelActive() because we want to be extra strict about pressures changing in any wheel.
    if (isAnyWheelActive())
    {
        this->slValvesClosedSince = millis(); // a valve is open somewhere -> pressure is in flux, arm a fresh settle window (baseline kept; only a manual move clears it)
        markInstability(this->getSelectedInputValue()); // immediately update instability too to nullify it... this should technically be in trackPressureStability BUUUT it saves us 1 call to isAnyWheelActive so i will keep it in here
    }
    else
    {
        if (!this->slBaselineCaptured && isPressureStable() && haveValvesBeenClosedForSomeTime())
        {
            if (getheightSensorMode() && getheightCalMinRide(this->thisWheelNum) > this->getSelectedInputValue()) {
                // we are in height sensor mode and the current height is less than the minimum ride height. We don't want to capture a baseline in this case because it will cause the car to try to stabalize below a ride height
                return;
            }
            this->directlySetPressure = (byte)this->getSelectedInputValue(); // known slow-leak tradeoff: docs/pressure-goal-routine.md
            this->slBaselineCaptured = true;
        }
    }
}

void Wheel::loop()
{
    this->readInputs();
    this->goalRoutine();
    this->trackPressureStability();
    this->trackParked();
    this->pressureCaptureBaseline();
    this->maintainPressure();
    this->heightsensorlessLevelling();
    this->captureManualOffsetSample();
}

// Log an offset sample from a MANUAL valve move (BLE valveControlBittset / gamepad): cache the flowing
// readings while the valve is open, then log the settled reading after it closes. Feeds whichever mode is
// active; skipped while a goal routine runs (it collects its own). See AI_TRAINING.md.
void Wheel::captureManualOffsetSample()
{
    if (flagStartPressureGoalRoutine[thisWheelNum].load())
    {
        manualValveWasOpen = false;
        manualSettleUntil = 0;
        return;
    }

    bool upOpen = getInSolenoid()->isOpen();
    bool downOpen = getOutSolenoid()->isOpen();

    if (upOpen || downOpen)
    {
        bool up = upOpen; // if somehow both are open, treat as fill
        this->readInputs();
        manualFlowBag = (uint8_t)lround(this->getSelectedInputValue());
        manualFlowTank = (uint8_t)lround(getCompressor()->readTankPressureNow());
        manualAiIndex = up ? getInSolenoid()->getAIIndex() : getOutSolenoid()->getAIIndex();
        manualUp = up;
        manualValveWasOpen = true;
        this->slValvesClosedSince = millis(); // manual move: restart the settle window...
        this->slBaselineCaptured = false;     // ...and drop the target so the next settled reading becomes it
        manualSettleUntil = 0; // a (re)opened valve cancels any pending settle read
    }
    else if (manualValveWasOpen)
    {
        // Valve just closed: wait for the bag to settle (air-out settles slower) before the settled read.
        manualValveWasOpen = false;
        manualSettleUntil = millis() + (manualUp ? OFFSET_SAMPLE_SETTLE_MS : OFFSET_SAMPLE_SETTLE_DOWN_MS);
    }
    else if (manualSettleUntil != 0 && millis() >= manualSettleUntil)
    {
        // Settled: the flow-induced offset is gone, so the current reading is the settled truth.
        this->readInputs();
        uint8_t settledBag = (uint8_t)lround(this->getSelectedInputValue());
        recordLearnSample(manualAiIndex, manualFlowBag, settledBag, manualFlowTank);
        manualSettleUntil = 0;
    }
}