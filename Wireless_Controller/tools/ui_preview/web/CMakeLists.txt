# WebAssembly build of the controller UI. Mirrors [env:ui_preview_ws2p8] in platformio.ini -- same
# sources, same include order, same defines -- so the browser and the scripted preview compile the
# same firmware code. Keep the two in step.
#
# Driven by build.sh; LVGL_DIR must point at an LVGL checkout.
cmake_minimum_required(VERSION 3.16)
project(oasman_ui C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(NOT EMSCRIPTEN)
  message(FATAL_ERROR "Configure with emcmake: see build.sh")
endif()
if(NOT LVGL_DIR)
  message(FATAL_ERROR "LVGL_DIR is not set: see build.sh")
endif()

get_filename_component(WC "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE) # Wireless_Controller
get_filename_component(SHARED "${WC}/../ESP32_SHARED_LIBS/src" ABSOLUTE)
set(UIP "${WC}/tools/ui_preview")

# These two have to be set before LVGL is added, because LVGL's own translation units read them:
#
#   UI_PREVIEW   lv_conf.h keys LV_USE_LOG and the FPS overlay off it. Without it on the LVGL
#                build, lv_log.c compiles to nothing while our sources still call LV_LOG_* ->
#                "undefined symbol: lv_log_add" at link time.
#   LV_MEM_SIZE  consumed inside LVGL's own allocator. As a property of our target only it has no
#                effect whatsoever, and LVGL quietly keeps its 144 kB default.
add_compile_definitions(UI_PREVIEW LV_MEM_SIZE=\(512U*1024U\))

# LVGL, configured by the firmware's own lv_conf.h -- the exact config the device runs.
set(LV_BUILD_CONF_PATH "${WC}/include/lv_conf.h" CACHE PATH "" FORCE)
# Nothing here references LVGL's demos or examples, and they are a large share of the build.
set(CONFIG_LV_BUILD_DEMOS OFF CACHE BOOL "" FORCE)
set(CONFIG_LV_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
add_subdirectory("${LVGL_DIR}" lvgl_build)

# Mirrors build_src_filter. src/ui_circle is deliberately absent: SCREEN_MODE_CIRCLE is undefined,
# so this is the rectangular-panel UI, as on a ws2p8.
file(GLOB_RECURSE UI_SOURCES "${WC}/src/ui/*.cpp" "${WC}/src/ui/*.c")
file(GLOB_RECURSE IMAGE_SOURCES "${WC}/device_libs/ws2p8/images/*.c")
file(GLOB PREVIEW_SOURCES "${UIP}/*.cpp")
list(REMOVE_ITEM PREVIEW_SOURCES "${UIP}/preview_main.cpp") # the scripted harness's own entry point

add_executable(oasman-ui
  ${UI_SOURCES}
  ${IMAGE_SOURCES}
  ${PREVIEW_SOURCES}
  "${CMAKE_CURRENT_LIST_DIR}/web_main.cpp"
  "${WC}/src/utils/util.cpp"
  "${WC}/src/utils/touch_lib.cpp"
  "${WC}/src/waveshare/board_driver_util.cpp"
  "${WC}/src/custom_car_storage.cpp"
  "${WC}/src/boot_button.cpp"
  "${WC}/src/waveshare/PWR_Key.cpp"
)

# Shim first, so its Arduino.h/WiFi.h/Preferences.h win over any real header of the same name.
target_include_directories(oasman-ui BEFORE PRIVATE
  "${UIP}/shim"
  "${UIP}"           # preview_platform.h -- web_main.cpp sits a directory below it
  "${WC}/include"
  "${WC}/src"
  "${SHARED}"
)

# The rest only affect firmware sources, so they stay on this target.
target_compile_definitions(oasman-ui PRIVATE
  PROJECT_IS_CONTROLLER
  NAVBAR_HEIGHT=56
  BOARD_NAME="ui_preview_web"
  FIRMWARE_RELEASE_NAME="controller_ws2p8"
)

# -fpermissive from the native env is not needed and not supported here: it exists because UI
# callbacks stuff ints into void* user data, which only loses precision on a 64-bit host. wasm32
# pointers are 4 bytes, so those casts are exact.
target_compile_options(oasman-ui PRIVATE -O3 -Wno-deprecated-declarations)

target_link_libraries(oasman-ui PRIVATE lvgl)

# A separate .wasm rather than SINGLE_FILE: it streams while compiling, caches on its own, and
# skips the ~33% base64 penalty of embedding.
set(CMAKE_EXECUTABLE_SUFFIX ".mjs")
set_target_properties(oasman-ui PROPERTIES SUFFIX ".mjs")
target_link_options(oasman-ui PRIVATE
  -O3
  -sMODULARIZE=1
  -sEXPORT_ES6=1
  -sEXPORT_NAME=createOasmanUI
  -sENVIRONMENT=web
  -sALLOW_MEMORY_GROWTH=1
  -sINITIAL_MEMORY=33554432
  -sEXPORTED_FUNCTIONS=_main,_oas_tick,_oas_pointer,_oas_button,_oas_width,_oas_height,_oas_framebuffer
  -sEXPORTED_RUNTIME_METHODS=HEAPU8
  -sFILESYSTEM=0
)
