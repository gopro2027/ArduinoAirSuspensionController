/*
 * wifi_onboard.h - first-run setup: pick the saved PSP network profile for the manifold and store the passkey.
 * Derived from PSP-Flock (https://github.com/gregsqueeb/PSP-Flock), MIT License, Copyright (c) 2026 Flock Manufacturing.
 */

#ifndef OAS_WIFI_ONBOARD_H
#define OAS_WIFI_ONBOARD_H

#include <stdbool.h>
#include <stdint.h>

#define OAS_MAX_PROFILES 10
#define OAS_SSID_LEN 33
#define OAS_DEFAULT_PASSKEY 202777 /* BLE_PASSKEY default in user_defines.h */

typedef enum {
    ONBOARD_SETUP_SCREEN, /* instructions */
    ONBOARD_PROFILE_LIST, /* picking a saved network */
    ONBOARD_PASSKEY,      /* waiting for the OSK passkey entry */
    ONBOARD_DONE          /* profile + passkey saved */
} oas_onboard_phase_t;

typedef struct {
    int index;              /* PSP connection index (1-based) */
    char ssid[OAS_SSID_LEN];
} oas_profile_t;

typedef struct {
    oas_onboard_phase_t phase;
    int saved_index;        /* -1 if none */
    uint32_t passkey;
    int profile_count;
    oas_profile_t profiles[OAS_MAX_PROFILES];
    int selected;
} oas_onboard_state_t;

/* Loads config.bin; phase is ONBOARD_DONE when it holds a profile and passkey */
void oas_onboard_init(oas_onboard_state_t *state);
void oas_onboard_scan_profiles(oas_onboard_state_t *state);
void oas_onboard_move_cursor(oas_onboard_state_t *state, int delta);
/* Picks the highlighted profile and moves to ONBOARD_PASSKEY */
void oas_onboard_pick_profile(oas_onboard_state_t *state);
/* Saves the passkey (and the picked profile) and moves to ONBOARD_DONE */
void oas_onboard_set_passkey(oas_onboard_state_t *state, uint32_t passkey);
/* Deletes config.bin and returns to the setup screen */
void oas_onboard_reset(oas_onboard_state_t *state);

#endif
