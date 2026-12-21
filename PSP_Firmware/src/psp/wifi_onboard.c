/*
 * wifi_onboard.c - profile enumeration, selection and config.bin persistence.
 * Derived from PSP-Flock (https://github.com/gregsqueeb/PSP-Flock), MIT License, Copyright (c) 2026 Flock Manufacturing.
 */

#include "wifi_onboard.h"
#include <string.h>
#include <stdio.h>
#include <psputility.h>

#define CONFIG_PATH "config.bin"
#define CONFIG_MAGIC 0x4F415301 /* "OAS" v1 */

typedef struct {
    unsigned int magic;
    int profile_index;
    uint32_t passkey;
} config_file_t;

static bool load_config(config_file_t *cfg) {
    FILE *f = fopen(CONFIG_PATH, "rb");
    if (!f) return false;
    size_t n = fread(cfg, sizeof(*cfg), 1, f);
    fclose(f);
    return n == 1 && cfg->magic == CONFIG_MAGIC;
}

static bool save_config(int index, uint32_t passkey) {
    FILE *f = fopen(CONFIG_PATH, "wb");
    if (!f) return false;
    config_file_t cfg = {CONFIG_MAGIC, index, passkey};
    size_t n = fwrite(&cfg, sizeof(cfg), 1, f);
    fclose(f);
    return n == 1;
}

void oas_onboard_init(oas_onboard_state_t *state) {
    memset(state, 0, sizeof(*state));
    state->saved_index = -1;
    state->passkey = OAS_DEFAULT_PASSKEY;

    config_file_t cfg;
    if (load_config(&cfg)) {
        state->saved_index = cfg.profile_index;
        state->passkey = cfg.passkey;
        state->phase = ONBOARD_DONE;
    } else {
        state->phase = ONBOARD_SETUP_SCREEN;
    }
}

void oas_onboard_scan_profiles(oas_onboard_state_t *state) {
    state->profile_count = 0;
    for (int i = 1; i <= OAS_MAX_PROFILES; i++) {
        if (sceUtilityCheckNetParam(i) != 0)
            continue;
        netData data;
        memset(&data, 0, sizeof(data));
        if (sceUtilityGetNetParam(i, PSP_NETPARAM_SSID, &data) != 0)
            continue;
        oas_profile_t *p = &state->profiles[state->profile_count];
        p->index = i;
        strncpy(p->ssid, data.asString, OAS_SSID_LEN - 1);
        p->ssid[OAS_SSID_LEN - 1] = '\0';
        state->profile_count++;
    }
    state->selected = 0;
    state->phase = ONBOARD_PROFILE_LIST;
}

void oas_onboard_move_cursor(oas_onboard_state_t *state, int delta) {
    if (state->profile_count == 0) return;
    state->selected = (state->selected + delta + state->profile_count) % state->profile_count;
}

void oas_onboard_pick_profile(oas_onboard_state_t *state) {
    if (state->selected < 0 || state->selected >= state->profile_count) return;
    state->saved_index = state->profiles[state->selected].index;
    state->phase = ONBOARD_PASSKEY;
}

void oas_onboard_set_passkey(oas_onboard_state_t *state, uint32_t passkey) {
    state->passkey = passkey;
    save_config(state->saved_index, passkey);
    state->phase = ONBOARD_DONE;
}

void oas_onboard_reset(oas_onboard_state_t *state) {
    remove(CONFIG_PATH);
    state->saved_index = -1;
    state->phase = ONBOARD_SETUP_SCREEN;
}
