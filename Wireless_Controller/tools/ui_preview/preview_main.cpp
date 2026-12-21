// Host UI preview: runs the real controller UI (src/ui + utils/util.cpp) against the simulated
// manifold, renders with LVGL into an offscreen framebuffer, drives it with scripted touches and
// writes one screenshot per step.
//
//   pio run -e ui_preview_ws2p8
//   .pio/build/ui_preview_ws2p8/program.exe [out_dir] [--dump]     then: py tools/ui_preview/to_png.py <out_dir>
#include <Arduino.h>
#include <lvgl.h>

#include <filesystem>
#include <string>
#include <vector>

#include "custom_car_storage.h"
#include "device_lib_exports.h"
#include "sim_manifold.h"
#include "ui/ui.h"
#include "utils/touch_lib.h"
#include "utils/util.h"
#include "waveshare/board_driver_util.h"

static uint32_t g_now = 0;
uint32_t millis() { return g_now; }

// Big enough for either orientation; flush/shot use the display's current resolution.
static uint16_t fb[LCD_WIDTH * LCD_HEIGHT];
static lv_point_t touchPoint = {0, 0};
static bool touchDown = false;
static std::string outDir = "preview";
static bool dumpMode = false;
static int shotIndex = 0;
static int failures = 0;

static int32_t dispW() { return lv_display_get_horizontal_resolution(lv_display_get_default()); }
static int32_t dispH() { return lv_display_get_vertical_resolution(lv_display_get_default()); }

static void flush(lv_display_t *disp, const lv_area_t *a, uint8_t *px)
{
    const uint16_t *src = (const uint16_t *)px;
    const int32_t w = dispW();
    for (int32_t y = a->y1; y <= a->y2; y++)
        for (int32_t x = a->x1; x <= a->x2; x++)
            fb[y * w + x] = *src++;
    lv_display_flush_ready(disp);
}

/** The panel reports touches in its native portrait frame; touch_lib.cpp's hook rotates them. */
static void readTouch(lv_indev_t *, lv_indev_data_t *data)
{
    // Like the ws2p8 Lvgl_Touchpad_Read: the point is only written while pressed, so on release
    // LVGL keeps the last (already rotated) point.
    data->state = touchDown ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
    if (!touchDown)
        return;
    const int32_t x = touchPoint.x, y = touchPoint.y;
    switch (getscreenRotation())
    {
    case 1: data->point = {(LCD_WIDTH - 1) - y, x}; break;
    case 2: data->point = {(LCD_WIDTH - 1) - x, (LCD_HEIGHT - 1) - y}; break;
    case 3: data->point = {y, (LCD_HEIGHT - 1) - x}; break;
    default: data->point = touchPoint; break;
    }
}

