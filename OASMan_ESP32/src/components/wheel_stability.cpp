#include "airSuspensionUtil.h"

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

bool Wheel::isPressureStable() {
    return ((millis() - this->slLastInstabilityDetectedTimeMS) >= STABILITY_PRESSURE_STABLE_MS);
}

void Wheel::trackPressureStability() {
    float current = this->getSelectedInputValue();
    // any open valve moves every corner, so mark them all right away instead of waiting for the band
    if (isAnyWheelActive() || fabs(current - this->slLastSample) > (getheightSensorMode() ? STABILITY_BAND_LEVEL : STABILITY_BAND_PSI))
    {
        markInstability(current);
    }
}

void Wheel::pressureCaptureBaseline()
{
    // grab the baseline value 2 seconds after all valves have closed. We gate on stability because we don't want to accidentally store a baseline from an unstable reading.
    // we specifically use isAnyWheelActive() because we want to be extra strict about pressures changing in any wheel.
    if (isAnyWheelActive())
    {
        resetValvesClosedTimer(); // a valve is open somewhere -> pressure is in flux, arm a fresh settle window (baseline kept; only a manual move clears it)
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

bool isAnyWheelActive()
{
    for (int i = 0; i < 4; i++)
    {
        if (getWheel(i)->isActive())
        {
            return true;
        }
    }
    return false;
}

static std::atomic<unsigned long> valvesClosedSinceMs(0); // last time any wheel was seen active, written by all 4 wheel threads + BLE/gamepad

void resetValvesClosedTimer()
{
    valvesClosedSinceMs.store(millis());
}

bool haveValvesBeenClosedForSomeTime(uint32_t additionalTimeMS)
{
    return (millis() - valvesClosedSinceMs.load()) >= (STABILITY_VALVE_SETTLE_MS + additionalTimeMS);
}

bool areAllWheelsStableThisInstant()
{
    for (int i = 0; i < 4; i++)
    {
        if (!getWheel(i)->isPressureStable())
        {
            return false;
        }
    }
    return true;
}
