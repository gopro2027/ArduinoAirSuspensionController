# TODO: Simplify the maintain target + stability code in `wheel.cpp`

> [!CAUTION]
> **BLOCKER: do not start this work yet.**
> First break the whole `Wheel` class (`OASMan_ESP32/src/components/wheel.cpp`) down into separate components.
> That clean-up must be non-functional, with no behavior changes. `wheel.cpp` is too cluttered to make functional
> changes to the maintain code safely, so that refactor is a prerequisite for everything in this doc.

Status: **idea, not implemented.** Drafted 2026-12-08 on top of commit `3df5158e`, then discarded, because it needs on-car testing.
The full patch is at the bottom. It built clean on `manifold_v4_dev`.

## Why

The stability, baseline and maintain code in `OASMan_ESP32/src/components/wheel.cpp` is spread over
`trackPressureStability`, `trackParked`, `pressureCaptureBaseline`, `haveValvesBeenClosedForSomeTime`,
`markInstability`, `maintainSettledBaseline` and `captureManualOffsetSample`, each with overlapping timers.
Underneath, it does only two things:

1. **Target:** track the value the user last intentionally set, either by number (`initPressureGoal`) or by a manual valve move.
2. **Stability:** detect when the reading and the vehicle are stable, for use by other features.

## The restructure

**Target** (`targetValue` + `hasTarget`, renamed from `directlySetPressure` / `slBaselineCaptured`)
- Set by `initPressureGoal` to the goal.
- Cleared by a manual valve open in `watchManualValveMove()` (renamed from `captureManualOffsetSample`).
- Re-captured by the new `captureSettledTarget()`: the first stable reading when there is no target (after a manual move, or at boot). It keeps the min-ride-height check.

**Stability**
- `trackStability()` replaces `trackPressureStability()`, `trackParked()` and the valve-active half of `pressureCaptureBaseline()`.
  The stable window restarts on any open valve on any corner, or on a reading out of band. The dwell clock restarts when `isVehicleInAStableState()` is false.
- `isPressureStable()` is unchanged.
- New `isReadyToAdjust()` = `isPressureStable()` && dwell (`SENSORLESS_LEVEL_PARKED_DWELL_MS`). Maintain and sensorless levelling both use it.

**Removed:** `slValvesClosedSince`, `haveValvesBeenClosedForSomeTime()`, `SENSORLESS_LEVEL_BASELINE_SETTLE_MS`,
`pressureCaptureBaseline()`, the unused `slLastCorrection`, and the anti-leak fallback to `pressureGoal`.
`maintainPressure()` checks `hasTarget` and the minimum activation once at the top; the stationary tier is renamed to `maintainStationary`.

## Open issue to solve before implementing

With the `pressureGoal` fallback removed, a **manual move followed by driving straight off leaves no target**.
The reading never holds stable for 5 s, so `captureSettledTarget()` never runs and both maintain tiers do nothing until the car stops.
The old fallback didn't really cover this either: it used the last *preset*, and after a manual air-down it would air back up to that preset.

Proposed fix: in `watchManualValveMove()`, adopt the settled read already taken for the AI sample as the target.
That read happens `OFFSET_SAMPLE_SETTLE_MS` (250 ms, air-up) or `OFFSET_SAMPLE_SETTLE_DOWN_MS` (500 ms, air-out) after the valve closes.
`captureSettledTarget()` would then only be needed at boot.
Tradeoff: a release over a bump could capture a reading a few psi off. Anti-leak (≥10 psi) won't misfire on that;
the stationary tier only corrects an error of ≥5 psi at the next stop.

## Test plan (on car)

- Load a preset and drive off immediately: anti-leak and the stationary tier both target the preset.
- Manually nudge one corner: only that corner's target changes; the other three keep theirs.
- Manual move, then drive straight off: confirm a target exists (after the fix above).
- Boot with maintain on: a target is captured once stable.
- Sensorless levelling still corrects and fault-latches as before.

## Patch (against `3df5158e`, without the open-issue fix)

Apply by copying the block into a `.patch` file and running `git apply`.