/** ws2p8 LVGL_Driver.cpp's Lvgl_Init, minus the hardware: called by the real board_drivers_init(). */
touch_and_screen Lvgl_Init()
{
    lv_init();
    lv_display_t *disp = lv_display_create(LCD_WIDTH, LCD_HEIGHT);
    static uint8_t buf[LCD_WIDTH * LCD_HEIGHT * 2];
    lv_display_set_buffers(disp, buf, nullptr, sizeof(buf), LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(disp, flush);
    lv_indev_t *indev = lv_indev_create();
    lv_indev_set_type(indev, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(indev, readTouch);
    return {indev, disp};
}

/** Advance virtual time: main.cpp's loop() every 5 ms, the BLE task step every 10 ms. */
static void run(uint32_t ms)
{
    for (uint32_t t = 0; t < ms; t += 5)
    {
        g_now += 5;
        lv_tick_inc(5);
        if (g_now % 10 == 0)
            simStep(g_now);
        screenLoop();
        dialogLoop();
        safetyModeMsgBoxCheck();
        lv_timer_handler();
    }
}

static void shot(const char *name)
{
    lv_refr_now(nullptr);
    const int32_t w = dispW(), h = dispH();
    char path[512];
    snprintf(path, sizeof(path), "%s/%02d_%s.ppm", outDir.c_str(), ++shotIndex, name);
    FILE *f = fopen(path, "wb");
    if (!f)
    {
        printf("!! cannot write %s\n", path);
        failures++;
        return;
    }
    fprintf(f, "P6\n%d %d\n255\n", (int)w, (int)h);
    for (int32_t i = 0; i < w * h; i++)
    {
        uint16_t c = fb[i];
        uint8_t rgb[3] = {(uint8_t)(((c >> 11) & 0x1F) * 255 / 31), (uint8_t)(((c >> 5) & 0x3F) * 255 / 63),
                          (uint8_t)((c & 0x1F) * 255 / 31)};
        fwrite(rgb, 1, 3, f);
    }
    fclose(f);
    printf("shot %s\n", path);
}

// ---------------------------------------------------------------- widget lookup

static const char *objText(lv_obj_t *o)
{
    if (lv_obj_check_type(o, &lv_label_class))
        return lv_label_get_text(o);
    if (lv_obj_check_type(o, &lv_checkbox_class))
        return lv_checkbox_get_text(o);
    if (lv_obj_check_type(o, &lv_textarea_class))
        return lv_textarea_get_text(o);
    return nullptr;
}

static bool visibleChain(lv_obj_t *o)
{
    for (; o; o = lv_obj_get_parent(o))
        if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN))
            return false;
    return true;
}

/** True if any part of `o` is inside its screen, so objects on off-screen tabs are skipped. */
static bool onScreen(lv_obj_t *o)
{
    lv_area_t a;
    lv_obj_get_coords(o, &a);
    return a.x2 >= 0 && a.x1 < dispW();
}

static void collect(lv_obj_t *o, const char *text, std::vector<lv_obj_t *> &out)
{
    if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN))
        return;
    const char *t = objText(o);
    if (t && strstr(t, text))
        out.push_back(o);
    for (uint32_t i = 0; i < lv_obj_get_child_count(o); i++)
        collect(lv_obj_get_child(o, i), text, out);
}

/** Text with leading LVGL symbol glyphs and spaces stripped, for exact matching. */
static std::string plain(const char *t)
{
    std::string s(t);
    size_t i = 0;
    while (i < s.size() && ((unsigned char)s[i] >= 0x80 || s[i] == ' '))
        i++;
    return s.substr(i);
}

static std::vector<lv_obj_t *> visibleMatches(const char *text, bool exactOnly)
{
    std::vector<lv_obj_t *> all, exact, vis;
    collect(lv_layer_top(), text, all);
    collect(lv_screen_active(), text, all);
    for (auto *o : all)
        if (visibleChain(o) && onScreen(o))
        {
            if (plain(objText(o)) == text || std::string(objText(o)) == text)
                exact.push_back(o);
            vis.push_back(o);
        }
    return exact.empty() && !exactOnly ? vis : exact;
}

/** nth visible object whose text contains `text` (exact matches first), top layer first. */
static lv_obj_t *find(const char *text, int nth = 0)
{
    auto m = visibleMatches(text, false);
    if (nth < (int)m.size())
        return m[nth];
    printf("!! widget not found: '%s' #%d\n", text, nth);
    failures++;
    return nullptr;
}

static void dumpTexts(lv_obj_t *o, int depth = 0)
{
    if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN))
        return;
    const char *t = objText(o);
    if (t && *t && onScreen(o))
    {
        lv_area_t a;
        lv_obj_get_coords(o, &a);
        printf("  %*s'%s' (%d,%d)\n", depth, "", t, (int)a.x1, (int)a.y1);
    }
    for (uint32_t i = 0; i < lv_obj_get_child_count(o); i++)
        dumpTexts(lv_obj_get_child(o, i), depth + 1);
}

static void dump(const char *label)
{
    if (!dumpMode)
        return;
    printf("---- texts at %s\n", label);
    dumpTexts(lv_layer_top());
    dumpTexts(lv_screen_active());
}

