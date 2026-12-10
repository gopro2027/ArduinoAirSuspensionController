#include "device_lib_exports.h"
#include "ui_scrSettings.h"
#include "../../utils/util.h"
#include <math.h>

struct ColorPickerData {
    lv_obj_t *overlay = nullptr;
    lv_obj_t *wheel = nullptr;
    lv_obj_t *lightnessSlider = nullptr;
    lv_obj_t *selector = nullptr;
    lv_obj_t *applyBtn = nullptr;
    lv_obj_t *applyLabel = nullptr;
    uint16_t hue = 0;
    uint8_t saturation = 100;
#ifdef HAS_ROTARY_ENCODER
    int lastKnobCount = 0;
#endif
};

static ColorPickerData *s_activeColorPicker = nullptr;

static void updateColorPreview(ColorPickerData *data)
{
    const uint8_t value = (uint8_t)lv_slider_get_value(data->lightnessSlider);
    const lv_color_t color = lv_color_hsv_to_rgb(data->hue, data->saturation, value);
    const lv_color_t textColor = value > 58 ? lv_color_hex(0x111111) : lv_color_white();
    if (data->lightnessSlider) {
        lv_obj_set_style_bg_color(data->lightnessSlider, lv_color_hsv_to_rgb(data->hue, data->saturation, 28), LV_PART_MAIN);
        lv_obj_set_style_bg_color(data->lightnessSlider, color, LV_PART_INDICATOR);
    }
    if (data->applyBtn) lv_obj_set_style_bg_color(data->applyBtn, color, 0);
    if (data->applyLabel) lv_obj_set_style_text_color(data->applyLabel, textColor, 0);

    const int32_t diameter = lv_obj_get_width(data->wheel);
    const float radius = (float)diameter * 0.43f;
    const float angle = ((float)data->hue - 90.0f) * 0.01745329252f;
    const int32_t x = (int32_t)lroundf(cosf(angle) * radius);
    const int32_t y = (int32_t)lroundf(sinf(angle) * radius);
    lv_obj_align(data->selector, LV_ALIGN_CENTER, x, y);
}

static void hueWheelEventCb(lv_event_t *e)
{
    ColorPickerData *data = (ColorPickerData *)lv_event_get_user_data(e);
    const lv_event_code_t code = lv_event_get_code(e);
    if (code != LV_EVENT_PRESSED && code != LV_EVENT_PRESSING && code != LV_EVENT_CLICKED)
        return;

    lv_indev_t *indev = lv_indev_active();
    if (!indev)
        return;
    lv_point_t point;
    lv_indev_get_point(indev, &point);
    lv_area_t area;
    lv_obj_get_coords(data->wheel, &area);
    const float centerX = (area.x1 + area.x2) * 0.5f;
    const float centerY = (area.y1 + area.y2) * 0.5f;
    float angle = atan2f((float)point.y - centerY, (float)point.x - centerX) * 57.2957795f + 90.0f;
    if (angle < 0.0f)
        angle += 360.0f;
    data->hue = (uint16_t)lroundf(angle) % 360U;
    updateColorPreview(data);
}

static void lightnessChangedCb(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_VALUE_CHANGED)
        return;
    updateColorPreview((ColorPickerData *)lv_event_get_user_data(e));
}

