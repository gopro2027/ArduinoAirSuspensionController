#include "tasks.h"
#include "airSuspensionUtil.h"
#include "manifoldSaveData.h"
#include "aiPressureUtil.h"
#include "components/motion_detect.h"
#include "wifi/wifi_server.h"

bool bp32ServiceStarted = false;

void task_bluetooth(void *parameters)
{
    delay(200); // just wait a moment i guess this is legacy

    // wait for bp32 service to boot
    while (bp32ServiceStarted == false)
    {
        delay(1);
    }
    delay(50);

    delay(1000); // wait for the bluepad32 to start first

    Serial.println(F("Bluetooth Rest Service Beginning"));
    ble_setup();

    // all BLE work now runs on the BTstack thread (blePumpTick), so this task is startup-only
    vTaskDelete(NULL);
}
bool do_dance = false;
void easterEggFunc()
{
    if (do_dance)
    {
        do_dance = false;
        doDance();
    }
}
#if SCREEN_ENABLED == true
void task_screen(void *parameters)
{
    // SSD1306_SWITCHCAPVCC = generate display voltage from 3.3V internally
    if (!display.begin(SSD1306_SWITCHCAPVCC, static_cast<uint8_t>(getoledI2cAddr())))
    {
        for (;;)
        {
            easterEggFunc();
            Serial.println(F("SSD1306 allocation failed!"));
            delay(100);
        }
    }
    drawsplashscreen();
    for (;;)
    {
        drawPSIReadings();
        easterEggFunc();
        delay(100); // 10fps should be plenty
    }
}

#endif

void task_bp32_controller(void *parameters)
{
    bp32_setup();
    bp32ServiceStarted = true;
    for (;;)
    {
        bp32_loop();
        // delay(1);
    }
}

void task_compressor(void *parameters)
{
    for (;;)
    {
        getCompressor()->loop();
        getAuxillaryOutput()->loop();
        delay(100);
    }
}

void task_rfReceiver(void *parameters)
{
    for (;;)
    {
        getRfReceiver()->loop();
        delay(100);
    }
}

// NOTICE: Parameters is supposed to be an array, but idc im just gonna make it the Wheel * because I can. No need to actually create an array to pass it in.
void task_wheel(void *parameters)
{
    for (;;)
    {
        ((Wheel *)parameters)->loop();
        delay(100);
    }
}

void task_motion(void *parameters)
{
    for (;;)
    {
        motionDetectLoop(); // returns right away without an IMU
        gpsLoop();          // does nothing on boards without GPS
        delay(33); // ~30Hz
    }
}

void task_trainAI(void *parameters)
{
    trainOffsetModels(); // boot: refit all 4 from stored samples

    // The refit is the deepest this task gets; watch this if the fit ever grows.
    Serial.print("trainAI stack headroom (bytes): ");
    Serial.println(uxTaskGetStackHighWaterMark(NULL));

    for (;;)
    {
        trainOffsetModels(); // refit only models whose sample count changed
        delay(100);
    }
}

void setup_tasks()
{

    //   Bluetooth Task

    xTaskCreate(
        task_bluetooth,
        "Bluetooth",
        512 * 6,
        NULL,
        1000,
        NULL);

#if SCREEN_ENABLED == true
    // Manifold OLED Task
    xTaskCreate(
        task_screen,
        "OLED",
        512 * 4,
        NULL,
        1000,
        NULL);
#endif

    // Compressor Control Task
    xTaskCreate(
        task_compressor,
        "Compressor Control",
        512 * 4,
        NULL,
        1000,
        NULL);

    // Rf Receiver Task
    xTaskCreate(
        task_rfReceiver,
        "RF Receiver",
        512 * 4,
        NULL,
        1000,
        NULL);

    // Wheel Tasks
    for (int i = 0; i < 4; i++)
    {
        xTaskCreate(
            task_wheel,
            "Wheel Task",
            512 * 5,
            getWheel(i),
            1000,
            NULL);
    }

    // bluepad32 Controller Task
    xTaskCreate(
        task_bp32_controller,
        "BP32 Task",
        512 * 5,
        NULL,
        1000,
        NULL);

    // IMU + GPS moving/parked detection Task, only if an IMU was found at boot or the board has GPS
    if (motionImuPresent() || gpsSupported())
    {
        xTaskCreate(
            task_motion,
            "Motion IMU GPS",
            512 * 4,
            NULL,
            1000,
            NULL);
    }

    // Wi-Fi AP + TCP transport Task (idles until the Wi-Fi AP config flag is on)
    xTaskCreate(
        task_wifi,
        "WiFi AP",
        512 * 12, // WiFi.softAP init runs on this stack; right-size via the headroom print in task_wifi
        NULL,
        5, // below the IDF Wi-Fi (23) and lwIP (18) tasks it depends on
        NULL);

    //  Train AI Task
    xTaskCreate(
        task_trainAI,
        "trainAI",
        512 * 6, // was: 512*4 (measured only 224 bytes headroom at boot); right-size via the boot high-water-mark print in task_trainAI
        NULL,
        1000,
        NULL);
}