#include "airSuspensionUtil.h"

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
        //     continuously for STABILITY_PARKED_DWELL_MS.
        //  2. Pressure stable: the reading has stayed within the band for STABILITY_PRESSURE_STABLE_MS.
        // Pressure is only readable with valves closed and no fill routine running.
        bool parkedLongEnough = ((millis() - this->slParkedSince) >= STABILITY_PARKED_DWELL_MS); // 1. make sure we are parked for STABILITY_PARKED_DWELL_MS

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
