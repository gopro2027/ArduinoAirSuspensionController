#include "device_lib_exports.h"
#include "ui_scrSettings.h"
#include "../../utils/util.h"
#include <math.h>

struct ColorPickerData {
    lv_obj_t *overlay = nullptr;
    lv_obj_t *wheel = nullptr;
    lv_obj_t *hexLabel = nullptr;
    lv_obj_t *saturationSlider = nullptr;
    lv_obj_t *lightnessSlider = nullptr;
    lv_obj_t *selector = nullptr;
    lv_obj_t *applyBtn = nullptr;
    lv_obj_t *applyLabel = nullptr;
    int32_t diameter = 0;
    int32_t ringWidth = 0;
    uint16_t hue = 0;
    bool draggingHue = false;
    bool edited = false; // HSV round-trip is lossy, so keep the exact original until edited
    uint32_t originalHex = 0;
#ifdef HAS_ROTARY_ENCODER
    int lastKnobCount = 0;
#endif
};

static ColorPickerData *s_activeColorPicker = nullptr;

static lv_color_t pickedColor(ColorPickerData *data)
{
    if (!data->edited)
        return lv_color_hex(data->originalHex);
    return lv_color_hsv_to_rgb(data->hue, (uint8_t)lv_slider_get_value(data->saturationSlider),
                               (uint8_t)lv_slider_get_value(data->lightnessSlider));
}

static void updateColorPreview(ColorPickerData *data)
{
    const uint8_t sat = (uint8_t)lv_slider_get_value(data->saturationSlider);
    const uint8_t value = (uint8_t)lv_slider_get_value(data->lightnessSlider);
    const lv_color_t color = pickedColor(data);

    lv_obj_set_style_bg_color(data->saturationSlider, lv_color_hsv_to_rgb(data->hue, 0, value), LV_PART_MAIN);
    lv_obj_set_style_bg_grad_color(data->saturationSlider, lv_color_hsv_to_rgb(data->hue, 100, value), LV_PART_MAIN);
    lv_obj_set_style_bg_grad_color(data->lightnessSlider, lv_color_hsv_to_rgb(data->hue, sat, 100), LV_PART_MAIN);
    lv_obj_set_style_bg_color(data->applyBtn, color, 0);
    lv_obj_set_style_text_color(data->applyLabel, lv_color_luminance(color) > 140 ? lv_color_hex(0x111111) : lv_color_white(), 0);
    const uint32_t hex = lv_color_to_u32(color) & 0xFFFFFFU;
    lv_label_set_text_fmt(data->hexLabel, "#%06lX", (unsigned long)hex);

    const float radius = (float)(data->diameter - data->ringWidth) * 0.5f;
    const float angle = ((float)data->hue - 90.0f) * 0.01745329252f;
    lv_obj_set_style_bg_color(data->selector, lv_color_hsv_to_rgb(data->hue, 100, 100), 0);
    lv_obj_align(data->selector, LV_ALIGN_CENTER, (int32_t)lroundf(cosf(angle) * radius), (int32_t)lroundf(sinf(angle) * radius));
}

// Draws the spectrum ring directly, so it costs no widgets on the LVGL heap.
static void ringDrawCb(lv_event_t *e)
{
    ColorPickerData *data = (ColorPickerData *)lv_event_get_user_data(e);
    lv_area_t area;
    lv_obj_get_coords(data->wheel, &area);
    lv_draw_arc_dsc_t dsc;
    lv_draw_arc_dsc_init(&dsc);
    dsc.center.x = (area.x1 + area.x2) / 2;
    dsc.center.y = (area.y1 + area.y2) / 2;
    dsc.radius = (uint16_t)(lv_area_get_width(&area) / 2);
    dsc.width = data->ringWidth;
    for (int h = 0; h < 360; h += 5) {
        dsc.color = lv_color_hsv_to_rgb((uint16_t)h, 100, 100);
        dsc.start_angle = (h + 270) % 360;
        dsc.end_angle = (h + 276) % 360;
        lv_draw_arc(lv_event_get_layer(e), &dsc);
    }
}

