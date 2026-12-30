# TODO: Maintain corrects a wheel sitting in a pothole; add a slow trim while driving

> [!CAUTION]
> **BLOCKER: do not start this work yet.**
> Do [maintain-target-stability-cleanup.md](maintain-target-stability-cleanup.md) first (which is itself blocked by the `Wheel` class breakup).

Status: **idea, not implemented.** From a user chat on 2026-12-24/25 about 1.3.9. No code written yet.
Names below are from the current code; the cleanup renames some of them.

## The problem

With maintain on (reported on a car believed to have height sensors), stopping at a red light with one wheel in a rut or pothole
throws that wheel way out. The user usually has to fix it by hand after leaving the light.

The stationary tier (`Wheel::maintainSettledBaseline`) sees a stable reading that is `MAINTAIN_STABLE_THRESHOLD_*` (5 psi / 5 %)
or more off target, and corrects it once the car has been stable for `STABILITY_PARKED_DWELL_MS` (3 s). The correction is only
right for that patch of road, so the corner is wrong as soon as the car drives off.

The reading is real and steady, so better filtering of a stationary reading can't detect this.

## What must keep working

- Height sensor mode: the car re-levels when weight is added or removed while parked (groceries out, dog food in). The user likes this.
- Anti-leak: a drop of `ANTI_LEAK_THRESHOLD_*` held for `ANTI_LEAK_CONFIRM_MS` airs up (never down), even while driving.

## Chosen direction: slow trim while driving

In addition to the stationary tier, make tiny corrections toward the target while driving: about one 10 ms valve pulse every 5 s
per corner. That should be small and infrequent enough to be safe. Driving averages out the bumps, so the error seen there is the true one.

- Compare a long average (or median) of the reading to the target, not the instant value. Only sample while moving, so time spent in a pothole doesn't count.
- Pulse only when the average is off by more than a deadband.
- 10 ms and 5 s are starting guesses. Measure the psi / % per pulse on the car.

## Open issue: the trim alone doesn't stop the bad correction

It would undo the pothole correction after the light, but the stationary tier would still make it. Options:

1. **Accept it** and let the trim fix it afterwards. Simplest, but the car drives off uneven and wastes air.
2. **Wait longer before the stationary tier acts**, so most red lights are skipped. Simple, but delays re-levelling for weight changes.
3. **Only correct changes that happen after stopping** (suggested, not discussed in the chat). Snapshot each corner once settled after a stop.
   An error already there at the snapshot is left for the trim; a later change is weight, so correct back to the snapshot.
   A slow leak still falls through to anti-leak.

Considered in the chat:

- **Ignore a corner that is off by more than X %:** also ignores real weight changes and real errors, which look the same in one reading.
- **Reject readings outside a standard deviation (rolling array):** good for noise, and we already gate on stability, but a wheel in a pothole reads steady.
- **Log pressure over time and use the rate of change:** could tell a slow leak from added weight in pressure mode. Doesn't solve the pothole by itself.

## Things to watch for in the implementation

- **"Not stable" is not "driving".** `isVehicleInAStableState()` returning false can also mean unknown. The trim needs a positive moving signal.
  GPS (v5) or the optional IMU can give one; decide what boards with neither do (probably: no trim).
- **Don't use `initPressureGoal` for a pulse.** It runs the full `goalRoutine`, which needs settled readings.
- **A raw pulse looks like a manual move.** `captureManualOffsetSample()` would clear the target (`slBaselineCaptured = false`) and log a bad AI sample. Trim pulses must be excluded.
- **Any open valve restarts the stable window on all four corners** (`trackPressureStability`, 3 s). Four corners pulsing at different times could keep the car from ever counting as stable, so pulse them together.
- **Venting while driving is new.** Today maintain only airs up while moving. Limit the total trim per drive, never vent below min ride height, stay under `getbagMaxPressure()`, and stop on a bad sensor reading or when the tank is below the bag.
- **Long corners, crowned roads and highway aero** shift the average for real. The window must be long enough not to chase them.
- **Sensorless levelling (pressure mode)** changes pressure on purpose to hold height. The trim must follow its new target or be off with it.

## Test plan (on car)

- Stop with one wheel in a dip for a red-light length of time, then drive off: the corner ends up at target without manual input.
- Same with one wheel on a ledge (opposite direction).
- Height mode, parked: add and remove weight, the car still re-levels.
- Rough road and long sweeping corners: the trim doesn't drift or hunt.
- Slow leak while driving: anti-leak still triggers and the trim doesn't fight it.
- Manual move while driving: the trim doesn't pull the corner back to the old target.
- Trim pulses add no AI samples and don't clear the target.