static lv_point_t centerOf(lv_obj_t *o)
{
    while (o && !lv_obj_has_flag(o, LV_OBJ_FLAG_CLICKABLE))
        o = lv_obj_get_parent(o);
    lv_area_t a;
    lv_obj_get_coords(o, &a);
    return {(a.x1 + a.x2) / 2, (a.y1 + a.y2) / 2};
}

static void pressAt(lv_point_t p, uint32_t holdMs)
{
    touchPoint = p;
    touchDown = true;
    run(holdMs);
    touchDown = false;
    run(150);
}

static bool tap(const char *text, int nth = 0)
{
    lv_obj_t *o = find(text, nth);
    if (!o)
        return false;
    lv_obj_scroll_to_view_recursive(o, LV_ANIM_OFF);
    run(20);
    pressAt(centerOf(o), 80);
    return true;
}

static void tapXY(int x, int y) { pressAt({x, y}, 80); }

/** Press and hold, taking a screenshot in the middle. */
static void holdAndShoot(lv_point_t p, uint32_t ms, const char *name)
{
    touchPoint = p;
    touchDown = true;
    run(ms);
    shot(name);
    touchDown = false;
    run(200);
}

static void drag(lv_point_t from, lv_point_t to, uint32_t ms)
{
    touchPoint = from;
    touchDown = true;
    run(30);
    const int steps = (int)(ms / 10);
    for (int i = 1; i <= steps; i++)
    {
        touchPoint = {from.x + (to.x - from.x) * i / steps, from.y + (to.y - from.y) * i / steps};
        run(10);
    }
    touchDown = false;
    run(300);
}

static bool waitFor(const char *text, uint32_t timeoutMs)
{
    for (uint32_t t = 0; t < timeoutMs; t += 100)
    {
        if (!visibleMatches(text, false).empty())
            return true;
        run(100);
    }
    printf("!! timed out waiting for '%s'\n", text);
    failures++;
    return false;
}

// ---------------------------------------------------------------- scenario

static lv_obj_t *findDropdownIn(lv_obj_t *o, const char *option)
{
    if (lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN))
        return nullptr;
    if (lv_obj_check_type(o, &lv_dropdown_class) && strstr(lv_dropdown_get_options(o), option) && onScreen(o))
        return o;
    for (uint32_t i = 0; i < lv_obj_get_child_count(o); i++)
        if (lv_obj_t *r = findDropdownIn(lv_obj_get_child(o, i), option))
            return r;
    return nullptr;
}

/** Visible dropdown that offers `option`. */
static lv_obj_t *findDropdown(const char *option)
{
    lv_obj_t *dd = findDropdownIn(lv_screen_active(), option);
    if (!dd)
    {
        printf("!! dropdown not found: '%s'\n", option);
        failures++;
    }
    return dd;
}

/** Tap open the dropdown offering `opener` (default: `option`), optionally screenshot the list,
 *  then tap the row for `option` (which may only appear once the list is open, e.g. a WiFi scan). */
// Compares pointers only; lv_obj_is_valid() dereferences the object, which is a use-after-free once it's deleted.
static bool objInTree(lv_obj_t *root, const lv_obj_t *target)
{
    if (root == target)
        return true;
    for (uint32_t i = 0; i < lv_obj_get_child_count(root); i++)
        if (objInTree(lv_obj_get_child(root, i), target))
            return true;
    return false;
}