static void hueWheelEventCb(lv_event_t *e)
{
    ColorPickerData *data = (ColorPickerData *)lv_event_get_user_data(e);
    lv_indev_t *indev = lv_indev_active();
    if (!indev)
        return;
    lv_point_t point;
    lv_indev_get_point(indev, &point);
    lv_area_t area;
    lv_obj_get_coords(data->wheel, &area);
    const float centerX = (area.x1 + area.x2) * 0.5f;
    const float centerY = (area.y1 + area.y2) * 0.5f;
    if (lv_event_get_code(e) == LV_EVENT_PRESSED) {
        // Only a press that starts on the ring band drags the hue.
        const float dist = hypotf((float)point.x - centerX, (float)point.y - centerY);
        const float slack = (float)scaledX(6);
        data->draggingHue = dist <= data->diameter * 0.5f + slack && dist >= data->diameter * 0.5f - data->ringWidth - slack;
    }
    if (!data->draggingHue)
        return;
    float angle = atan2f((float)point.y - centerY, (float)point.x - centerX) * 57.2957795f + 90.0f;
    if (angle < 0.0f)
        angle += 360.0f;
    data->hue = (uint16_t)lroundf(angle) % 360U;
    data->edited = true;
    updateColorPreview(data);
}

static void sliderChangedCb(lv_event_t *e)
{
    ColorPickerData *data = (ColorPickerData *)lv_event_get_user_data(e);
    data->edited = true;
    updateColorPreview(data);
}

