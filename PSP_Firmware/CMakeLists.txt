cmake_minimum_required(VERSION 3.11)
project(OASMan C)

# OAS-Man PSP client. Build from the repo root with Docker:
#   docker run --rm -v "${PWD}:/src" -w /src/PSP_Firmware pspdev/pspdev sh -c "psp-cmake -B build && cmake --build build"
# Output: build/EBOOT.PBP -> copy to PSP/GAME/OASMan/EBOOT.PBP on the memory stick.

set(CMAKE_C_STANDARD 99)

add_executable(${PROJECT_NAME}
    src/core/oas_protocol.c
    src/core/oas_client.c
    src/psp/main.c
    src/psp/callbacks.c
    src/psp/wifi_onboard.c
    src/psp/net_tcp.c
    src/psp/ui.c
)

target_include_directories(${PROJECT_NAME} PRIVATE src)
target_compile_options(${PROJECT_NAME} PRIVATE -Wall -Wextra -Wno-unused-parameter)

# psp-gcc already appends psputility, psprtc, pspnet_inet and pspuser after libc; listing them here too splits their stubs.
target_link_libraries(${PROJECT_NAME} PRIVATE
    pspdebug
    pspdisplay
    pspge
    pspgu
    pspctrl
    pspnet
    pspnet_apctl
    pspwlan
)

create_pbp_file(
    TARGET ${PROJECT_NAME}
    BUILD_PRX
    ICON_PATH NULL
    BACKGROUND_PATH NULL
    PREVIEW_PATH NULL
    TITLE "OAS-Man"
    VERSION 01.00
)
