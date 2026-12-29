// The BOOT button's runtime behaviour. Extracted from main.cpp so the host UI preview, which
// supplies its own entry point in place of main.cpp, runs this same code instead of a copy.

#include "boot_button.h"

#include <Arduino.h>

#include <ui/ui.h>

#include "utils/util.h"

// Defined in main.cpp, and stubbed by the preview's host_services.cpp. Declared here the way the
// rest of the tree declares it -- see utils/touch_lib.cpp and utils/auto_rotate.cpp.
extern void wakeScreenFromDim();

// set pin number for the boot button
// Not usable as a runtime input on every board: on ws4p3 GPIO0 is also an RGB data line, so
// USE_BOOT_BUTTON_FUNCTIONALITY is 0 there and every use below compiles out.
// See src/utils/util.h for the default.
const int BootButtonPin = 0;

// variables for storing the pushbutton status
int BootButtonState = 0;
unsigned long bootBtnLastPressed = 0;
unsigned long bootBtnLastReleased = 0;
unsigned long bootBtnHoldTime = 0;
bool bootButtonControllingAirUp = false;
bool bootButtonLoadPresetStarted = false;
int bootButtonPresetCount = 0;

int bootButtonCutoffTime = 500; // the cutoff time between a quick press and a long press
int beginAirUpAfterQuickPressActivationPeriod = 750; // the time after a quick press that we will watch for the second long press to begin the air up procedure
int beginPresetLoadingAfterNoInputPeriod = 1000; // the time after the last button press that we will start loading the preset procedure

void bootButtonInit()
{
#if USE_BOOT_BUTTON_FUNCTIONALITY
    pinMode(BootButtonPin, INPUT);
#endif
}

void bootButtonFunctionality() {
#if !USE_BOOT_BUTTON_FUNCTIONALITY
    // No usable BOOT button on this board -- see the note by BootButtonPin above.
    return;
#else
    auto const now = millis();
    static bool lastBootButtonState = digitalRead(BootButtonPin);
    if (isDriveLockActive()) {
        bootButtonLoadPresetStarted = false;
        bootButtonControllingAirUp = false;
        closeValves();
        BootButtonState = 0;
        bootBtnLastReleased = now;
        if (digitalRead(BootButtonPin) != lastBootButtonState) {
            rejectIfDriveLocked(); // show dialog
            wakeScreenFromDim();
        }
        lastBootButtonState = digitalRead(BootButtonPin);
        return;
    }
    
    if (digitalRead(BootButtonPin) == LOW && BootButtonState == 0) {
        wakeScreenFromDim();
        BootButtonState = 1;
        Serial.println("Boot button pressed");
        // upon button press, check if the previous press was a quick press (<500ms) and that we aren't in the preset procedure
        // if so, start air up
        if (bootBtnHoldTime < bootButtonCutoffTime && !bootButtonLoadPresetStarted) {
            // if the current press is within 750ms of the last press, start the air up procesure
            if (now - bootBtnLastPressed < beginAirUpAfterQuickPressActivationPeriod) {
                bootButtonControllingAirUp = true;
                showDialog("Airing up while held", lv_color_hex(0x00FF00));
                // air up
                setValveBit(FRONT_DRIVER_IN);
                setValveBit(FRONT_PASSENGER_IN);
                setValveBit(REAR_DRIVER_IN);
                setValveBit(REAR_PASSENGER_IN);
            }
        }
        if (bootButtonLoadPresetStarted) {
            bootButtonPresetCount++;
            if (bootButtonPresetCount > getPresetCount()) {
                showDialog("Preset loading cancelled", lv_color_hex(0xFF0000));
                bootButtonLoadPresetStarted = false;
            } else {
                static char buf[14];
                snprintf(buf, sizeof(buf), "Preset %i...", bootButtonPresetCount);
                showDialog(buf, lv_color_hex(0xFFFF00));
            }
        }
        bootBtnLastPressed = now;
    } else if (digitalRead(BootButtonPin) == HIGH && BootButtonState == 1) {
        wakeScreenFromDim();
        BootButtonState = 0;
        Serial.println("Boot button released");
        bootBtnLastReleased = now;
        bootBtnHoldTime = bootBtnLastReleased - bootBtnLastPressed;
        // if long pressed and the long press wasn't for the emergency air up, start loading the preset procedure
        if (bootBtnHoldTime > bootButtonCutoffTime && !bootButtonLoadPresetStarted && !bootButtonControllingAirUp) {
            bootButtonLoadPresetStarted = true;
            bootButtonPresetCount = 0;
            showDialog("Select preset...", lv_color_hex(0xFFFF00), 30000);
        }
        // upon button release, stop air up if it was being controlled
        if (bootButtonControllingAirUp) {
            bootButtonControllingAirUp = false;
            showDialog("Airing up stopped", lv_color_hex(0xFFFF00));
            // stop air up
            unsetValveBit(FRONT_DRIVER_IN);
            unsetValveBit(FRONT_PASSENGER_IN);
            unsetValveBit(REAR_DRIVER_IN);
            unsetValveBit(REAR_PASSENGER_IN);
        }
    }

    // check if button is currently being held
    if (bootBtnLastPressed > bootBtnLastReleased) {
        // check if held longer than 500ms, and that we aren't in the preset procedure or air up procedure
        if (now - bootBtnLastPressed > bootButtonCutoffTime && !bootButtonLoadPresetStarted && !bootButtonControllingAirUp) {
            showDialog("Select preset...", lv_color_hex(0xFFFF00), 30000);
        }
    }

    // check if preset procedure is started
    if (bootButtonLoadPresetStarted) {
        // check if button is released for longer than 1000ms (stopped changing preset numbers)
        if (now - bootBtnLastReleased > beginPresetLoadingAfterNoInputPeriod) {
            bootButtonLoadPresetStarted = false;
            if (bootButtonPresetCount >= 1 && bootButtonPresetCount <= getPresetCount()) {
                // send the preset first to the manifold
                AirupQuickPacket pkt(bootButtonPresetCount - 1);
                sendRestPacket(&pkt);

                // update presets page if preset changes
                if (currentPreset != bootButtonPresetCount) {
#if defined(SCREEN_MODE_CIRCLE)
                    scrHome.setPreset(bootButtonPresetCount);
#else
                    scrPresets.setPreset(bootButtonPresetCount);
#endif
                }

                // show dialog of selected preset
                static char buf[20];
                snprintf(buf, sizeof(buf), "Preset %i loaded!", bootButtonPresetCount);
                showDialog(buf, lv_color_hex(0x00FF00));
            } else {
                showDialog("Preset loading cancelled", lv_color_hex(0xFF0000));
            }
        }
    }
    lastBootButtonState = digitalRead(BootButtonPin);
#endif // USE_BOOT_BUTTON_FUNCTIONALITY
}
