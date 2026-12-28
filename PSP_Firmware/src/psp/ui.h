/* ui.h - GU 2D screens for the OAS-Man PSP client (text uses PSPSDK's built-in 8x8 msx font). */
#ifndef OAS_UI_H
#define OAS_UI_H

#include <stdbool.h>
#include <stdint.h>
#include "../core/oas_client.h"
#include "wifi_onboard.h"

typedef struct {
    const oas_client_t *client;
    bool signal_lost;
    int selected_preset; /* 0..OAS_PROFILE_COUNT-1 */
    oas_target_t target;
    int valve_dir;       /* +1 raising, -1 lowering, 0 idle */
    const char *toast;   /* short message overlay, NULL for none */
} oas_dash_view_t;

void oas_ui_init(void);

/* Each call draws and presents one full frame */
void oas_ui_draw_message(const char *title, const char *line1, const char *line2, const char *hint);
void oas_ui_draw_profile_list(const oas_onboard_state_t *onboard);
void oas_ui_draw_dashboard(const oas_dash_view_t *view);

/* Numeric on-screen keyboard: start it, then call oas_ui_osk_frame every frame */
bool oas_ui_osk_start(const char *description, uint32_t initial_value, int max_digits);
/* 0 = still open, 1 = confirmed (value in *out), -1 = cancelled or empty */
int oas_ui_osk_frame(uint32_t *out);

#endif
