#include "device_lib_exports.h"

#ifndef SCREEN_MODE_CIRCLE

#include "statusbar.h"
#include "utils/util.h"
#include "alert.h"
#include "waveshare/waveshare.h"
#include "waveshare/board_driver_util.h"
#include <BTOas.h>

Statusbar globalStatusbar;

extern bool isConnectedToManifold();

// Styling constants
static const uint32_t STATUSBAR_BG_COLOR = 0x0D0D0D;
static const uint32_t STATUSBAR_TEXT_COLOR = 0xE0E0E0;
static const uint32_t STATUSBAR_ICON_COLOR = 0xB0B0B0;
static const uint32_t PANEL_BG_COLOR = 0x141414;
static const uint32_t PANEL_SECTION_COLOR = 0x1F1F1F;
static const uint32_t PANEL_BORDER_COLOR = 0x2A2A2A;
static const uint32_t PANEL_HANDLE_COLOR = 0x4A4A4A;
static const uint32_t PANEL_SLIDER_TRACK_COLOR = 0x4A4A5A;

// Forward declaration for callbacks
static void statusbar_click_cb(lv_event_t* e);
static void statusbar_overlay_click_cb(lv_event_t* e);
static void brightness_slider_cb(lv_event_t* e);
static void brightness_slider_released_cb(lv_event_t* e);
static void panel_gesture_cb(lv_event_t* e);

Statusbar::Statusbar() {
    container = nullptr;
    batteryIcon = nullptr;
    batteryLabel = nullptr;
    alertIcon = nullptr;
    adjustmentLabel = nullptr;
    vehicleVoltageLabel = nullptr;
    motionLabel = nullptr;
    baselineWarnIcon = nullptr;
    overlay = nullptr;
    pullDownPanel = nullptr;
    batterySection = nullptr;
    alertSection = nullptr;
    brightnessSection = nullptr;
    brightnessSlider = nullptr;
    handleBar = nullptr;
    panelBatteryIcon = nullptr;
    panelBatteryLabel = nullptr;
    panelAlertIcon = nullptr;
    panelAlertLabel = nullptr;
    statusSection = nullptr;
    compressorFrozenLabel = nullptr;
    accStatusLabel = nullptr;
    ebrakeStatusLabel = nullptr;
    compressorStatusLabel = nullptr;
    vehicleBatteryStatusLabel = nullptr;
    visible = true;
    panelOpen = false;
    hasActiveAlert = false;
    cachedBattStr[0] = '\0';
    cachedBattIcon = nullptr;
    cachedBattColor = 0;
    cachedStatusBits = 0xFFFFFFFF; // Force first update // was: 0xFF
    cachedVehicleDeciVolts = 0xFFFF; // Force first update
    cachedMotionState = -1; // Force first update
    cachedBaselineWarn = -1; // Force first update
}

