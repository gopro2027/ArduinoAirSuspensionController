/* main.c - OAS-Man PSP client: onboarding -> Wi-Fi -> TCP -> auth -> dashboard. App structure follows PSP-Flock (MIT). */
#include <pspkernel.h>
#include <pspctrl.h>
#include <psprtc.h>
#include <string.h>
#include <stdio.h>

#include "callbacks.h"
#include "net_tcp.h"
#include "ui.h"
#include "wifi_onboard.h"
#include "../core/oas_client.h"
#include "../core/oas_protocol.h"

PSP_MODULE_INFO("OASMan", 0, 1, 0);
PSP_MAIN_THREAD_ATTR(PSP_THREAD_ATTR_USER);
PSP_HEAP_SIZE_KB(4096);

#define PING_INTERVAL_MS 1000      /* manifold drops a silent client after 3 s */
#define HELD_PING_INTERVAL_MS 250  /* ...or after 1 s while it holds a valve */
#define AP_CONNECT_TIMEOUT_MS 20000
#define TCP_CONNECT_TIMEOUT_MS 3000
#define TCP_RETRY_DELAY_MS 1000
#define AUTH_TIMEOUT_MS 4000
#define SIGNAL_LOST_RECONNECT_MS 5000
#define TOAST_MS 1500
#define DEFAULT_PRESET 2           /* RIDE_HEIGHT_PRESET_NUMBER in user_defines.h */

typedef enum {
    APP_SETUP,
    APP_PROFILES,
    APP_PASSKEY,
    APP_AP_CONNECTING,
    APP_NET_ERROR,
    APP_TCP_CONNECTING,
    APP_AUTHING,
    APP_AUTH_FAILED,
    APP_DASHBOARD
} app_phase_t;

static oas_client_t g_client;
static oas_onboard_state_t g_onboard;
static app_phase_t g_phase;
static int64_t g_phase_start;
static bool g_net_ready = false;
static bool g_tcp_pending = false;
static int64_t g_tcp_retry_at = 0;
static int64_t g_last_ping = 0;
static app_phase_t g_passkey_return = APP_PROFILES;

static int64_t now_ms(void) {
    u64 tick;
    sceRtcGetCurrentTick(&tick);
    return (int64_t)(tick / (sceRtcGetTickResolution() / 1000));
}

static void set_phase(app_phase_t phase, int64_t t) {
    g_phase = phase;
    g_phase_start = t;
}

/* Runs on the callback thread at Home > Exit: closing the socket makes the manifold drop us and release any held valve at once */
static void on_exit(void) {
    oas_tcp_close();
}

static void send_frame(const uint8_t frame[OAS_FRAME_SIZE]) {
    if (!oas_tcp_send(frame)) oas_tcp_close(); /* the next recv sees the closed link and reconnects */
}

static void send_valves(uint32_t bits) {
    uint8_t f[OAS_FRAME_SIZE];
    oas_build_valve(f, bits);
    send_frame(f);
    g_client.sent_valve_bits = bits;
}

static void close_link(void) {
    if (oas_tcp_is_open() && g_client.sent_valve_bits != 0) send_valves(0);
    oas_tcp_close();
    g_tcp_pending = false;
    g_client.link = OAS_LINK_DOWN;
    g_client.sent_valve_bits = 0;
}

static void start_ap(int64_t t) {
    if (!g_net_ready) g_net_ready = oas_net_init() == 0;
    if (!g_net_ready) {
        set_phase(APP_NET_ERROR, t);
        return;
    }
    oas_net_connect_ap(g_onboard.saved_index);
    set_phase(APP_AP_CONNECTING, t);
}

static void start_tcp(int64_t t) {
    g_tcp_pending = false;
    g_tcp_retry_at = t;
    set_phase(APP_TCP_CONNECTING, t);
}

static void go_to_setup(int64_t t) {
    close_link();
    if (g_net_ready) oas_net_disconnect_ap();
    oas_onboard_reset(&g_onboard);
    set_phase(APP_SETUP, t);
}

static void start_passkey_entry(app_phase_t return_to) {
    g_passkey_return = return_to;
    oas_ui_osk_start("Manifold passkey (6 digits)", g_onboard.passkey, 6);
    g_phase = APP_PASSKEY;
}

/* Drain received frames into the client; -1 when the link broke */
static int pump_rx(int64_t t) {
    uint8_t f[OAS_FRAME_SIZE];
    for (int i = 0; i < 32; i++) {
        int r = oas_tcp_recv(f);
        if (r < 0) return -1;
        if (r == 0) return 0;
        oas_client_handle_frame(&g_client, f, t);
    }
    return 0;
}

