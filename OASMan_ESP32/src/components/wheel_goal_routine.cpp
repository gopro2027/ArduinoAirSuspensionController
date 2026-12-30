#include "airSuspensionUtil.h"

int getMinValveOpenPSI()
{
    return 0;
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

// Barrier wait cap (backstop only). INVARIANT: a wheel only ever waits at the barrier with its valve
// CLOSED, so waiting is always harmless; the cap just exceeds the slowest single fill (~5000ms).
// Full rationale: docs/goal-sync-barrier.md.
#ifndef GOAL_SYNC_BARRIER_TIMEOUT_MS
#define GOAL_SYNC_BARRIER_TIMEOUT_MS 6000 // was: split 6000 (pressure) / 100 (height)
#endif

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
        resetValvesClosedTimer(); // keep the goal as the baseline, just restart the settle window
        markInstability(this->getSelectedInputValue());// keep maintain from immediately firing if goalRoutine was unable to hit the goal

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

// function renamed to 'bag stretch'
static void initPressureGoalWithStretch(byte wheelNum, int goal)
{
    Wheel *w = getWheel(wheelNum);
    int belowP = getAirUpBagStretchTriggerBelowPressure();
    int unroll = getAirUpBagStretchPressure();
    // the functionality of this feature was changed a bit from the original idea. I've kind of deemed the original idea of 'going past the pressure' kind of useless on it's own, as it's just going to make almost every time you go to a preset be inaccurate.
    // instead what this function will do is check if the current pressure is below the AirUpBagStretchTriggerBelowPressure, which by default is 40psi, and if it is, it will go to the AirUpBagStretchPressure pressure + goal first in order to stretch the bag out.
    if (!getheightSensorMode() && // don't do this feature if height sensor mode is enabled
        unroll > 0 && // unroll being 0 is functionally disabled
        //goal < unroll && // only run if the goal pressure is below stretch pressure, otherwise no need to stretch if it's already going past it // UPDATE: unroll is now just an addition to goal, so this check is unnecessary
        goal > w->getSelectedInputValue() && // only run if we are airing up
        w->getSelectedInputValue() < belowP) // only run if the current pressure is below the AirUpBagStretchTriggerBelowPressure
    {
        bool reachable = w->initPressureGoal(goal + unroll, true, [w, goal]()
                            { w->initPressureGoal(goal); }); //this could technically be initPressureGoalWithStretch (recursive) but with a chance of an infinite loop, so we will go straight to initPressureGoal for now unless we want to add more functionality and failsafe checks to initPressureGoalWithStretch in the future
        if (reachable == false)
        {
            // The goal + unroll is probably higher than the max pressure or something, so just go to the goal directly as if unroll didn't exist.
            w->initPressureGoal(goal);
        }
    }
    else
    {
        w->initPressureGoal(goal);
    }
}

void loadProfileAirUp(int profileIndex)
{
    if (profileIndex < 0 || profileIndex >= MAX_PROFILE_COUNT)
    {
        return;
    }
    // load profile then air up
    ProfileRaw p = readProfile(profileIndex);
    initPressureGoalWithStretch(WHEEL_FRONT_PASSENGER, p.pressure[WHEEL_FRONT_PASSENGER]);
    initPressureGoalWithStretch(WHEEL_REAR_PASSENGER, p.pressure[WHEEL_REAR_PASSENGER]);
    initPressureGoalWithStretch(WHEEL_FRONT_DRIVER, p.pressure[WHEEL_FRONT_DRIVER]);
    initPressureGoalWithStretch(WHEEL_REAR_DRIVER, p.pressure[WHEEL_REAR_DRIVER]);
}
