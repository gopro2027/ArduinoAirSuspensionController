// ESP-IDF system calls, for the host UI preview.
#pragma once

#include <stdio.h>

// Only reached from the commented-out alternative in PWR_Key.cpp's Shutdown(). The preview
// overrides Shutdown() anyway, so this is here to keep the header honest rather than to work.
static inline void esp_restart(void) { printf("[HOST] esp_restart() (ignored)\n"); }