static void pickDropdown(const char *option, const char *shotName = nullptr, const char *opener = nullptr)
{
    lv_obj_t *dd = findDropdown(opener ? opener : option);
    if (!dd)
        return;
    lv_obj_scroll_to_view_recursive(dd, LV_ANIM_OFF);
    run(20);
    pressAt(centerOf(dd), 80);
    run(300);
    if (shotName)
        shot(shotName);
    const int32_t idx = lv_dropdown_get_option_index(dd, option);
    lv_obj_t *list = lv_dropdown_get_list(dd);
    if (idx < 0 || !list)
    {
        printf("!! dropdown option/list missing: '%s'\n", option);
        failures++;
        return;
    }
    // Rows are one text line each; scroll row `idx` to the top of the list and tap its middle.
    lv_obj_t *label = lv_obj_get_child(list, 0);
    const lv_font_t *font = lv_obj_get_style_text_font(list, LV_PART_MAIN);
    const int32_t rowH = lv_font_get_line_height(font) + lv_obj_get_style_text_line_space(list, LV_PART_MAIN);
    lv_obj_scroll_to_y(list, idx * rowH, LV_ANIM_OFF);
    run(50);
    lv_area_t la, a;
    lv_obj_get_coords(list, &la);
    lv_obj_get_coords(label, &a);
    const lv_point_t p = {(la.x1 + la.x2) / 2, a.y1 + idx * rowH + rowH / 2};
    if (p.y < la.y1 || p.y > la.y2 || p.y >= dispH())
    {
        printf("!! dropdown row '%s' at y=%d is outside its list (%d..%d, screen %d)\n", option, (int)p.y, (int)la.y1,
               (int)la.y2, (int)dispH());
        failures++;
        lv_dropdown_close(dd);
        run(100);
        return;
    }
    pressAt(p, 80);
    run(300);
    if (!objInTree(lv_screen_active(), dd))
        return; // the pick rebuilt the UI (e.g. rotation), so the dropdown is gone
    char sel[64];
    lv_dropdown_get_selected_str(dd, sel, sizeof(sel));
    if (strcmp(sel, option) != 0)
    {
        printf("!! dropdown picked '%s', wanted '%s'\n", sel, option);
        failures++;
    }
}

/** Centre of the right-hand value widget of the Option row titled `title`. */
static lv_point_t optionValue(const char *title)
{
    lv_obj_t *t = find(title);
    if (!t)
        return {0, 0};
    lv_obj_scroll_to_view_recursive(t, LV_ANIM_OFF);
    run(50);
    lv_obj_t *row = lv_obj_get_parent(t);
    lv_obj_t *last = lv_obj_get_child(row, (int32_t)lv_obj_get_child_count(row) - 1);
    return centerOf(last);
}

static void expectRotation(int r)
{
    if (getscreenRotation() != r)
    {
        printf("!! rotation is %d, expected %d\n", (int)getscreenRotation(), r);
        failures++;
    }
}

static void settingsSection(const char *name, const char *shotName)
{
    pickDropdown(name);
    run(300);
    shot(shotName);
    dump(shotName);
}

