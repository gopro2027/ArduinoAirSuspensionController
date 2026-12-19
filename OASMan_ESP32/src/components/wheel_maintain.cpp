#include "airSuspensionUtil.h"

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
    // Only the current target; no pressureGoal fallback, it's stale after a manual move and aired up to an old preset.
    int leakTarget = this->slBaselineCaptured ? this->directlySetPressure : 0; // was: else pressureGoal after haveValvesBeenClosedForSomeTime(10000)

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
    bool parkedLongEnough = (millis() - this->slParkedSince) >= STABILITY_PARKED_DWELL_MS; // trackParked() resets this whenever not stationary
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