void ScrSettings::showColorPickerModal()
{
    const int screenWidth = getScreenWidth();
    const int screenHeight = getScreenHeight();
    const int diameter = (screenWidth < screenHeight ? screenWidth : screenHeight) - scaledX(18);
    const uint32_t currentColor = THEME_COLOR_LIGHT;
    const lv_color_hsv_t initial = lv_color_rgb_to_hsv(
        (uint8_t)(currentColor >> 16), (uint8_t)(currentColor >> 8), (uint8_t)currentColor);

    ColorPickerData *data = new ColorPickerData();
    data->hue = initial.h;
    data->saturation = initial.s ? initial.s : 100;

    lv_obj_t *overlay = lv_obj_create(lv_screen_active());
    lv_obj_remove_style_all(overlay);
    lv_obj_set_size(overlay, screenWidth, screenHeight);
    lv_obj_set_style_bg_color(overlay, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(overlay, LV_OPA_COVER, 0);
    lv_obj_clear_flag(overlay, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(overlay, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_move_foreground(overlay);
    lv_obj_add_event_cb(overlay, [](lv_event_t *e) { lv_event_stop_bubbling(e); }, LV_EVENT_ALL, nullptr);
    data->overlay = overlay;

    // Build a smooth full spectrum ring from short, overlapping colored arc segments.
    data->wheel = lv_obj_create(overlay);
    lv_obj_remove_style_all(data->wheel);
    lv_obj_set_size(data->wheel, diameter, diameter);
    lv_obj_align(data->wheel, LV_ALIGN_CENTER, 0, 0);
    lv_obj_clear_flag(data->wheel, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(data->wheel, LV_OBJ_FLAG_SCROLLABLE);

    const int segmentCount = 72;
    for (int i = 0; i < segmentCount; i++) {
        lv_obj_t *segment = lv_arc_create(overlay);
        lv_obj_set_size(segment, diameter, diameter);
        lv_obj_align(segment, LV_ALIGN_CENTER, 0, 0);
        lv_arc_set_range(segment, 0, 100);
        lv_arc_set_value(segment, 100);
        lv_arc_set_rotation(segment, 270);
        lv_arc_set_bg_angles(segment, 0, 0);
        lv_arc_set_angles(segment, i * 5, i * 5 + 6);
        lv_obj_set_style_arc_width(segment, scaledX(17), LV_PART_INDICATOR);
        lv_obj_set_style_arc_rounded(segment, true, LV_PART_INDICATOR);
        lv_obj_set_style_arc_color(segment, lv_color_hsv_to_rgb((uint16_t)(i * 5), 100, 100), LV_PART_INDICATOR);
        lv_obj_set_style_arc_opa(segment, LV_OPA_COVER, LV_PART_INDICATOR);
        lv_obj_set_style_arc_opa(segment, LV_OPA_TRANSP, LV_PART_MAIN);
        lv_obj_set_style_bg_opa(segment, LV_OPA_TRANSP, LV_PART_KNOB);
        lv_obj_set_style_border_width(segment, 0, LV_PART_MAIN);
        lv_obj_add_flag(segment, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(segment, hueWheelEventCb, LV_EVENT_PRESSED, data);
        lv_obj_add_event_cb(segment, hueWheelEventCb, LV_EVENT_PRESSING, data);
        lv_obj_add_event_cb(segment, hueWheelEventCb, LV_EVENT_CLICKED, data);
    }

    data->selector = lv_obj_create(overlay);
    lv_obj_remove_style_all(data->selector);
    lv_obj_set_size(data->selector, scaledX(19), scaledX(19));
    lv_obj_set_style_radius(data->selector, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(data->selector, lv_color_white(), 0);
    lv_obj_set_style_bg_opa(data->selector, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(data->selector, scaledX(2), 0);
    lv_obj_set_style_border_color(data->selector, lv_color_black(), 0);
    lv_obj_clear_flag(data->selector, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(data->selector, LV_OBJ_FLAG_SCROLLABLE);

    // Lightness control and actions sit within the wheel.
    data->lightnessSlider = lv_slider_create(overlay);
    const int innerSliderWidth = diameter - 2 * scaledX(17) - scaledX(22);
    lv_obj_set_size(data->lightnessSlider, innerSliderWidth, scaledY(18));
    lv_obj_align(data->lightnessSlider, LV_ALIGN_CENTER, 0, -scaledY(8));
    lv_slider_set_range(data->lightnessSlider, 0, 100);
    lv_slider_set_value(data->lightnessSlider, initial.v, LV_ANIM_OFF);
    lv_obj_set_style_bg_color(data->lightnessSlider, lv_color_white(), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(data->lightnessSlider, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(data->lightnessSlider, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_color(data->lightnessSlider, lv_color_white(), LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(data->lightnessSlider, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_obj_set_style_radius(data->lightnessSlider, LV_RADIUS_CIRCLE, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(data->lightnessSlider, lv_color_white(), LV_PART_KNOB);
    lv_obj_set_style_radius(data->lightnessSlider, LV_RADIUS_CIRCLE, LV_PART_KNOB);
    lv_obj_set_style_pad_all(data->lightnessSlider, scaledX(5), LV_PART_KNOB);
    lv_obj_add_event_cb(data->lightnessSlider, lightnessChangedCb, LV_EVENT_VALUE_CHANGED, data);

    lv_obj_t *applyBtn = lv_btn_create(overlay);
    lv_obj_set_size(applyBtn, scaledX(100), scaledY(30));
    lv_obj_align(applyBtn, LV_ALIGN_CENTER, 0, scaledY(30));
    lv_obj_set_style_bg_color(applyBtn, lv_color_white(), 0);
    lv_obj_set_style_bg_opa(applyBtn, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(applyBtn, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(applyBtn, 0, 0);
    data->applyBtn = applyBtn;
    lv_obj_t *applyLabel = lv_label_create(applyBtn);
    data->applyLabel = applyLabel;
    lv_label_set_text(applyLabel, "Apply");
    lv_obj_set_style_text_color(applyLabel, lv_color_black(), 0);
    lv_obj_center(applyLabel);

    lv_obj_t *cancelBtn = lv_btn_create(overlay);
    lv_obj_set_size(cancelBtn, scaledX(100), scaledY(28));
    lv_obj_align(cancelBtn, LV_ALIGN_CENTER, 0, scaledY(64));
    lv_obj_set_style_bg_color(cancelBtn, lv_color_hex(0x666666), 0);
    lv_obj_set_style_bg_opa(cancelBtn, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(cancelBtn, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(cancelBtn, 0, 0);
    lv_obj_t *cancelLabel = lv_label_create(cancelBtn);
    lv_label_set_text(cancelLabel, "Cancel");
    lv_obj_set_style_text_color(cancelLabel, lv_color_hex(0xBBBBBB), 0);
    lv_obj_center(cancelLabel);

    lv_obj_add_event_cb(cancelBtn, [](lv_event_t *e) {
        if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
        ColorPickerData *data = (ColorPickerData *)lv_event_get_user_data(e);
        s_activeColorPicker = nullptr;
        lv_obj_delete(data->overlay);
        delete data;
    }, LV_EVENT_CLICKED, data);

    lv_obj_add_event_cb(applyBtn, [](lv_event_t *e) {
        if (lv_event_get_code(e) != LV_EVENT_CLICKED) return;
        ColorPickerData *data = (ColorPickerData *)lv_event_get_user_data(e);
        s_activeColorPicker = nullptr;
        const uint8_t value = (uint8_t)lv_slider_get_value(data->lightnessSlider);
        const lv_color_t color = lv_color_hsv_to_rgb(data->hue, data->saturation, value);
        const uint32_t hex = lv_color_to_u32(color) & 0xFFFFFFU;
        const uint8_t r = (uint8_t)(hex >> 16);
        const uint8_t g = (uint8_t)(hex >> 8);
        const uint8_t b = (uint8_t)hex;
        setthemeColorLight(hex);
        setthemeColorDark(((uint32_t)(r / 2) << 16) | ((uint32_t)(g / 2) << 8) | (b / 2));
        setthemeColorMedium(((uint32_t)(r * 3 / 4) << 16) | ((uint32_t)(g * 3 / 4) << 8) | (b * 3 / 4));
        lv_obj_delete(data->overlay);
        delete data;
        runNextFrame([]() { reinitializeScreensWithBlackSplash(); });
    }, LV_EVENT_CLICKED, data);

    lv_obj_update_layout(overlay);
    updateColorPreview(data);
    s_activeColorPicker = data;
#ifdef HAS_ROTARY_ENCODER
    if (g_knob_handle) data->lastKnobCount = iot_knob_get_count_value(g_knob_handle);
#endif
}

bool ScrSettings::updateColorPickerKnob()
{
#ifdef HAS_ROTARY_ENCODER
    ColorPickerData *data = s_activeColorPicker;
    if (!data || !g_knob_handle)
        return false;
    const int currentCount = iot_knob_get_count_value(g_knob_handle);
    const int delta = currentCount - data->lastKnobCount;
    if (!delta)
        return true;
    data->lastKnobCount = currentCount;
    int hue = ((int)data->hue + delta * 5) % 360;
    if (hue < 0)
        hue += 360;
    data->hue = (uint16_t)hue;
    updateColorPreview(data);
    return true;
#else
    return false;
#endif
}