void Statusbar::create(lv_obj_t* parent) {
    const int screenWidth = getScreenWidth();
    const int statusbarHeight = STATUSBAR_HEIGHT;
    const int padding = scaledX(8);

    // Create main statusbar container
    container = lv_obj_create(parent);
    lv_obj_remove_style_all(container);
    lv_obj_set_size(container, screenWidth, statusbarHeight);
    lv_obj_align(container, LV_ALIGN_TOP_MID, 0, 0);
    lv_obj_set_style_bg_color(container, lv_color_hex(STATUSBAR_BG_COLOR), 0);
    lv_obj_set_style_bg_opa(container, LV_OPA_COVER, 0);
    lv_obj_remove_flag(container, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(container, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(container, statusbar_click_cb, LV_EVENT_CLICKED, this);

    // Alert icon (left side, hidden by default)
    alertIcon = lv_label_create(container);
    lv_label_set_text(alertIcon, LV_SYMBOL_WARNING);
    lv_obj_set_style_text_color(alertIcon, lv_color_hex(STATUSBAR_ICON_COLOR), 0);
    lv_obj_set_style_text_font(alertIcon, getScaledFont(10), 0);
    lv_obj_align(alertIcon, LV_ALIGN_LEFT_MID, padding, 0);
    lv_obj_add_flag(alertIcon, LV_OBJ_FLAG_HIDDEN);

    // Moving/Stable/Parked from the manifold (top left, in the always-hidden alert icon slot)
    motionLabel = lv_label_create(container);
    lv_label_set_text(motionLabel, "");
    lv_obj_set_style_text_font(motionLabel, getScaledFont(10), 0);
    lv_obj_align(motionLabel, LV_ALIGN_LEFT_MID, padding, 0);
    lv_obj_add_flag(motionLabel, LV_OBJ_FLAG_HIDDEN);
    cachedMotionState = -1;

    // Maintain has no target on some corner yet (right of the motion text; hidden by default)
    baselineWarnIcon = lv_label_create(container);
    lv_label_set_text(baselineWarnIcon, LV_SYMBOL_WARNING);
    lv_obj_set_style_text_color(baselineWarnIcon, lv_color_hex(0xFBBF24), 0);
    lv_obj_set_style_text_font(baselineWarnIcon, getScaledFont(10), 0);
    lv_obj_align(baselineWarnIcon, LV_ALIGN_LEFT_MID, padding, 0);
    lv_obj_add_flag(baselineWarnIcon, LV_OBJ_FLAG_HIDDEN);
    cachedBaselineWarn = -1;

    // "Adjustment in progress" text (left side, after the alert icon slot; hidden by default)
    adjustmentLabel = lv_label_create(container);
    lv_label_set_text(adjustmentLabel, "Adjusting");
    lv_obj_set_style_text_color(adjustmentLabel, lv_color_hex(0x4ADE80), 0);
    lv_obj_set_style_text_font(adjustmentLabel, getScaledFont(10), 0);
    lv_obj_align(adjustmentLabel, LV_ALIGN_LEFT_MID, padding + scaledX(18), 0);
    lv_obj_add_flag(adjustmentLabel, LV_OBJ_FLAG_HIDDEN);

    // Vehicle battery voltage from the manifold (right side, left of the controller battery; hidden until reported)
    vehicleVoltageLabel = lv_label_create(container);
    lv_label_set_text(vehicleVoltageLabel, "");
    lv_obj_set_style_text_color(vehicleVoltageLabel, lv_color_hex(STATUSBAR_TEXT_COLOR), 0);
    lv_obj_set_style_text_font(vehicleVoltageLabel, getScaledFont(10), 0);
    lv_obj_align(vehicleVoltageLabel, LV_ALIGN_RIGHT_MID, -padding, 0);
    lv_obj_add_flag(vehicleVoltageLabel, LV_OBJ_FLAG_HIDDEN);
    cachedVehicleDeciVolts = 0xFFFF;

#if HAS_BATTERY_SENSE_READING
    // Battery icon (right side)
    batteryIcon = lv_label_create(container);
    lv_label_set_text(batteryIcon, LV_SYMBOL_BATTERY_FULL);
    lv_obj_set_style_text_color(batteryIcon, lv_color_hex(STATUSBAR_ICON_COLOR), 0);
    lv_obj_set_style_text_font(batteryIcon, getScaledFont(10), 0);
    lv_obj_align(batteryIcon, LV_ALIGN_RIGHT_MID, -padding - scaledX(30), 0);

    // Battery percentage label
    batteryLabel = lv_label_create(container);
    lv_label_set_text(batteryLabel, "100%");
    lv_obj_set_style_text_color(batteryLabel, lv_color_hex(STATUSBAR_TEXT_COLOR), 0);
    lv_obj_set_style_text_font(batteryLabel, getScaledFont(10), 0);
    lv_obj_align(batteryLabel, LV_ALIGN_RIGHT_MID, -padding, 0);

    // Apply the saved "Show Battery" setting
    setBatteryVisible(showBatteryReadout());
#endif // HAS_BATTERY_SENSE_READING -- no sense hardware, so no icon/label is created at all
       // (updateBatteryStatus() already early-returns when they are null)

    // Center line marker (pull indicator)
    lv_obj_t* centerLine = lv_obj_create(container);
    lv_obj_remove_style_all(centerLine);
    lv_obj_set_size(centerLine, scaledX(30), scaledY(3));
    lv_obj_align(centerLine, LV_ALIGN_CENTER, 0, 0);
    lv_obj_set_style_bg_color(centerLine, lv_color_hex(PANEL_HANDLE_COLOR), 0);
    lv_obj_set_style_bg_opa(centerLine, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(centerLine, scaledY(2), 0);
    lv_obj_remove_flag(centerLine, LV_OBJ_FLAG_CLICKABLE);

    // Create the pull-down panel
    createPullDownPanel(parent);

    visible = true;
}

void Statusbar::createPullDownPanel(lv_obj_t* parent) {
    const int screenWidth = getScreenWidth();
    const int screenHeight = getScreenHeight();
    const int sectionWidth = screenWidth - scaledX(24);
    const int sectionRadius = scaledY(12);
    const int sectionPadding = scaledX(12);
    const int sectionGap = scaledY(8);

    // Create overlay (dark background)
    overlay = lv_obj_create(parent);
    lv_obj_remove_style_all(overlay);
    lv_obj_set_size(overlay, screenWidth, screenHeight);
    lv_obj_align(overlay, LV_ALIGN_TOP_LEFT, 0, 0);
    lv_obj_set_style_bg_color(overlay, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(overlay, LV_OPA_TRANSP, 0);
    lv_obj_add_flag(overlay, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(overlay, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(overlay, statusbar_overlay_click_cb, LV_EVENT_CLICKED, this);

    // Create pull-down panel (initially off-screen)
    pullDownPanel = lv_obj_create(parent);
    lv_obj_remove_style_all(pullDownPanel);
    lv_obj_set_size(pullDownPanel, screenWidth, screenHeight);
    lv_obj_set_pos(pullDownPanel, 0, -screenHeight);
    lv_obj_set_style_bg_color(pullDownPanel, lv_color_hex(PANEL_BG_COLOR), 0);
    lv_obj_set_style_bg_opa(pullDownPanel, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(pullDownPanel, 0, 0);
    lv_obj_set_style_pad_top(pullDownPanel, scaledY(20), 0);
    lv_obj_set_style_pad_bottom(pullDownPanel, scaledY(60), 0);  // Extra space for handle area
    lv_obj_set_style_pad_left(pullDownPanel, scaledX(12), 0);
    lv_obj_set_style_pad_right(pullDownPanel, scaledX(12), 0);
    lv_obj_set_style_pad_row(pullDownPanel, sectionGap, 0);
    lv_obj_set_flex_flow(pullDownPanel, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(pullDownPanel, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_add_flag(pullDownPanel, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(pullDownPanel, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(pullDownPanel, LV_SCROLLBAR_MODE_AUTO);

    // Helper lambda to create a status row with icon and text
    auto createStatusRow = [&](lv_obj_t* parent, const char* icon, const char* text) -> lv_obj_t* {
        lv_obj_t* row = lv_obj_create(parent);
        lv_obj_remove_style_all(row);
        lv_obj_set_size(row, LV_PCT(100), LV_SIZE_CONTENT);
        lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_column(row, scaledX(8), 0);
        lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE);

        lv_obj_t* iconLabel = lv_label_create(row);
        lv_label_set_text(iconLabel, icon);
        lv_obj_set_style_text_color(iconLabel, lv_color_hex(STATUSBAR_ICON_COLOR), 0);
        lv_obj_set_style_text_font(iconLabel, getScaledFont(10), 0);

        lv_obj_t* textLabel = lv_label_create(row);
        lv_label_set_text(textLabel, text);
        lv_obj_set_style_text_color(textLabel, lv_color_hex(STATUSBAR_TEXT_COLOR), 0);
        lv_obj_set_style_text_font(textLabel, getScaledFont(10), 0);
        lv_obj_set_flex_grow(textLabel, 1);

        return textLabel;
    };

    // ========== BATTERY SECTION ==========
#if HAS_BATTERY_SENSE_READING
    batterySection = lv_obj_create(pullDownPanel);
    lv_obj_remove_style_all(batterySection);
    lv_obj_set_size(batterySection, sectionWidth, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(batterySection, lv_color_hex(PANEL_SECTION_COLOR), 0);
    lv_obj_set_style_bg_opa(batterySection, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(batterySection, sectionRadius, 0);
    lv_obj_set_style_pad_all(batterySection, sectionPadding, 0);
    lv_obj_set_flex_flow(batterySection, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(batterySection, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(batterySection, scaledX(12), 0);
    lv_obj_remove_flag(batterySection, LV_OBJ_FLAG_SCROLLABLE);

    panelBatteryIcon = lv_label_create(batterySection);
    lv_label_set_text(panelBatteryIcon, LV_SYMBOL_BATTERY_FULL);
    lv_obj_set_style_text_color(panelBatteryIcon, lv_color_hex(0x4ADE80), 0);
    lv_obj_set_style_text_font(panelBatteryIcon, getScaledFont(20), 0);

    panelBatteryLabel = lv_label_create(batterySection);
    lv_label_set_text(panelBatteryLabel, "Battery: 100%");
    lv_obj_set_style_text_color(panelBatteryLabel, lv_color_hex(STATUSBAR_TEXT_COLOR), 0);
    lv_obj_set_style_text_font(panelBatteryLabel, getScaledFont(10), 0);
#endif // HAS_BATTERY_SENSE_READING

    // ========== ALERT SECTION ==========
    alertSection = lv_obj_create(pullDownPanel);
    lv_obj_remove_style_all(alertSection);
    lv_obj_set_size(alertSection, sectionWidth, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(alertSection, lv_color_hex(PANEL_SECTION_COLOR), 0);
    lv_obj_set_style_bg_opa(alertSection, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(alertSection, sectionRadius, 0);
    lv_obj_set_style_pad_all(alertSection, sectionPadding, 0);
    lv_obj_set_flex_flow(alertSection, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(alertSection, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(alertSection, scaledX(12), 0);
    lv_obj_remove_flag(alertSection, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(alertSection, LV_OBJ_FLAG_HIDDEN);

    panelAlertIcon = lv_label_create(alertSection);
    lv_label_set_text(panelAlertIcon, LV_SYMBOL_WARNING);
    lv_obj_set_style_text_color(panelAlertIcon, lv_color_hex(STATUSBAR_ICON_COLOR), 0);
    lv_obj_set_style_text_font(panelAlertIcon, getScaledFont(16), 0);

    panelAlertLabel = lv_label_create(alertSection);
    lv_label_set_text(panelAlertLabel, "No alerts");
    lv_obj_set_style_text_color(panelAlertLabel, lv_color_hex(STATUSBAR_TEXT_COLOR), 0);
    lv_obj_set_style_text_font(panelAlertLabel, getScaledFont(10), 0);
    lv_label_set_long_mode(panelAlertLabel, LV_LABEL_LONG_WRAP);
    lv_obj_set_flex_grow(panelAlertLabel, 1);

    // ========== BRIGHTNESS SECTION ==========
    brightnessSection = lv_obj_create(pullDownPanel);
    lv_obj_remove_style_all(brightnessSection);
    lv_obj_set_size(brightnessSection, sectionWidth, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(brightnessSection, lv_color_hex(PANEL_SECTION_COLOR), 0);
    lv_obj_set_style_bg_opa(brightnessSection, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(brightnessSection, sectionRadius, 0);
    lv_obj_set_style_pad_all(brightnessSection, sectionPadding, 0);
    lv_obj_set_flex_flow(brightnessSection, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(brightnessSection, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(brightnessSection, scaledX(12), 0);
    lv_obj_remove_flag(brightnessSection, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t* brightnessIcon = lv_label_create(brightnessSection);
    lv_label_set_text(brightnessIcon, LV_SYMBOL_IMAGE);
    lv_obj_set_style_text_color(brightnessIcon, lv_color_hex(0xFBBF24), 0);
    lv_obj_set_style_text_font(brightnessIcon, getScaledFont(20), 0);

    brightnessSlider = lv_slider_create(brightnessSection);
    lv_obj_set_flex_grow(brightnessSlider, 1);
    lv_obj_set_height(brightnessSlider, scaledY(8));
    lv_slider_set_range(brightnessSlider, 1, 100);
    lv_slider_set_value(brightnessSlider, (int)(getBrightnessFloat() * 100), LV_ANIM_OFF);
    lv_obj_set_style_bg_color(brightnessSlider, lv_color_hex(PANEL_SLIDER_TRACK_COLOR), LV_PART_MAIN);
    lv_obj_set_style_bg_color(brightnessSlider, lv_color_hex(THEME_COLOR_LIGHT), LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(brightnessSlider, lv_color_hex(THEME_COLOR_LIGHT), LV_PART_KNOB);
    lv_obj_set_style_pad_all(brightnessSlider, scaledY(4), LV_PART_KNOB);
    lv_obj_set_style_radius(brightnessSlider, scaledY(4), LV_PART_MAIN);
    lv_obj_set_style_radius(brightnessSlider, scaledY(4), LV_PART_INDICATOR);
    lv_obj_add_event_cb(brightnessSlider, brightness_slider_cb, LV_EVENT_VALUE_CHANGED, this);
    lv_obj_add_event_cb(brightnessSlider, brightness_slider_released_cb, LV_EVENT_RELEASED, this);

    // ========== STATUS SECTION ==========
    statusSection = lv_obj_create(pullDownPanel);
    lv_obj_remove_style_all(statusSection);
    lv_obj_set_size(statusSection, sectionWidth, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_color(statusSection, lv_color_hex(PANEL_SECTION_COLOR), 0);
    lv_obj_set_style_bg_opa(statusSection, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(statusSection, sectionRadius, 0);
    lv_obj_set_style_pad_all(statusSection, sectionPadding, 0);
    lv_obj_set_style_pad_row(statusSection, scaledY(6), 0);
    lv_obj_set_flex_flow(statusSection, LV_FLEX_FLOW_COLUMN);
    lv_obj_remove_flag(statusSection, LV_OBJ_FLAG_SCROLLABLE);

    // Section title
    lv_obj_t* statusTitle = lv_label_create(statusSection);
    lv_label_set_text(statusTitle, "System Status");
    lv_obj_set_style_text_color(statusTitle, lv_color_hex(STATUSBAR_TEXT_COLOR), 0);
    lv_obj_set_style_text_font(statusTitle, getScaledFont(10), 0);
    lv_obj_set_style_pad_bottom(statusTitle, scaledY(4), 0);

    // Status rows with icons
    compressorFrozenLabel = createStatusRow(statusSection, LV_SYMBOL_WARNING, "Compressor Frozen: --");
    accStatusLabel = createStatusRow(statusSection, LV_SYMBOL_POWER, "ACC: --");
    ebrakeStatusLabel = createStatusRow(statusSection, LV_SYMBOL_STOP, "E-Brake: --");
    compressorStatusLabel = createStatusRow(statusSection, LV_SYMBOL_REFRESH, "Compressor: --");
    vehicleBatteryStatusLabel = createStatusRow(statusSection, LV_SYMBOL_CHARGE, "Vehicle Battery: --");
    lv_obj_add_flag(lv_obj_get_parent(vehicleBatteryStatusLabel), LV_OBJ_FLAG_HIDDEN); // shown once the manifold reports a voltage

    // ========== HANDLE BAR AREA (for swipe gesture) ==========
    // Create handle area as sibling to panel (on parent), positioned at bottom when panel is open
    lv_obj_t* handleArea = lv_obj_create(parent);
    lv_obj_remove_style_all(handleArea);
    lv_obj_set_size(handleArea, screenWidth, scaledY(50));
    lv_obj_set_pos(handleArea, 0, -scaledY(50));  // Start off-screen (will animate with panel)
    lv_obj_set_style_bg_opa(handleArea, LV_OPA_TRANSP, 0);
    lv_obj_add_flag(handleArea, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(handleArea, LV_OBJ_FLAG_HIDDEN);  // Hidden initially
    lv_obj_add_event_cb(handleArea, panel_gesture_cb, LV_EVENT_GESTURE, this);
    lv_obj_add_event_cb(handleArea, panel_gesture_cb, LV_EVENT_CLICKED, this);
    lv_obj_remove_flag(handleArea, LV_OBJ_FLAG_SCROLLABLE);

    // Store handleArea pointer for animation
    this->handleBar = handleArea;  // Repurpose handleBar to store the touch area

    // Visual handle bar inside the touch area
    lv_obj_t* handleVisual = lv_obj_create(handleArea);
    lv_obj_remove_style_all(handleVisual);
    lv_obj_set_size(handleVisual, scaledX(50), scaledY(4));
    lv_obj_align(handleVisual, LV_ALIGN_CENTER, 0, 0);
    lv_obj_set_style_bg_color(handleVisual, lv_color_hex(PANEL_HANDLE_COLOR), 0);
    lv_obj_set_style_bg_opa(handleVisual, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(handleVisual, scaledY(2), 0);
    lv_obj_remove_flag(handleVisual, LV_OBJ_FLAG_CLICKABLE);
}

void Statusbar::openPanel() {
    if (panelOpen || !pullDownPanel || !overlay) return;

    panelOpen = true;

    const int screenHeight = getScreenHeight();
    const int handleHeight = scaledY(50);

    // Sync brightness slider value
    if (brightnessSlider) {
        lv_slider_set_value(brightnessSlider, (int)(getBrightnessFloat() * 100), LV_ANIM_OFF);
    }

    // Show overlay instantly
    lv_obj_remove_flag(overlay, LV_OBJ_FLAG_HIDDEN);
    lv_obj_set_style_bg_opa(overlay, LV_OPA_50, 0);
    lv_obj_move_to_index(overlay, -1);  // Bring to front

    // Show panel instantly
    lv_obj_set_y(pullDownPanel, 0);
    lv_obj_move_to_index(pullDownPanel, -1);  // Bring to front

    // Show handle bar area instantly
    if (handleBar) {
        lv_obj_remove_flag(handleBar, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_y(handleBar, screenHeight - handleHeight);
        lv_obj_move_to_index(handleBar, -1);  // Bring to front
    }
}

void Statusbar::closePanel() {
    if (!panelOpen || !pullDownPanel || !overlay) return;

    panelOpen = false;

    const int screenHeight = getScreenHeight();
    const int handleHeight = scaledY(50);

    // Hide overlay instantly
    lv_obj_set_style_bg_opa(overlay, LV_OPA_TRANSP, 0);
    lv_obj_add_flag(overlay, LV_OBJ_FLAG_HIDDEN);

    // Hide panel instantly
    lv_obj_set_y(pullDownPanel, -screenHeight);

    // Hide handle bar area instantly
    if (handleBar) {
        lv_obj_set_y(handleBar, -handleHeight);
        lv_obj_add_flag(handleBar, LV_OBJ_FLAG_HIDDEN);
    }
}

void Statusbar::togglePanel() {
    if (panelOpen) {
        closePanel();
    } else {
        openPanel();
    }
}

void Statusbar::update() {
    updateBatteryStatus();
    updateAlertStatus();
    updateStatusSection();
    updateVehicleBattery();
    updateMotionStatus();
    updateBaselineWarning();
}

void Statusbar::layoutLeftLabels() {
    lv_obj_t* const chain[] = {motionLabel, baselineWarnIcon, adjustmentLabel};
    lv_obj_t* prev = nullptr; // last visible item, the next one sits to its right
    for (lv_obj_t* obj : chain) {
        if (!obj) continue;
        if (prev) {
            lv_obj_update_layout(prev); // need its current text width before aligning next to it
            lv_obj_align_to(obj, prev, LV_ALIGN_OUT_RIGHT_MID, scaledX(6), 0);
        } else {
            lv_obj_align(obj, LV_ALIGN_LEFT_MID, scaledX(8) + (obj == adjustmentLabel ? scaledX(18) : 0), 0);
        }
        if (!lv_obj_has_flag(obj, LV_OBJ_FLAG_HIDDEN)) prev = obj;
    }
}

void Statusbar::updateBaselineWarning() {
    if (!baselineWarnIcon) return;

    int show = (isConnectedToManifold() && isMaintainPressureEnabled() &&
                (statusBittset & (1 << StatusPacketBittset::BASELINE_MISSING))) ? 1 : 0;
    if (show == cachedBaselineWarn) return;
    cachedBaselineWarn = show;

    if (show) lv_obj_remove_flag(baselineWarnIcon, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(baselineWarnIcon, LV_OBJ_FLAG_HIDDEN);
    layoutLeftLabels();
}

void Statusbar::updateMotionStatus() {
    if (!motionLabel) return;

    int state = 0;
    if (isConnectedToManifold()) {
        if (statusBittset & (1 << StatusPacketBittset::VEHICLE_PARKED)) state = 3;
        else if (statusBittset & (1 << StatusPacketBittset::VEHICLE_STABLE)) state = 2;
        else state = 1;
    }
    if (state == cachedMotionState) return;
    cachedMotionState = state;

    if (state == 0) {
        lv_obj_add_flag(motionLabel, LV_OBJ_FLAG_HIDDEN);
    } else {
        static const char* const texts[] = {"", "Moving", "Stable", "Parked"};
        static const uint32_t colors[] = {0, 0xFF6B6B, 0x4ADE80, 0x60A5FA};
        lv_label_set_text(motionLabel, texts[state]);
        lv_obj_set_style_text_color(motionLabel, lv_color_hex(colors[state]), 0);
        lv_obj_remove_flag(motionLabel, LV_OBJ_FLAG_HIDDEN);
    }
    layoutLeftLabels(); // was: aligned adjustmentLabel to motionLabel here
}

void Statusbar::updateVehicleBattery() {
    uint16_t deciVolts = (manifoldBatteryMilliVolts + 50) / 100; // +50 rounds to the nearest 0.1V instead of truncating
    if (deciVolts == cachedVehicleDeciVolts) return;
    cachedVehicleDeciVolts = deciVolts;

    bool show = deciVolts > 0; // 0 = manifold has no battery reading (older board or broken sense)
    lv_color_t color = lv_color_hex(manifoldBatteryMilliVolts < BATTERY_SHUTDOWN_MV ? 0xFF6B6B : STATUSBAR_TEXT_COLOR);
    char buf[32];

    if (vehicleVoltageLabel) {
        if (show) {
            snprintf(buf, sizeof(buf), "%u.%uV", deciVolts / 10, deciVolts % 10);
            lv_label_set_text(vehicleVoltageLabel, buf);
            lv_obj_set_style_text_color(vehicleVoltageLabel, color, 0);
            lv_obj_align(vehicleVoltageLabel, LV_ALIGN_RIGHT_MID, (showBatteryReadout() ? -scaledX(70) : -scaledX(8)), 0); // sit left of the controller battery when it is shown
            lv_obj_remove_flag(vehicleVoltageLabel, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(vehicleVoltageLabel, LV_OBJ_FLAG_HIDDEN);
        }
    }

    if (vehicleBatteryStatusLabel) {
        lv_obj_t* row = lv_obj_get_parent(vehicleBatteryStatusLabel);
        if (show) {
            snprintf(buf, sizeof(buf), "Vehicle Battery: %u.%uV", deciVolts / 10, deciVolts % 10);
            lv_label_set_text(vehicleBatteryStatusLabel, buf);
            lv_obj_set_style_text_color(vehicleBatteryStatusLabel, color, 0);
            lv_obj_remove_flag(row, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(row, LV_OBJ_FLAG_HIDDEN);
        }
    }
}

void Statusbar::updateBatteryStatus() {
    if (!batteryLabel || !batteryIcon) return;

    char* battStr = getBatteryVoltageString();
    // Empty is "no reading yet", which atoi() cannot tell apart from 0%. Leave the widget as it
    // is rather than paint a flat battery over missing data.
    if (!battStr || !battStr[0]) return;

    // Only update labels when battery string actually changed
    bool textChanged = (strcmp(cachedBattStr, battStr) != 0);
    if (textChanged) {
        strncpy(cachedBattStr, battStr, sizeof(cachedBattStr) - 1);
        cachedBattStr[sizeof(cachedBattStr) - 1] = '\0';

        lv_label_set_text(batteryLabel, battStr);

        if (panelBatteryLabel) {
            static char fullBattStr[48];
            if (isBatteryCharging()) {
                snprintf(fullBattStr, sizeof(fullBattStr), "Battery: %s (Charging)", battStr);
            } else {
                snprintf(fullBattStr, sizeof(fullBattStr), "Battery: %s", battStr);
            }
            lv_label_set_text(panelBatteryLabel, fullBattStr);
        }
    }

    // Determine battery icon
    bool isCharging = isBatteryCharging();
    int percent = atoi(battStr);

    const char* icon;
    if (isCharging) {
        icon = LV_SYMBOL_CHARGE;
    } else if (percent > 75) {
        icon = LV_SYMBOL_BATTERY_FULL;
    } else if (percent > 50) {
        icon = LV_SYMBOL_BATTERY_3;
    } else if (percent > 25) {
        icon = LV_SYMBOL_BATTERY_2;
    } else if (percent > 10) {
        icon = LV_SYMBOL_BATTERY_1;
    } else {
        icon = LV_SYMBOL_BATTERY_EMPTY;
    }

    // Determine battery color based on level
    uint32_t battColor;
    if (isCharging) {
        battColor = 0x60A5FA; // Blue when charging
    } else if (percent > 50) {
        battColor = 0x4ADE80; // Green for good
    } else if (percent > 20) {
        battColor = 0xFBBF24; // Yellow for medium
    } else {
        battColor = 0xFF6B6B; // Red for low
    }

    // Only update icon/color when they actually changed
    if (icon != cachedBattIcon) {
        cachedBattIcon = icon;
        lv_label_set_text(batteryIcon, icon);
        if (panelBatteryIcon) {
            lv_label_set_text(panelBatteryIcon, icon);
        }
    }

    if (battColor != cachedBattColor) {
        cachedBattColor = battColor;
        lv_obj_set_style_text_color(batteryIcon, lv_color_hex(battColor), 0);
        if (panelBatteryIcon) {
            lv_obj_set_style_text_color(panelBatteryIcon, lv_color_hex(battColor), 0);
        }
    }
}

void Statusbar::updateAlertStatus() {
    if (!alertIcon) return;

    // TODO: Future improvement Wire up the alert icon for other features such as bluetooth unable to find device or something else important. It's just kind of broken at the moment if i allow this, it never goes away.
    bool hasAlert = false;//globalAlertState.hasActiveAlert;

    // Only update when alert state actually changes
    if (hasAlert == hasActiveAlert) return;

    if (hasAlert) {
        lv_obj_remove_flag(alertIcon, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_style_text_color(alertIcon, globalAlertState.currentColor, 0);

        if (panelAlertLabel) {
            lv_label_set_text(panelAlertLabel, globalAlertState.currentMessage);
        }
        if (panelAlertIcon) {
            lv_obj_set_style_text_color(panelAlertIcon, globalAlertState.currentColor, 0);
        }
        lv_obj_remove_flag(alertSection, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(alertIcon, LV_OBJ_FLAG_HIDDEN);

        lv_obj_add_flag(alertSection, LV_OBJ_FLAG_HIDDEN);
    }

    hasActiveAlert = hasAlert;
}

void Statusbar::updateStatusSection() {
    // "Adjustment in progress" text lives on the main bar, not the pull-down panel,
    // so update it independently of statusSection existing.
    if (adjustmentLabel) {
        bool adjusting = statusBittset & (1 << StatusPacketBittset::ADJUSTMENT_IN_PROGRESS);
        bool currentlyHidden = lv_obj_has_flag(adjustmentLabel, LV_OBJ_FLAG_HIDDEN);
        if (adjusting && currentlyHidden) {
            lv_obj_remove_flag(adjustmentLabel, LV_OBJ_FLAG_HIDDEN);
        } else if (!adjusting && !currentlyHidden) {
            lv_obj_add_flag(adjustmentLabel, LV_OBJ_FLAG_HIDDEN);
        }
    }

    if (!statusSection) return;

    // Skip entirely if nothing changed
    if (statusBittset == cachedStatusBits) return;
    cachedStatusBits = statusBittset;

    // Compressor Frozen
    if (compressorFrozenLabel) {
        bool frozen = statusBittset & (1 << StatusPacketBittset::COMPRESSOR_FROZEN);
        lv_label_set_text(compressorFrozenLabel, frozen ? "Frozen: Yes" : "Frozen: No");
        lv_obj_t* row = lv_obj_get_parent(compressorFrozenLabel);
        lv_obj_t* icon = lv_obj_get_child(row, 0);
        if (icon) {
            lv_obj_set_style_text_color(icon, frozen ? lv_color_hex(0xFF6B6B) : lv_color_hex(STATUSBAR_ICON_COLOR), 0);
        }
        lv_obj_set_style_text_color(compressorFrozenLabel,
            frozen ? lv_color_hex(0xFF6B6B) : lv_color_hex(STATUSBAR_TEXT_COLOR), 0);
    }

    // ACC Status
    if (accStatusLabel) {
        bool accOn = statusBittset & (1 << StatusPacketBittset::ACC_STATUS_ON);
        lv_label_set_text(accStatusLabel, accOn ? "ACC: On" : "ACC: Off");
        lv_obj_t* row = lv_obj_get_parent(accStatusLabel);
        lv_obj_t* icon = lv_obj_get_child(row, 0);
        if (icon) {
            lv_obj_set_style_text_color(icon, accOn ? lv_color_hex(0x4ADE80) : lv_color_hex(STATUSBAR_ICON_COLOR), 0);
        }
        lv_obj_set_style_text_color(accStatusLabel,
            accOn ? lv_color_hex(0x4ADE80) : lv_color_hex(STATUSBAR_TEXT_COLOR), 0);
    }

    // E-Brake Status
    if (ebrakeStatusLabel) {
        bool ebrakeOn = statusBittset & (1 << StatusPacketBittset::EBRAKE_STATUS_ON);
        lv_label_set_text(ebrakeStatusLabel, !isEbrakeConnected() ? "E-Brake: N/C" : ebrakeOn ? "E-Brake: On" : "E-Brake: Off");
        lv_obj_t* row = lv_obj_get_parent(ebrakeStatusLabel);
        lv_obj_t* icon = lv_obj_get_child(row, 0);
        if (icon) {
            lv_obj_set_style_text_color(icon, ebrakeOn ? lv_color_hex(0xFBBF24) : lv_color_hex(STATUSBAR_ICON_COLOR), 0);
        }
        lv_obj_set_style_text_color(ebrakeStatusLabel,
            ebrakeOn ? lv_color_hex(0xFBBF24) : lv_color_hex(STATUSBAR_TEXT_COLOR), 0);
    }

    // Compressor Status
    if (compressorStatusLabel) {
        bool compressorOn = statusBittset & (1 << StatusPacketBittset::COMPRESSOR_STATUS_ON);
        lv_label_set_text(compressorStatusLabel, compressorOn ? "Compressor: Running" : "Compressor: Off");
        lv_obj_t* row = lv_obj_get_parent(compressorStatusLabel);
        lv_obj_t* icon = lv_obj_get_child(row, 0);
        if (icon) {
            lv_obj_set_style_text_color(icon, compressorOn ? lv_color_hex(0x4ADE80) : lv_color_hex(STATUSBAR_ICON_COLOR), 0);
        }
        lv_obj_set_style_text_color(compressorStatusLabel,
            compressorOn ? lv_color_hex(0x4ADE80) : lv_color_hex(STATUSBAR_TEXT_COLOR), 0);
    }
}

void Statusbar::show() {
    if (container) {
        lv_obj_remove_flag(container, LV_OBJ_FLAG_HIDDEN);
    }
    visible = true;
}

void Statusbar::hide() {
    if (container) {
        lv_obj_add_flag(container, LV_OBJ_FLAG_HIDDEN);
    }
    visible = false;
}

void Statusbar::setBatteryVisible(bool batteryVisible) {
    cachedVehicleDeciVolts = 0xFFFF; // re-place the vehicle voltage label on the next update
    if (batteryIcon) {
        if (batteryVisible) {
            lv_obj_remove_flag(batteryIcon, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(batteryIcon, LV_OBJ_FLAG_HIDDEN);
        }
    }
    if (batteryLabel) {
        if (batteryVisible) {
            lv_obj_remove_flag(batteryLabel, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(batteryLabel, LV_OBJ_FLAG_HIDDEN);
        }
    }
}

void Statusbar::cleanup() {
    container = nullptr;
    batteryIcon = nullptr;
    batteryLabel = nullptr;
    alertIcon = nullptr;
    adjustmentLabel = nullptr;
    overlay = nullptr;
    pullDownPanel = nullptr;
    batterySection = nullptr;
    alertSection = nullptr;
    brightnessSection = nullptr;
    brightnessSlider = nullptr;
    handleBar = nullptr;
    panelBatteryIcon = nullptr;
    panelBatteryLabel = nullptr;
    panelAlertIcon = nullptr;
    panelAlertLabel = nullptr;
    statusSection = nullptr;
    compressorFrozenLabel = nullptr;
    accStatusLabel = nullptr;
    ebrakeStatusLabel = nullptr;
    compressorStatusLabel = nullptr;
    vehicleVoltageLabel = nullptr;
    vehicleBatteryStatusLabel = nullptr;
    motionLabel = nullptr;
    baselineWarnIcon = nullptr;
    cachedVehicleDeciVolts = 0xFFFF;
    cachedMotionState = -1;
    cachedBaselineWarn = -1;
    visible = false;
    panelOpen = false;
    hasActiveAlert = false;
}

int Statusbar::getHeight() {
    return STATUSBAR_HEIGHT;
}

// Static callback functions
static void statusbar_click_cb(lv_event_t* e) {
    Statusbar* statusbar = (Statusbar*)lv_event_get_user_data(e);
    if (statusbar) {
        statusbar->togglePanel();
    }
}

static void statusbar_overlay_click_cb(lv_event_t* e) {
    Statusbar* statusbar = (Statusbar*)lv_event_get_user_data(e);
    if (statusbar) {
        statusbar->closePanel();
    }
}

static void brightness_slider_cb(lv_event_t* e) {
    lv_obj_t* slider = (lv_obj_t*)lv_event_get_target(e);
    int32_t val = lv_slider_get_value(slider);
    set_brightness(val / 100.0f);
}

static void brightness_slider_released_cb(lv_event_t* e) {
    lv_obj_t* slider = (lv_obj_t*)lv_event_get_target(e);
    int32_t val = lv_slider_get_value(slider);
    setbrightness((byte)val);
}

static void panel_gesture_cb(lv_event_t* e) {
    Statusbar* statusbar = (Statusbar*)lv_event_get_user_data(e);
    if (!statusbar) return;

    lv_event_code_t code = lv_event_get_code(e);

    if (code == LV_EVENT_GESTURE) {
        lv_dir_t dir = lv_indev_get_gesture_dir(lv_indev_active());
        // Swipe up to close the panel
        if (dir == LV_DIR_TOP) {
            statusbar->closePanel();
        }
    } else if (code == LV_EVENT_CLICKED) {
        // Tap on handle area also closes panel
        statusbar->closePanel();
    }
}

#endif /* !SCREEN_MODE_CIRCLE */
