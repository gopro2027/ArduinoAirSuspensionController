// The BOOT button's runtime behaviour, shared by the firmware and the host UI preview.
//
// This lives outside main.cpp because main.cpp is the one translation unit the preview replaces
// with an entry point of its own. Keeping the logic here lets the preview drive the real thing --
// tap to cycle presets, hold to air up -- rather than reimplementing it and drifting away from it.
#pragma once

// GPIO0 on every board that can read it at runtime. See USE_BOOT_BUTTON_FUNCTIONALITY in
// utils/util.h for the boards that cannot.
extern const int BootButtonPin;

/** pinMode() for the button. Call once, from setup(). */
void bootButtonInit();

/** Poll the button. Call every loop iteration; it is edge- and elapsed-time driven internally. */
void bootButtonFunctionality();
