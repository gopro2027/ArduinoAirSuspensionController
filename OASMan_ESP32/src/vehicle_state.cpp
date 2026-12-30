#include "airSuspensionUtil.h"

#define GPS_STOPPED_DWELL_MS 5000   // gps must read <= 1mph this long to count as stopped
#define ACC_OFF_PARKED_DWELL_MS 3000 // must stay under AIR_OUT_AFTER_SHUTDOWN_MS or fall on shutdown never sees the car as off
#define EBRAKE_PARKED_DWELL_MS 5000

enum GpsMotionState
{
    GPS_MOTION_UNKNOWN, // no gps, bad fix, 1-3mph, or not stopped long enough yet
    GPS_MOTION_MOVING,
    GPS_MOTION_STOPPED
};

// good gps fix: > 3mph is moving, <= 1mph for GPS_STOPPED_DWELL_MS is stopped
static GpsMotionState getGPSMotionState() {
    static unsigned long gpsStoppedSince = 0;
    if (!gpsExists() || !gpsHasAccurateFix()) {
        gpsStoppedSince = 0;
        return GPS_MOTION_UNKNOWN;
    }
    int speed = gpsGetSpeedMph();
    if (speed > 3) {
        gpsStoppedSince = 0;
        return GPS_MOTION_MOVING;
    }
    if (speed > 1) {
        gpsStoppedSince = 0;
        return GPS_MOTION_UNKNOWN; // if it's bewteen 1 and 3 just say unknown so it can get external secondary checks try to confirm instead. Essentially the thinking is GPS_MOTION_MOVING is the strictest 'we know we are driving' and GPS_MOTION_UNKNOWN is the general 'we just can't tell from the gps, do further checks to confirm'
    }
    if (gpsStoppedSince == 0)
        gpsStoppedSince = millis();
    return millis() - gpsStoppedSince >= GPS_STOPPED_DWELL_MS ? GPS_MOTION_STOPPED : GPS_MOTION_UNKNOWN;
}

// a commanded move and its settle window keep the answer from before the move, so our own valve flow isn't read as instability
// basically the goal here is that if you were stable before doing valve movements, we want to continue to think you are stable and just give time for the bags to settle back down.
// In the case that you were already unstable, nothing changes.
static bool areAllWheelsStableIgnoringUserInput() {
    static volatile bool stableBeforeMove = false;

    bool stable = areAllWheelsStableThisInstant(); // this function is purely based on pressures, it doesn't care about valve status
                                                    // This is also our shortcut check to return true.
    if (stable) {
        stableBeforeMove = true;
        return true;
    }

    if (isAnyWheelActive()) { // we already checked the pressure stability and it's saying we are unstable, so check the valves now. If they are currently open, return whatever value we had BEFORE the valves opened.
                                // In other words, we get inside this if statement when the pressure was stable until we did a manual input and it made it unstable. So we will continue to return the stable condition whilst the bags are open to ignore them.
        resetValvesClosedTimer();
        return stableBeforeMove;
    }
    if (!haveValvesBeenClosedForSomeTime(STABILITY_PRESSURE_STABLE_MS)) { // was: lastWheelActiveMs != 0 && millis() - lastWheelActiveMs < STABILITY_PRESSURE_STABLE_MS
        // It's been less than 2+3 seconds since the valves closed (previous if check turned to false). Continue returning the stable condition until the 2 second settle + 3 seconds is up.
        return stableBeforeMove;
    }
    stableBeforeMove = false; // Neither a valve is open nor within 2+3 seconds since the last valve was opened AND the pressure is not stable, so just return unstable.
    return stableBeforeMove;
}

// Not moving (or barely moving). Checks the most accurate source available: GPS -> IMU -> acc/ebrake. This should NOT be used when we need 100% certainty that the vehicle is parked.
bool isVehicleInAStableState() {

    // When the GPS is working, we trust the accuracy of this the most in regards to whether the vehicle is at a safe state to execute slightly unsafe functions.
    GpsMotionState gps = getGPSMotionState();
    if (gps != GPS_MOTION_UNKNOWN) {
        // gps is either moving or stopped with certainty, so return the result of the gps check
        return gps == GPS_MOTION_STOPPED;
    }

    // When the GPS is uncertain, we here trust the IMU to give us a more accurate result.
    if (motionImuPresent()) {
        return motionImuSaysStationary(); // Simply return the result of the imu
    }

    // No GPS/IMU (v4 and older): stable bags on all corners means it's safe to make accurate adjustments. // was: also required isVehicleDefinitelyParked(false)
    return areAllWheelsStableIgnoringUserInput();
}

// 100% certainty checks only: car off for a few seconds and/or ebrake (if connected) pulled for a few seconds. v2 is the only board that will essentially never return true for isVehicleDefinitelyParked or getGPSMotionState, and that is expected.
bool isVehicleDefinitelyParked(bool requireBothCarOffAndEbrake) {
    bool carOff = isVehicleOffFor(ACC_OFF_PARKED_DWELL_MS);
    bool ebrakePulled = getebrakeConnected() && isEBrakeOnFor(EBRAKE_PARKED_DWELL_MS);
    if (requireBothCarOffAndEbrake)
        return carOff && ebrakePulled;
    return carOff || ebrakePulled;

}