static void request_presets(void) {
    uint8_t f[OAS_FRAME_SIZE];
    for (int i = 0; i < OAS_PROFILE_COUNT; i++) {
        oas_build_preset_request(f, i);
        send_frame(f);
    }
}

int main(void) {
    oas_setup_callbacks(on_exit);
    sceCtrlSetSamplingCycle(0);
    sceCtrlSetSamplingMode(PSP_CTRL_MODE_DIGITAL);
    oas_ui_init();

    int64_t t = now_ms();
    oas_onboard_init(&g_onboard);
    if (g_onboard.phase == ONBOARD_DONE) start_ap(t);
    else set_phase(APP_SETUP, t);

    unsigned int prev_buttons = 0;
    int preset = DEFAULT_PRESET;
    oas_target_t target = OAS_TARGET_ALL;
    bool manual_armed = false; /* raise/lower needs a fresh press on the dashboard: X is also the confirm button on earlier screens */
    const char *toast = NULL;
    char toast_buf[32];
    int64_t toast_until = 0;
    char line[64];

    for (;;) {
        SceCtrlData pad;
        sceCtrlPeekBufferPositive(&pad, 1);
        unsigned int held = pad.Buttons;
        unsigned int pressed = held & ~prev_buttons;
        prev_buttons = held;
        t = now_ms();

        switch (g_phase) {
        case APP_SETUP:
            oas_ui_draw_message("Setup", "1. Turn on 'WiFi AP (PSP)' in the OAS-Man controller or app.",
                                "2. Save its open network in PSP Settings > Network Settings.", "X continue");
            if (pressed & PSP_CTRL_CROSS) {
                oas_onboard_scan_profiles(&g_onboard);
                set_phase(APP_PROFILES, t);
            }
            break;

        case APP_PROFILES:
            oas_ui_draw_profile_list(&g_onboard);
            if (pressed & PSP_CTRL_UP) oas_onboard_move_cursor(&g_onboard, -1);
            if (pressed & PSP_CTRL_DOWN) oas_onboard_move_cursor(&g_onboard, 1);
            if ((pressed & PSP_CTRL_CROSS) && g_onboard.profile_count > 0) {
                oas_onboard_pick_profile(&g_onboard);
                start_passkey_entry(APP_PROFILES);
            }
            if (pressed & PSP_CTRL_CIRCLE) set_phase(APP_SETUP, t);
            break;

        case APP_PASSKEY: {
            uint32_t value;
            int r = oas_ui_osk_frame(&value);
            if (r == 1) {
                oas_onboard_set_passkey(&g_onboard, value);
                close_link();
                if (g_net_ready && oas_net_ap_up()) start_tcp(t); /* re-entry after a wrong passkey: already on the AP */
                else start_ap(t);
            } else if (r < 0) {
                set_phase(g_passkey_return, t);
            }
            break;
        }

        case APP_AP_CONNECTING: {
            snprintf(line, sizeof(line), "Network profile %d", g_onboard.saved_index);
            oas_ui_draw_message("Joining Wi-Fi...", line, oas_net_debug_str(), "SELECT setup");
            oas_net_status_t st = oas_net_poll_ap();
            if (st == OAS_NET_OK) start_tcp(t);
            else if (st == OAS_NET_FAILED || t - g_phase_start > AP_CONNECT_TIMEOUT_MS) {
                oas_net_disconnect_ap();
                set_phase(APP_NET_ERROR, t);
            }
            if (pressed & PSP_CTRL_SELECT) go_to_setup(t);
            break;
        }

        case APP_NET_ERROR:
            oas_ui_draw_message("Could not join the manifold's Wi-Fi", "Is 'WiFi AP (PSP)' on and the WLAN switch up?",
                                oas_net_debug_str(), "X retry   SELECT setup");
            if (pressed & PSP_CTRL_CROSS) start_ap(t);
            if (pressed & PSP_CTRL_SELECT) go_to_setup(t);
            break;

        case APP_TCP_CONNECTING:
            oas_ui_draw_message("Looking for the manifold...", OAS_MANIFOLD_IP ":7272", oas_net_debug_str(), "SELECT setup");
            if (!oas_net_ap_up()) {
                close_link();
                start_ap(t);
                break;
            }
            if (!g_tcp_pending && t >= g_tcp_retry_at) {
                g_tcp_pending = oas_tcp_open();
                g_phase_start = t;
                if (!g_tcp_pending) g_tcp_retry_at = t + TCP_RETRY_DELAY_MS;
            }
            if (g_tcp_pending) {
                oas_net_status_t st = oas_tcp_poll_open();
                if (st == OAS_NET_OK) {
                    g_tcp_pending = false;
                    oas_client_reset(&g_client, t);
                    uint8_t f[OAS_FRAME_SIZE];
                    oas_build_auth(f, g_onboard.passkey);
                    send_frame(f);
                    g_last_ping = t;
                    set_phase(APP_AUTHING, t);
                } else if (st == OAS_NET_FAILED || t - g_phase_start > TCP_CONNECT_TIMEOUT_MS) {
                    close_link();
                    g_tcp_retry_at = t + TCP_RETRY_DELAY_MS;
                }
            }
            if (pressed & PSP_CTRL_SELECT) go_to_setup(t);
            break;

        case APP_AUTHING: {
            oas_ui_draw_message("Authenticating...", NULL, NULL, NULL);
            int rx = pump_rx(t); /* checked last: the manifold closes the socket right after a FAIL reply */
            if (g_client.link == OAS_LINK_AUTH_FAILED) {
                close_link();
                set_phase(APP_AUTH_FAILED, t);
            } else if (g_client.link == OAS_LINK_AUTHED) {
                request_presets();
                manual_armed = false;
                set_phase(APP_DASHBOARD, t);
            } else if (rx < 0 || t - g_phase_start > AUTH_TIMEOUT_MS) {
                close_link();
                start_tcp(t);
            }
            break;
        }

        case APP_AUTH_FAILED:
            snprintf(line, sizeof(line), "The manifold rejected passkey %06lu.", (unsigned long)g_onboard.passkey);
            oas_ui_draw_message("Wrong passkey", line, "It's the same 6-digit passkey the controller and app use.", "X re-enter passkey   SELECT setup");
            if (pressed & PSP_CTRL_CROSS) start_passkey_entry(APP_AUTH_FAILED);
            if (pressed & PSP_CTRL_SELECT) go_to_setup(t);
            break;

        case APP_DASHBOARD: {
            if (!oas_net_ap_up()) {
                close_link();
                start_ap(t);
                break;
            }
            if (pump_rx(t) < 0) {
                close_link();
                start_tcp(t);
                break;
            }
            bool lost = oas_client_signal_lost(&g_client, t);
            if (lost && t - g_client.last_status_ms > SIGNAL_LOST_RECONNECT_MS) {
                close_link();
                start_tcp(t);
                break;
            }

            if (pressed & PSP_CTRL_LTRIGGER) preset = (preset + OAS_PROFILE_COUNT - 1) % OAS_PROFILE_COUNT;
            if (pressed & PSP_CTRL_RTRIGGER) preset = (preset + 1) % OAS_PROFILE_COUNT;
            if (pressed & PSP_CTRL_LEFT) target = (oas_target_t)((target + OAS_TARGET_COUNT - 1) % OAS_TARGET_COUNT);
            if (pressed & PSP_CTRL_RIGHT) target = (oas_target_t)((target + 1) % OAS_TARGET_COUNT);
            if ((pressed & PSP_CTRL_CIRCLE) && !lost) {
                uint8_t f[OAS_FRAME_SIZE];
                oas_build_airup(f, preset);
                send_frame(f);
                snprintf(toast_buf, sizeof(toast_buf), "Air up to P%d", preset + 1);
                toast = toast_buf;
                toast_until = t + TOAST_MS;
            }

            bool up = held & PSP_CTRL_TRIANGLE;
            bool down = held & PSP_CTRL_CROSS;
            if (!up && !down) manual_armed = true;
            int dir = !manual_armed ? 0 : (up && !down) ? 1 : (down && !up) ? -1 : 0; /* both held = nothing */
            uint32_t bits = lost ? 0 : oas_valve_bits_for(target, dir);
            if (bits != g_client.sent_valve_bits && oas_tcp_is_open()) send_valves(bits);

            if (pressed & PSP_CTRL_SELECT) {
                go_to_setup(t);
                break;
            }

            oas_dash_view_t view;
            view.client = &g_client;
            view.signal_lost = lost;
            view.selected_preset = preset;
            view.target = target;
            view.valve_dir = bits ? dir : 0;
            view.toast = t < toast_until ? toast : NULL;
            oas_ui_draw_dashboard(&view);
            break;
        }
        }

        int ping_interval = g_client.sent_valve_bits ? HELD_PING_INTERVAL_MS : PING_INTERVAL_MS;
        if (oas_tcp_is_open() && (g_phase == APP_AUTHING || g_phase == APP_DASHBOARD) && t - g_last_ping >= ping_interval) {
            uint8_t f[OAS_FRAME_SIZE];
            oas_build_ping(f);
            send_frame(f);
            g_last_ping = t;
        }
    }

    return 0;
}
