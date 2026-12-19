#include "airSuspensionUtil.h"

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
        this->slBaselineCaptured = false; // manual move: drop the target so the next settled reading becomes it // was: also resetValvesClosedTimer(), already done by pressureCaptureBaseline this tick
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
