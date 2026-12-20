/* oas_client.c - see oas_client.h */
#include "oas_client.h"

#include <string.h>

void oas_client_reset(oas_client_t *c, int64_t now_ms) {
    memset(c, 0, sizeof(*c));
    c->link = OAS_LINK_AUTHING;
    c->last_status_ms = now_ms;
}

void oas_client_handle_frame(oas_client_t *c, const uint8_t frame[OAS_FRAME_SIZE], int64_t now_ms) {
    const oas_packet_t *p = (const oas_packet_t *)(frame + 1);

    if (frame[0] == OAS_CH_STATUS) {
        if (c->link == OAS_LINK_AUTHED && oas_parse_status(p, &c->status)) {
            c->have_status = true;
            c->last_status_ms = now_ms;
        }
        return;
    }
    if (frame[0] != OAS_CH_REST) return;

    int result;
    if (oas_parse_auth_result(p, &result)) {
        if (c->link == OAS_LINK_AUTHING) {
            if (result == OAS_AUTH_SUCCESS) {
                c->link = OAS_LINK_AUTHED;
                c->last_status_ms = now_ms;
            } else if (result == OAS_AUTH_FAIL) {
                c->link = OAS_LINK_AUTH_FAILED;
            }
        }
        return;
    }
    if (c->link != OAS_LINK_AUTHED) return; /* manifold sends nothing else before auth, ignore if it does */

    int profile;
    int pressures[4];
    if (oas_parse_preset(p, &profile, pressures) && profile >= 0 && profile < OAS_PROFILE_COUNT) {
        memcpy(c->preset[profile], pressures, sizeof(pressures));
        c->preset_known[profile] = true;
    }
}

bool oas_client_signal_lost(const oas_client_t *c, int64_t now_ms) {
    return c->link == OAS_LINK_AUTHED && now_ms - c->last_status_ms > OAS_SIGNAL_LOST_MS;
}

bool oas_target_has_corner(oas_target_t target, int corner) {
    switch (target) {
    case OAS_TARGET_FP: return corner == OAS_FP;
    case OAS_TARGET_RP: return corner == OAS_RP;
    case OAS_TARGET_FD: return corner == OAS_FD;
    case OAS_TARGET_RD: return corner == OAS_RD;
    case OAS_TARGET_FRONT: return corner == OAS_FP || corner == OAS_FD;
    case OAS_TARGET_REAR: return corner == OAS_RP || corner == OAS_RD;
    case OAS_TARGET_ALL: return corner >= OAS_FP && corner <= OAS_RD;
    default: return false;
    }
}

uint32_t oas_valve_bits_for(oas_target_t target, int dir) {
    uint32_t bits = 0;
    if (dir == 0) return 0;
    for (int corner = OAS_FP; corner <= OAS_RD; corner++) {
        if (oas_target_has_corner(target, corner)) {
            bits |= dir > 0 ? OAS_VALVE_IN_BIT(corner) : OAS_VALVE_OUT_BIT(corner);
        }
    }
    return bits;
}

const char *oas_target_name(oas_target_t target) {
    static const char *names[OAS_TARGET_COUNT] = {
        "Front Pass", "Rear Pass", "Front Driver", "Rear Driver", "Front Axle", "Rear Axle", "All Corners"
    };
    return (target >= 0 && target < OAS_TARGET_COUNT) ? names[target] : "?";
}