static lv_obj_t *createGradientSlider(lv_obj_t *parent, int32_t width, int32_t y, int32_t initial, ColorPickerData *data)
{
    lv_obj_t *slider = lv_slider_create(parent);
    lv_obj_set_size(slider, width, scaledY(18));
    lv_obj_align(slider, LV_ALIGN_CENTER, 0, y);
    lv_slider_set_range(slider, 0, 100);
    lv_slider_set_value(slider, initial, LV_ANIM_OFF);
    lv_obj_set_style_bg_opa(slider, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(slider, lv_color_black(), LV_PART_MAIN);
    lv_obj_set_style_bg_grad_dir(slider, LV_GRAD_DIR_HOR, LV_PART_MAIN);
    lv_obj_set_style_radius(slider, LV_RADIUS_CIRCLE, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(slider, LV_OPA_TRANSP, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(slider, lv_color_white(), LV_PART_KNOB);
    lv_obj_set_style_radius(slider, LV_RADIUS_CIRCLE, LV_PART_KNOB);
    lv_obj_set_style_pad_all(slider, scaledX(5), LV_PART_KNOB);
    lv_obj_set_style_border_width(slider, scaledX(2), LV_PART_KNOB);
    lv_obj_set_style_border_color(slider, lv_color_hex(0x333333), LV_PART_KNOB);
    lv_obj_add_event_cb(slider, sliderChangedCb, LV_EVENT_VALUE_CHANGED, data);
    return slider;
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
    data->originalHex = currentColor & 0xFFFFFFU;
    data->diameter = diameter;
    data->ringWidth = scaledX(17);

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

    data->wheel = lv_obj_create(overlay);
    lv_obj_remove_style_all(data->wheel);
    lv_obj_set_size(data->wheel, diameter, diameter);
    lv_obj_align(data->wheel, LV_ALIGN_CENTER, 0, 0);
    lv_obj_clear_flag(data->wheel, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(data->wheel, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(data->wheel, ringDrawCb, LV_EVENT_DRAW_MAIN, data);
    lv_obj_add_event_cb(data->wheel, hueWheelEventCb, LV_EVENT_PRESSED, data);
    lv_obj_add_event_cb(data->wheel, hueWheelEventCb, LV_EVENT_PRESSING, data);

    data->selector = lv_obj_create(overlay);
    lv_obj_remove_style_all(data->selector);
    lv_obj_set_size(data->selector, scaledX(19), scaledX(19));
    lv_obj_set_style_radius(data->selector, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(data->selector, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(data->selector, scaledX(3), 0);
    lv_obj_set_style_border_color(data->selector, lv_color_white(), 0);
    lv_obj_clear_flag(data->selector, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(data->selector, LV_OBJ_FLAG_SCROLLABLE);

    // Lightness control and actions sit within the wheel.
    data->hexLabel = lv_label_create(overlay);
    lv_obj_set_style_text_font(data->hexLabel, getScaledFont(16), 0);
    lv_obj_set_style_text_color(data->hexLabel, lv_color_white(), 0);
    lv_obj_align(data->hexLabel, LV_ALIGN_CENTER, 0, -scaledY(62));

    const int sliderWidth = diameter - 2 * data->ringWidth - scaledX(40);
    data->saturationSlider = createGradientSlider(overlay, sliderWidth, -scaledY(32), initial.s, data);
    data->lightnessSlider = createGradientSlider(overlay, sliderWidth, -scaledY(2), initial.v, data);

    lv_obj_t *applyBtn = lv_btn_create(overlay);
    lv_obj_set_size(applyBtn, scaledX(100), scaledY(30));
    lv_obj_align(applyBtn, LV_ALIGN_CENTER, 0, scaledY(28));
    lv_obj_set_style_bg_opa(applyBtn, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(applyBtn, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(applyBtn, 1, 0);
    lv_obj_set_style_border_color(applyBtn, lv_color_hex(0x555555), 0);
    data->applyBtn = applyBtn;
    lv_obj_t *applyLabel = lv_label_create(applyBtn);
    data->applyLabel = applyLabel;
    lv_label_set_text(applyLabel, "Apply");
    lv_obj_set_style_text_font(applyLabel, getScaledFont(14), 0);
    lv_obj_center(applyLabel);

    lv_obj_t *cancelBtn = lv_btn_create(overlay);
    lv_obj_set_size(cancelBtn, scaledX(100), scaledY(28));
    lv_obj_align(cancelBtn, LV_ALIGN_CENTER, 0, scaledY(60));
    lv_obj_set_style_bg_color(cancelBtn, lv_color_hex(0x666666), 0);
    lv_obj_set_style_bg_opa(cancelBtn, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(cancelBtn, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(cancelBtn, 0, 0);
    lv_obj_t *cancelLabel = lv_label_create(cancelBtn);
    lv_label_set_text(cancelLabel, "Cancel");
    lv_obj_set_style_text_font(cancelLabel, getScaledFont(14), 0);
    lv_obj_set_style_text_color(cancelLabel, lv_color_hex(0xBBBBBB), 0);
    lv_obj_center(cancelLabel);

    lv_obj_add_event_cb(cancelBtn, [](lv_event_t *e) {
        ColorPickerData *data = (ColorPickerData *)lv_event_get_user_data(e);
        s_activeColorPicker = nullptr;
        lv_obj_delete(data->overlay);
        delete data;
    }, LV_EVENT_CLICKED, data);

    lv_obj_add_event_cb(applyBtn, [](lv_event_t *e) {
        ColorPickerData *data = (ColorPickerData *)lv_event_get_user_data(e);
        s_activeColorPicker = nullptr;
        const uint32_t hex = lv_color_to_u32(pickedColor(data)) & 0xFFFFFFU;
        const uint8_t r = (uint8_t)(hex >> 16);
        const uint8_t g = (uint8_t)(hex >> 8);
        const uint8_t b = (uint8_t)hex;
        setthemeColorLight(hex);
        setthemeColorDark(((uint32_t)(r / 2) << 16) | ((uint32_t)(g / 2) << 8) | (b / 2));
        setthemeColorMedium(((uint32_t)(r * 3 / 4) << 16) | ((uint32_t)(g * 3 / 4) << 8) | (b * 3 / 4));
        if (scrSettings.ui_themePreset)
            scrSettings.ui_themePreset->setSelectedOption(-1, false);
        lv_obj_delete(data->overlay);
        delete data;
        runNextFrame([]() { reinitializeScreens(); });
    }, LV_EVENT_CLICKED, data);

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
    data->edited = true;
    updateColorPreview(data);
    return true;
#else
    return false;
#endif
}