static void scenario()
{
    // Boot -> connect
    run(600);
    shot("boot_searching");
    run(3000);
    shot("home");
    dump("home");

    // Home: hold the left top pill's up arrow, then the right bottom pill's down arrow
    holdAndShoot({46, 102}, 1500, "home_hold_up");
    run(500);
    holdAndShoot({193, 240}, 1200, "home_hold_down");
    run(800);

    // Statusbar pull-down
    drag({120, 4}, {120, 260}, 300);
    run(500);
    shot("statusbar_pulldown");
    drag({120, 280}, {120, 0}, 300);
    run(500);

    // A corner has no maintain target: yellow warning right of the motion text (kept through the recall to check it chains before "Adjusting")
    simSetStatusBit(BASELINE_MISSING, true);
    run(500);
    shot("statusbar_baseline_missing");

    // Presets: recall 4, then save the result into 2
    tap("Presets");
    run(500);
    shot("presets");
    dump("presets");
    tap("4");
    run(200);
    tap("Load");
    run(300);
    shot("presets_recall");
    simSetStatusBit(BASELINE_MISSING, false);
    run(5000);
    shot("presets_after_recall");
    tap("2");
    run(200);
    tap("Save");
    run(400);
    shot("presets_save_confirm");
    dump("presets_save");
    if (!visibleMatches("Confirm", false).empty())
        tap("Confirm");
    else if (!visibleMatches("Yes", false).empty())
        tap("Yes");
    run(1500);
    shot("presets_saved");

    // Settings: every section
    tap("Settings");
    run(500);
    shot("settings_status");
    dump("settings_status");
    pickDropdown("Game Controller", "settings_section_list");
    run(300);
    shot("settings_game_controller");
    settingsSection("Basic settings", "settings_basic");
    pressAt(optionValue("WiFi Access Point"), 80); // config flag round-trips through the sim manifold
    run(400);
    shot("settings_basic_wifi_ap_on");
    if ((*util_configValues._configFlagsBits() & (1 << CONFIG_WIFI_AP_ENABLED)) == 0)
    {
        printf("!! WiFi AP flag not set after toggling\n");
        failures++;
    }
    pressAt(optionValue("WiFi Access Point"), 80);
    run(400);
    settingsSection("Levelling Mode", "settings_levelling");
    settingsSection("Auxillary Output", "settings_aux");
    settingsSection("Units", "settings_units");
    settingsSection("Screen Settings", "settings_screen");
    settingsSection("Config", "settings_config");
    settingsSection("Wifi / Update", "settings_wifi");

    // WiFi SSID dropdown (fake scan results)
    pickDropdown("HomeNetwork", "settings_wifi_ssid_list", "Select network");
    run(300);
    shot("settings_wifi_ssid_picked");
    run(5500); // the "Set value" banner covers the section dropdown until it times out

    // Keyboard on a number field
    settingsSection("Config", "settings_config_again");
    pressAt(optionValue("Compressor On PSI"), 80);
    run(400);
    shot("keyboard");
    dump("keyboard");
    tap("Compressor On PSI"); // tapping off the field defocuses it, which closes the keyboard
    run(300);
    shot("keyboard_closed");

    // Message box
    settingsSection("Status", "settings_status_again");
    tap("Reboot");
    run(400);
    shot("msgbox_reboot");
    tap("Cancel");
    run(400);

    // Colour picker
    pickDropdown("Screen Settings");
    run(300);
    tap("Custom Color Picker");
    run(600);
    shot("colorpicker");
    dump("colorpicker");
    tapXY(getScreenWidth() / 2 + (getScreenWidth() - scaledX(18) - scaledX(17)) / 2, getScreenHeight() / 2); // ring, 3 o'clock
    run(200);
    shot("colorpicker_hue");
    tap("Cancel");
    run(300);

    // Landscape: the real rotation path (dropdown -> setscreenRotation -> reinitializeScreens)
    pickDropdown("Landscape", "settings_orientation_list");
    run(1500);
    expectRotation(1);
    shot("landscape_settings");
    tap("Home");
    run(800);
    shot("landscape_home");
    tap("Presets");
    run(800);
    shot("landscape_presets");
    tap("Settings");
    run(500);
    pickDropdown("Portrait", "landscape_orientation_list");
    run(1500);
    expectRotation(0);

    // Manifold turns safety mode on: the UI's one-shot warning message box
    tap("Home");
    run(500);
    simSetSafetyMode();
    run(1500);
    shot("safety_mode_msgbox");
    tap("Disable Anyway");
    run(1500);
    shot("home_final");
}

int main(int argc, char **argv)
{
    for (int i = 1; i < argc; i++)
    {
        if (strcmp(argv[i], "--dump") == 0)
            dumpMode = true;
        else
            outDir = argv[i];
    }
    setvbuf(stdout, nullptr, _IONBF, 0);
    std::filesystem::create_directories(outDir);

    // main.cpp setup(), in the same order, minus the hardware-only steps
    setupRestSemaphore();
    beginSaveData();
    board_drivers_init(); // real one; Lvgl_Init above creates the offscreen display
    loadCustomImagesFromSpiffs();
    ui_init();
    setup_touchscreen_hook();
    set_brightness(getBrightnessFloat());
    simSetup();

    scenario();

    printf(failures ? "done with %d failure(s)\n" : "done\n", failures);
    return failures ? 1 : 0;
}
