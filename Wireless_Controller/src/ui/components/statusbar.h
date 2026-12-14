#ifndef statusbar_h
#define statusbar_h

#ifndef SCREEN_MODE_CIRCLE

#include <Arduino.h>
#include "lvgl.h"

class Statusbar {
public:
    // Main statusbar container
    lv_obj_t* container;

    // Top bar elements
    lv_obj_t* batteryIcon;        // Battery symbol
    lv_obj_t* batteryLabel;       // Battery percentage text
    lv_obj_t* alertIcon;          // Alert warning icon (left side)
    lv_obj_t* adjustmentLabel;    // "Adjustment in progress" text (shown while a corner is actively adjusting)
    lv_obj_t* vehicleVoltageLabel; // Manifold's vehicle battery voltage (hidden when the manifold reports 0)
    lv_obj_t* motionLabel;        // Moving/Stable/Parked from the manifold (top left, hidden when disconnected)
    lv_obj_t* baselineWarnIcon;   // yellow warning: maintain is on but a corner has no target yet (BASELINE_MISSING)

    // Pull-down panel elements
    lv_obj_t* overlay;            // Dark overlay behind panel
    lv_obj_t* pullDownPanel;      // Main pull-down panel
    lv_obj_t* batterySection;     // Battery info section
    lv_obj_t* alertSection;       // Alert notification section
    lv_obj_t* brightnessSection;  // Brightness slider section
    lv_obj_t* brightnessSlider;   // Slider control
    lv_obj_t* handleBar;          // Bottom handle indicator
    lv_obj_t* panelBatteryIcon;   // Battery icon in panel
    lv_obj_t* panelBatteryLabel;  // Full battery text in panel
    lv_obj_t* panelAlertIcon;     // Alert icon in panel
    lv_obj_t* panelAlertLabel;    // Alert message in panel

    // Status section elements
    lv_obj_t* statusSection;      // Status info section
    lv_obj_t* compressorFrozenLabel;
    lv_obj_t* accStatusLabel;
    lv_obj_t* ebrakeStatusLabel;
    lv_obj_t* compressorStatusLabel;
    lv_obj_t* vehicleBatteryStatusLabel;

    Statusbar();

    // Create statusbar at top of screen
    void create(lv_obj_t* parent);

    // Update statusbar values (call in loop)
    void update();

    // Show/hide the statusbar
    void show();
    void hide();

    // Show/hide just the battery icon + percentage on the top bar ("Show Battery" setting).
    // The pull-down panel's battery section is unaffected.
    void setBatteryVisible(bool batteryVisible);

    // Panel methods
    void openPanel();
    void closePanel();
    void togglePanel();

    // Cleanup resources
    void cleanup();

    // Get statusbar height for layout calculations
    static int getHeight();

private:
    bool visible;
    bool panelOpen;               // Track panel state
    bool hasActiveAlert;          // Track alert state

    // Cached values to avoid per-frame invalidation
    char cachedBattStr[8];        // Last battery string
    const char* cachedBattIcon;   // Last battery icon symbol
    uint32_t cachedBattColor;     // Last battery icon color
    uint32_t cachedStatusBits;    // Last status bitmask // was: uint8_t (bits 7+ never matched the cache)
    uint16_t cachedVehicleDeciVolts; // Last vehicle battery reading in 0.1V steps
    int cachedMotionState;        // -1 uninit, 0 hidden, 1 moving, 2 stable, 3 parked
    int cachedBaselineWarn;       // -1 uninit, 0 hidden, 1 shown

    void createPullDownPanel(lv_obj_t* parent);
    void updateBatteryStatus();
    void updateVehicleBattery();
    void updateAlertStatus();
    void updateStatusSection();
    void updateMotionStatus();
    void updateBaselineWarning();
    void layoutLeftLabels();      // chain motion -> warning -> "Adjusting" left to right, skipping hidden ones
};

// Global statusbar instance
extern Statusbar globalStatusbar;

#endif /* !SCREEN_MODE_CIRCLE */

#endif /* statusbar_h */
