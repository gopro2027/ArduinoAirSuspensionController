// OASMan ESP32

#include <Preferences.h> // have to include it here or it isn't found in the shared libs
#include <user_defines.h>
#include "input_type.h"
#include "components/wheel.h"
#include "components/compressor.h"
#include "components/AuxillaryOutput.h"
#include "bitmaps.h"
#include "manifoldSaveData.h"
#include "airSuspensionUtil.h"
#include "tasks/tasks.h"
#include <directdownload.h>
#include <otarollback.h>

#include <SPIFFS.h>
#include <esp_core_dump.h>
#include "soc/gpio_struct.h"

// A crash reboot leaves GPIOs as they were: drive valves/compressor/aux LOW before anything else runs
static void __attribute__((constructor)) forceOutputsLowAtBoot()
{
    GPIO.out_w1tc = SAFE_LOW_OUTPUT_MASK;
    GPIO.out1_w1tc.val = SAFE_LOW_OUTPUT_MASK_HI; // .val, not the .data bitfield: no read-modify-write on a write-1-to-clear register
}

// Last crash saved in the coredump flash partition; stays until the next crash overwrites it
static void printSavedCoreDump()
{
    esp_core_dump_summary_t summary;
    if (esp_core_dump_get_summary(&summary) != ESP_OK)
    {
        Serial.println("No saved core dump");
        return;
    }
    Serial.printf("Saved core dump: task %s, PC 0x%08x, cause %u, vaddr 0x%08x, app ELF sha %s\n",
                  summary.exc_task, summary.exc_pc, summary.ex_info.exc_cause, summary.ex_info.exc_vaddr, (char *)summary.app_elf_sha256);
    Serial.printf("Core dump backtrace%s:", summary.exc_bt_info.corrupted ? " (corrupted)" : "");
    for (uint32_t i = 0; i < summary.exc_bt_info.depth && i < 16; i++)
    {
        Serial.printf(" 0x%08x", summary.exc_bt_info.bt[i]);
    }
    Serial.println();
}

// #define FORCE_UPDATE_TEST
void setup()
{
    Serial.begin(SERIAL_BAUD_RATE);
    Serial.println(F("Startup!"));
    Serial.printf("Reset reason: %d\n", esp_reset_reason()); // 1=POWERON 3=SW 4=PANIC 5=INT_WDT 6=TASK_WDT 7=WDT 9=BROWNOUT
    printSavedCoreDump();

    SPIFFS.begin(true);

    beginSaveData();

    // Check if in update mode and ignore everything else and just start the web server.
    if (getupdateMode())
    {
        setupdateMode(false);
        const bool allowInsecure = getotaInsecure();
        setotaInsecure(false); // applies to one update only
        Serial.println("Gonna try to download update");
        downloadUpdate(getwifiSSID(), getwifiPassword(), allowInsecure);
        return;
    }

    checkUpdateRolledBack();

#ifdef FORCE_UPDATE_TEST
    for (int i = 0; i < 10; i++)
    {
        log_i("T-%d", 10 - i);
        delay(1000);
    }
    log_i("TEST updating");
    setupdateMode(true);
    delay(100);
    ESP.restart();
#endif

    // clearPressureData();

    // trainAIModels();

    delay(200); // wait for voltage stabilize

    detectBoardRevision();

    setupADCReadMutex();
    setupWheelLockSem();

    setupManifold();

    delay(20);

    pressureInputs[0] = pressureSensorInput0;
    pressureInputs[1] = pressureSensorInput1;
    pressureInputs[2] = pressureSensorInput2;
    pressureInputs[3] = pressureSensorInput3;
    pressureInputs[4] = pressureSensorInput4;

    wheel[WHEEL_FRONT_PASSENGER] = new Wheel(FRONT_PASSENGER_IN, FRONT_PASSENGER_OUT, pressureInputs[getpressureInputFrontPassenger()], levelInputFrontPassenger, WHEEL_FRONT_PASSENGER);
    wheel[WHEEL_REAR_PASSENGER] = new Wheel(REAR_PASSENGER_IN, REAR_PASSENGER_OUT, pressureInputs[getpressureInputRearPassenger()], levelInputRearPassenger, WHEEL_REAR_PASSENGER);
    wheel[WHEEL_FRONT_DRIVER] = new Wheel(FRONT_DRIVER_IN, FRONT_DRIVER_OUT, pressureInputs[getpressureInputFrontDriver()], levelInputFrontDriver, WHEEL_FRONT_DRIVER);
    wheel[WHEEL_REAR_DRIVER] = new Wheel(REAR_DRIVER_IN, REAR_DRIVER_OUT, pressureInputs[getpressureInputRearDriver()], levelInputRearDriver, WHEEL_REAR_DRIVER);

    compressor = new Compressor(compressorRelayPin, pressureInputs[getpressureInputTank()]);
    auxillaryOutput = new AuxillaryOutput(auxillaryOutputPin);
    rfReceiver = new RfReceiver();

    if (getlearnPressureSensors())
    {
        setlearnPressureSensors(false);
        PressureSensorCalibration::learnPressureSensorsRoutine();
    }

    accessoryWireSetup();
    ebrakeWireSetup();

    setup_tasks();

#if TEST_MODE == false
    // only want to rise on start if it was a full boot and not a quick reboot
    if (getinternalReboot() == false && getsafetyMode() == false)
    {
        if (getriseOnStart() == true)
        {
            // TODO: make base profile work (look in other spots in app for this)
            // readProfile(getbaseProfile());// TODO: add functionality for this in the controller
            loadProfileAirUp(RIDE_HEIGHT_PRESET_NUMBER);
        }
    }
#endif

    setinternalReboot(false);

    setupLEDs();

    Serial.println(F("Startup Complete"));
}

void loop()
{
    otaVerifyLoop();

    batteryVoltageLoop();
    accessoryWireLoop();
    ebrakeWireLoop();
    if (getinternalReboot() == true)
    {
        ESP.restart();
    }

    delay(100);
}