```diff
diff --git a/ESP32_SHARED_LIBS/src/user_defines.h b/ESP32_SHARED_LIBS/src/user_defines.h
index e31bd6b6..7f217694 100644
--- a/ESP32_SHARED_LIBS/src/user_defines.h
+++ b/ESP32_SHARED_LIBS/src/user_defines.h
@@ -18,7 +18,6 @@
 #define SENSORLESS_LEVEL_STABILITY_BAND_LEVEL 2 // sample-to-sample wobble allowed while "stable" for height sensor mode
 #define SENSORLESS_LEVEL_MAX_STEP_PSI 30      // clamp on a single correction step (caps 2x noise)
 #define SENSORLESS_LEVEL_FAULT_LIMIT 3        // consecutive same-direction corrections -> auto-disable (leak/thermal)
-#define SENSORLESS_LEVEL_BASELINE_SETTLE_MS 2000 // after all valves close, wait this long for pressure to settle, then snapshot it as the baseline
 
 // maintain pressure tunables
 #define MAINTAIN_PRESSURE_MIN_ACTIVATION_PSI 10 // the minimum pressure that maintain pressure will ever even try to go to 
diff --git a/OASMan_ESP32/AI_TRAINING.md b/OASMan_ESP32/AI_TRAINING.md
index 78afb2e0..e36242a7 100644
--- a/OASMan_ESP32/AI_TRAINING.md
+++ b/OASMan_ESP32/AI_TRAINING.md
@@ -71,7 +71,7 @@ Every valve close logs one sample: the last **flowing** readings while the valve
 `settled_bag − raw_bag`). Two triggers, one sink (`recordLearnSample` → SPIFFS + RAM):
 
 - **Preset / maintain moves** — `goalRoutine` logs on close (after the direction's settle time).
-- **Manual moves** (BLE valveControlBittset / gamepad) — `Wheel::captureManualOffsetSample` watches this
+- **Manual moves** (BLE valveControlBittset / gamepad) — `Wheel::watchManualValveMove` watches this
   corner's valve state each `Wheel::loop` tick, caching the flowing readings while open and logging after
   the settle on close. Always on; only skipped while a goal routine is running (it collects its own).
 
diff --git a/OASMan_ESP32/docs/pressure-goal-routine.md b/OASMan_ESP32/docs/pressure-goal-routine.md
index 0ce3d7bb..d77639ee 100644
--- a/OASMan_ESP32/docs/pressure-goal-routine.md
+++ b/OASMan_ESP32/docs/pressure-goal-routine.md
@@ -72,19 +72,11 @@ Load preset → initPressureGoal(target) per corner → flag set → wheel task
   `MAINTAIN_STABLE_THRESHOLD_*` either way is corrected once `isVehicleInAStableState()` has held for
   `SENSORLESS_LEVEL_PARKED_DWELL_MS` and the reading is stable; a drop of `ANTI_LEAK_THRESHOLD_*`
   held for `ANTI_LEAK_CONFIRM_MS` airs up immediately (`onlyAirUp`), even while driving.
-- Maintain's target is `directlySetPressure`, captured by `Wheel::pressureCaptureBaseline()` only from a
-  settled (stable) reading. The parked tier acts **only** on that real baseline. Anti-leak alone may fall back
-  to `pressureGoal` when no baseline exists 12 s after the valves close (a leaking bag rarely settles); it
-  only ever airs up, so a stale `pressureGoal` can't vent the car down.
-- **Known issue (accepted):** a slow leak below `ANTI_LEAK_THRESHOLD_*` on a road too rough to settle
-  (e.g. -5 psi over a minute of gravel) is captured as the new baseline once parked, so Maintain holds the
-  leaked level. If the leak continues, anti-leak still catches it `ANTI_LEAK_THRESHOLD_*` below that baseline.
-- **Rejected fix — `droppedBelowFallback`:** refusing to capture a settled reading that is
-  ≥ `MAINTAIN_STABLE_THRESHOLD_*` below the last goal would correct that leak, but it would also undo a manual drop of
-  5–10 psi made while driving at the next stop, since manual valve moves don't update `pressureGoal`, so the
-  fallback can't tell an intentional drop from a leak. Not fighting the user's own adjustments was judged more
-  important than this rare leak case. (Averaging unsettled readings as the fallback was also rejected: the
-  baseline must come from a stable reading.)
+- Maintain's (and sensorless levelling's) target is `Wheel::targetValue`. `initPressureGoal` sets it to the goal
+  immediately, even if the routine lands short. A manual valve move on that corner clears it (`hasTarget = false`)
+  and `Wheel::captureSettledTarget()` adopts the next stable reading instead; other corners keep theirs. With no
+  target (boot, or a manual move still settling) both maintain tiers do nothing.
+- A slow leak no longer becomes the new target: the target only changes on a new goal or a manual move.
 ### 2.2 Coarse phase (`goalRoutine`)
 
 **Pressure and height mode run the same loop, predictor, models, fine phase and re-check.** The per-mode
@@ -199,7 +191,7 @@ samples.
 
 **Sample collection:** every *coarse* close logs `{flowing bag, settled bag, flowing tank}` (the
 settled label comes from the stability-gated read). Manual up/down moves also always log (via
-`captureManualOffsetSample`, which is skipped while a goal routine runs and in height mode — there is
+`watchManualValveMove`, which is skipped while a goal routine runs and in height mode — there is
 no on/off flag for it). **Fine bursts are deliberately NOT logged** — near-goal air-out samples
 are exactly the blind-spot data (±9 psi label scatter) that poisons the fit. `SAMPLE_DEDUP_PSI` (1)
 drops a sample within 1 psi (flowing AND settled) of the previous stored one, killing the long
diff --git a/OASMan_ESP32/src/components/wheel.cpp b/OASMan_ESP32/src/components/wheel.cpp
index 35a25624..aea10564 100644
--- a/OASMan_ESP32/src/components/wheel.cpp
+++ b/OASMan_ESP32/src/components/wheel.cpp
@@ -189,8 +189,8 @@ bool Wheel::initPressureGoal(int newPressure, bool onlyAirUp, std::function<void
             this->routineStartTime = millis();
             this->onlyAirUp = onlyAirUp;
             this->onPressureGoalComplete = onComplete;
-            this->directlySetPressure = (byte)newPressure; // the user's goal is the maintain target, even if the routine lands short
-            this->slBaselineCaptured = true;
+            this->targetValue = (byte)newPressure; // the goal is the target, even if the routine lands short
+            this->hasTarget = true;
             flagStartPressureGoalRoutine[thisWheelNum] = true;
             wheelThreadUnlock();
             return true;
@@ -600,9 +600,7 @@ void Wheel::goalRoutine() {
             goalSyncBarrier(GOAL_SYNC_BARRIER_TIMEOUT_MS); // re-sync (all idle) before the next round's read
         }
 
-        // goalRoutine blocks this thread, so reset sensorless baseline / instability manually.
-        this->slValvesClosedSince = millis(); // keep the goal as the baseline, just restart the settle window
-        markInstability(this->getSelectedInputValue());
+        markInstability(this->getSelectedInputValue()); // goalRoutine blocks trackStability(), so restart the stable window here
 
         goalSyncLeave();
 
@@ -641,26 +639,27 @@ void Wheel::maintainPressure() {
     const int minActivation = heightMode ? MAINTAIN_PRESSURE_MIN_ACTIVATION_LEVEL : MAINTAIN_PRESSURE_MIN_ACTIVATION_PSI;
     const float current = this->getSelectedInputValue();
 
-    if (this->antiLeak(heightMode, minActivation, current)) return; // below the leak line (confirming or just fired) -> anti-leak wins, skip the parked tier
-    this->maintainSettledBaseline(heightMode, minActivation, current);
+    if (!this->hasTarget || this->targetValue <= minActivation)
+    {
+        this->mpLowSince = 0;
+        return; // no target yet (boot, or a manual move still settling) or too low to bother
+    }
+
+    if (this->antiLeak(heightMode, current)) return; // below the leak line (confirming or just fired) -> anti-leak wins, skip the stationary tier
+    this->maintainStationary(heightMode, current);
 }
 
-// Anti-leak tier: returns true while the corner is below the leak line (the parked tier is skipped).
-bool Wheel::antiLeak(bool heightMode, int minActivation, float current)
+// Anti-leak tier: returns true while the corner is below the leak line (the stationary tier is skipped).
+bool Wheel::antiLeak(bool heightMode, float current)
 {
-    // Target is the settled baseline, or the last goal if the bag never settles (a leaking bag rarely does).
-    int leakTarget = 0;
-    if (this->slBaselineCaptured)                      leakTarget = this->directlySetPressure;
-    else if (haveValvesBeenClosedForSomeTime(10000))   leakTarget = this->pressureGoal;
-
     // Sustained big drop -> air up now, no stability wait. Never vents, never auto-disables.
-    if (leakTarget > minActivation && (leakTarget - current /*dif*/) >= (heightMode ? ANTI_LEAK_THRESHOLD_LEVEL : ANTI_LEAK_THRESHOLD_PSI))
+    if ((this->targetValue - current) >= (heightMode ? ANTI_LEAK_THRESHOLD_LEVEL : ANTI_LEAK_THRESHOLD_PSI))
     {
         if (this->mpLowSince == 0)     this->mpLowSince = millis();
         else if (millis() - this->mpLowSince >= ANTI_LEAK_CONFIRM_MS)
         {
             this->mpLowSince = 0; // re-arm: a failed init (e.g. tank below bag) retries after another confirm window
-            if (!this->initPressureGoal(leakTarget, true))   Serial.println("Maintain anti-leak: failed to init pressure goal, will retry");
+            if (!this->initPressureGoal(this->targetValue, true))   Serial.println("Maintain anti-leak: failed to init pressure goal, will retry");
         }
         return true;
     }
@@ -668,44 +667,25 @@ bool Wheel::antiLeak(bool heightMode, int minActivation, float current)
     return false;
 }
 
-// Stationary tier: only on a real settled baseline, small deviation either way, once parked long enough and settled.
-void Wheel::maintainSettledBaseline(bool heightMode, int minActivation, float current)
+// Stationary tier: small deviation either way, corrected once ready to adjust.
+void Wheel::maintainStationary(bool heightMode, float current)
 {
-    if (!this->slBaselineCaptured || this->directlySetPressure <= minActivation)
-    {
-        return;
-    }
-    float dif = this->directlySetPressure - current; // positive = below target
-    bool parkedLongEnough = (millis() - this->slParkedSince) >= SENSORLESS_LEVEL_PARKED_DWELL_MS; // trackParked() resets this whenever not stationary
     bool retryReady = (millis() - this->mpLastFailMs) >= MAINTAIN_RETRY_COOLDOWN_MS;
-    if (parkedLongEnough &&   isPressureStable()    && retryReady && fabs(dif) >= (heightMode ? MAINTAIN_STABLE_THRESHOLD_LEVEL : MAINTAIN_STABLE_THRESHOLD_PSI))
+    if (this->isReadyToAdjust() && retryReady && fabs(this->targetValue - current) >= (heightMode ? MAINTAIN_STABLE_THRESHOLD_LEVEL : MAINTAIN_STABLE_THRESHOLD_PSI))
     {
-        if (!this->initPressureGoal(this->directlySetPressure, false))
+        if (!this->initPressureGoal(this->targetValue, false))
         {
-            Serial.println("Maintain pressure: failed to init pressure goal, will retry"); // was: auto-disabled maintain + requestSendConfigBT()
+            Serial.println("Maintain pressure: failed to init pressure goal, will retry");
             this->mpLastFailMs = millis();
         }
     }
 }
 
-void Wheel::trackParked()
-{
-    if (!isVehicleInAStableState())
-    {
-        this->slParkedSince = millis(); // not parked -> restart the parked dwell clock
-    }
-}
-
-void Wheel::markInstability(float current) {
-    this->slLastInstabilityDetectedTimeMS = millis();
-    this->slLastSample = current;
-}
-
 void Wheel::heightsensorlessLevelling() {
     // Sensorless levelling code
     // Holds ride HEIGHT without height sensors by inferring weight change from a sustained, stable
     // per-corner pressure change while parked. When a corner's settled pressure deviates from its
-    // user-commanded baseline (directlySetPressure) by more than a threshold, command a correction
+    // target (targetValue) by more than a threshold, command a correction
     // newTarget = 2*current - start (adding air also raises pressure, hence the 2x). Only height
     // is restored; we then re-baseline to the new commanded target. Tunables in user_defines.h.
     // NOTE: height-sensor mode already levels directly, so this only applies in pressure mode.
@@ -713,19 +693,9 @@ void Wheel::heightsensorlessLevelling() {
     {
         float current = this->getSelectedInputValue();
 
-        // Two independent gates must BOTH be satisfied before acting:
-        //  1. Stable for adjustments: isVehicleInAStableState() (GPS/IMU, else all-wheels-stable)
-        //     continuously for SENSORLESS_LEVEL_PARKED_DWELL_MS.
-        //  2. Pressure stable: the reading has stayed within the band for SENSORLESS_LEVEL_PRESSURE_STABLE_MS.
-        // Pressure is only readable with valves closed and no fill routine running.
-        bool parkedLongEnough = ((millis() - this->slParkedSince) >= SENSORLESS_LEVEL_PARKED_DWELL_MS); // 1. make sure we are parked for SENSORLESS_LEVEL_PARKED_DWELL_MS
-
-        // Non-moving long enough AND pressure settled long enough AND past cooldown -> evaluate.
-        if (parkedLongEnough && 
-            isPressureStable() && // we want to check stability here too, because we only want to execute height levelling if the car is stable.
-            this->slBaselineCaptured) // 4. make sure we have captured a baseline that we like
+        if (this->isReadyToAdjust() && this->hasTarget)
         {
-            int start = this->directlySetPressure;
+            int start = this->targetValue;
             int delta = (int)current - start;
             // don't run if out pressure is below 10psi. 
             if (start > 10 && abs(delta) >= SENSORLESS_LEVEL_THRESHOLD_PSI)
@@ -751,7 +721,6 @@ void Wheel::heightsensorlessLevelling() {
                 }
                 else
                 {
-                    this->slLastCorrection = millis();
                     bool success = this->initPressureGoal(newTarget); // raises OR lowers (air-out) per sign of delta.
                     if (!success) {
                         setsensorlessLeveling(false);
@@ -764,61 +733,69 @@ void Wheel::heightsensorlessLevelling() {
     }
 }
 
+#pragma region stability
+
+// Reading held within the band for SENSORLESS_LEVEL_PRESSURE_STABLE_MS with no valve open on any corner.
 bool Wheel::isPressureStable() {
-    return ((millis() - this->slLastInstabilityDetectedTimeMS) >= SENSORLESS_LEVEL_PRESSURE_STABLE_MS);
+    return ((millis() - this->lastUnstableMs) >= SENSORLESS_LEVEL_PRESSURE_STABLE_MS);
+}
+
+// Pressure stable AND isVehicleInAStableState() held for SENSORLESS_LEVEL_PARKED_DWELL_MS: safe to make an automatic correction.
+bool Wheel::isReadyToAdjust() {
+    return isPressureStable() && (millis() - this->parkedSince) >= SENSORLESS_LEVEL_PARKED_DWELL_MS;
+}
+
+void Wheel::markInstability(float current) {
+    this->lastUnstableMs = millis();
+    this->stableRef = current;
 }
 
-void Wheel::trackPressureStability() {
+void Wheel::trackStability() {
     float current = this->getSelectedInputValue();
-    if (fabs(current - this->slLastSample) > (getheightSensorMode() ? SENSORLESS_LEVEL_STABILITY_BAND_LEVEL : SENSORLESS_LEVEL_STABILITY_BAND_PSI))
+    // any open valve (any corner) or a move out of band from the reference restarts the stable window
+    if (isAnyWheelActive() || fabs(current - this->stableRef) > (getheightSensorMode() ? SENSORLESS_LEVEL_STABILITY_BAND_LEVEL : SENSORLESS_LEVEL_STABILITY_BAND_PSI))
     {
         markInstability(current);
     }
+    if (!isVehicleInAStableState())
+    {
+        this->parkedSince = millis(); // not stable -> restart the dwell clock
+    }
 }
 
-bool Wheel::haveValvesBeenClosedForSomeTime(uint32_t additionalTimeMS) {
-    return ((millis() - this->slValvesClosedSince) >= (SENSORLESS_LEVEL_BASELINE_SETTLE_MS + additionalTimeMS));
-}
+#pragma endregion
 
-void Wheel::pressureCaptureBaseline()
+// After a manual move (or at boot) there is no target: take the first stable reading as the new one.
+void Wheel::captureSettledTarget()
 {
-    // grab the baseline value 2 seconds after all valves have closed. We gate on stability because we don't want to accidentally store a baseline from an unstable reading.
-    // we specifically use isAnyWheelActive() because we want to be extra strict about pressures changing in any wheel.
-    if (isAnyWheelActive())
+    if (this->hasTarget || !isPressureStable())
     {
-        this->slValvesClosedSince = millis(); // a valve is open somewhere -> pressure is in flux, arm a fresh settle window (baseline kept; only a manual move clears it)
-        markInstability(this->getSelectedInputValue()); // immediately update instability too to nullify it... this should technically be in trackPressureStability BUUUT it saves us 1 call to isAnyWheelActive so i will keep it in here
+        return;
     }
-    else
+    float current = this->getSelectedInputValue();
+    if (getheightSensorMode() && getheightCalMinRide(this->thisWheelNum) > current)
     {
-        if (!this->slBaselineCaptured && isPressureStable() && haveValvesBeenClosedForSomeTime())
-        {
-            if (getheightSensorMode() && getheightCalMinRide(this->thisWheelNum) > this->getSelectedInputValue()) {
-                // we are in height sensor mode and the current height is less than the minimum ride height. We don't want to capture a baseline in this case because it will cause the car to try to stabalize below a ride height
-                return;
-            }
-            this->directlySetPressure = (byte)this->getSelectedInputValue(); // known slow-leak tradeoff: docs/pressure-goal-routine.md
-            this->slBaselineCaptured = true;
-        }
+        return; // never adopt a height below min ride as the target
     }
+    this->targetValue = (byte)current;
+    this->hasTarget = true;
 }
 
 void Wheel::loop()
 {
     this->readInputs();
     this->goalRoutine();
-    this->trackPressureStability();
-    this->trackParked();
-    this->pressureCaptureBaseline();
+    this->trackStability();
+    this->watchManualValveMove();
+    this->captureSettledTarget();
     this->maintainPressure();
     this->heightsensorlessLevelling();
-    this->captureManualOffsetSample();
 }
 
-// Log an offset sample from a MANUAL valve move (BLE valveControlBittset / gamepad): cache the flowing
-// readings while the valve is open, then log the settled reading after it closes. Feeds whichever mode is
-// active; skipped while a goal routine runs (it collects its own). See AI_TRAINING.md.
-void Wheel::captureManualOffsetSample()
+// Watch for a MANUAL valve move (BLE valveControlBittset / gamepad): drop the target so the settled reading
+// replaces it, and log an AI offset sample (flowing readings while open, settled reading after it closes).
+// Skipped while a goal routine runs (it collects its own samples and sets the target). See AI_TRAINING.md.
+void Wheel::watchManualValveMove()
 {
     if (flagStartPressureGoalRoutine[thisWheelNum].load())
     {
@@ -839,8 +816,7 @@ void Wheel::captureManualOffsetSample()
         manualAiIndex = up ? getInSolenoid()->getAIIndex() : getOutSolenoid()->getAIIndex();
         manualUp = up;
         manualValveWasOpen = true;
-        this->slValvesClosedSince = millis(); // manual move: restart the settle window...
-        this->slBaselineCaptured = false;     // ...and drop the target so the next settled reading becomes it
+        this->hasTarget = false; // the user is moving this corner by hand: its next settled reading becomes the target
         manualSettleUntil = 0; // a (re)opened valve cancels any pending settle read
     }
     else if (manualValveWasOpen)
diff --git a/OASMan_ESP32/src/components/wheel.h b/OASMan_ESP32/src/components/wheel.h
index c67d0716..5acc81e9 100644
--- a/OASMan_ESP32/src/components/wheel.h
+++ b/OASMan_ESP32/src/components/wheel.h
@@ -31,19 +31,22 @@ private:
     int s_AirIn;
     int s_AirOut;
 
-    // Sensorless levelling per-corner runtime state (see Wheel::heightsensorlessLevelling())
-    float slLastSample = 0;             // pressure-stability window reference reading
-    unsigned long slParkedSince = 0;    // when continuous parked state began (0 = not parked)
-    unsigned long slLastInstabilityDetectedTimeMS = 0;    // when current pressure-stable window began (0 = none)
-    unsigned long slLastCorrection = 0; // last correction time (for cooldown)
-    int8_t slSameDirCount = 0;          // signed run-length of same-direction corrections
-    // Baseline capture (see Wheel::sensorlessCaptureBaseline())
-    unsigned long slValvesClosedSince = 0; // when all valves last became closed (0 = a valve is open)
-    bool slBaselineCaptured = false;       // directlySetPressure is valid: set by initPressureGoal, cleared only by a manual valve move // was: captured once per valve-close event
-    byte directlySetPressure = 0; // maintain/sensorless target: the last goal from initPressureGoal, or the settled reading after a manual valve move // was: settled reading after any valve movement
+    // Target: the value the user intends this corner to sit at (maintain + sensorless levelling aim for it)
+    byte targetValue = 0;   // last initPressureGoal goal, or the settled reading after a manual valve move // was: directlySetPressure
+    bool hasTarget = false; // targetValue is valid; cleared by a manual valve move until the corner settles // was: slBaselineCaptured
+    void captureSettledTarget();
+
+    // Stability: the reading held within band, and the vehicle stable, for long enough to adjust
+    float stableRef = 0;            // reading the stability band is measured from // was: slLastSample
+    unsigned long lastUnstableMs = 0; // last time the reading left the band or a valve was open // was: slLastInstabilityDetectedTimeMS
+    unsigned long parkedSince = 0;  // last time isVehicleInAStableState() was false // was: slParkedSince
+    void trackStability();
+    void markInstability(float current);
+    bool isReadyToAdjust();
+
     unsigned long mpLastFailMs = 0; // maintain stationary tier: last failed initPressureGoal, for the retry cooldown
-    unsigned long mpLowSince = 0; // maintain anti-leak: when the reading first fell below the leak line (0 = not below)
-    void trackParked();
+    unsigned long mpLowSince = 0;   // maintain anti-leak: when the reading first fell below the leak line (0 = not below)
+    int8_t slSameDirCount = 0;      // sensorless levelling: signed run-length of same-direction corrections
 
     void goalRoutine();
     // Fine precision phase: short valve bursts to the exact pressure. True = landed on goal.
@@ -52,26 +55,22 @@ private:
     double waitForStableReading(int band);
     // Open `valve` for `ms`, then close it. Used by the fine phase.
     void openValveForMs(Solenoid *valve, uint32_t ms);
-    // Log an offset sample from a manual valve move (watched by valve state each Wheel::loop tick).
-    void captureManualOffsetSample();
+    // Watch manual valve moves: log an offset sample and drop the target (watched by valve state each Wheel::loop tick).
+    void watchManualValveMove(); // was: captureManualOffsetSample
     bool manualValveWasOpen = false;
     bool manualUp = false;                // direction of the tracked manual move (picks the settle time)
     uint32_t manualSettleUntil = 0;       // while non-zero: valve closed, waiting to read the settled bag
     uint8_t manualFlowBag = 0, manualFlowTank = 0;
     SOLENOID_AI_INDEX manualAiIndex = AI_MODEL_UNDEFINED;
     void maintainPressure();
-    bool antiLeak(bool heightMode, int minActivation, float current);
-    void maintainSettledBaseline(bool heightMode, int minActivation, float current);
+    bool antiLeak(bool heightMode, float current);
+    void maintainStationary(bool heightMode, float current); // was: maintainSettledBaseline
     void heightsensorlessLevelling();
-    void pressureCaptureBaseline();
-    void markInstability(float current);
 
     bool onlyAirUp = false;
     std::function<void()> onPressureGoalComplete;
-    void trackPressureStability();
 
     float readLevelSensorNormalized();
-    bool haveValvesBeenClosedForSomeTime(uint32_t additionalTimeMS = 0);
 
 public:
     Wheel();
```
