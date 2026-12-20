/* oas_client.h - platform-independent client state: auth, status, presets, manual valve targets. */
#ifndef OAS_CLIENT_H
#define OAS_CLIENT_H

#include <stdint.h>
#include <stdbool.h>
#include "oas_protocol.h"

#ifdef __cplusplus
extern "C" {
#endif

#define OAS_SIGNAL_LOST_MS 2000 /* no status for this long = signal lost */

typedef enum {
    OAS_LINK_DOWN,
    OAS_LINK_AUTHING,
    OAS_LINK_AUTHED,
    OAS_LINK_AUTH_FAILED
} oas_link_t;

/* Manual valve targets, cycled with the D-pad */
typedef enum {
    OAS_TARGET_FP,
    OAS_TARGET_RP,
    OAS_TARGET_FD,
    OAS_TARGET_RD,
    OAS_TARGET_FRONT,
    OAS_TARGET_REAR,
    OAS_TARGET_ALL,
    OAS_TARGET_COUNT
} oas_target_t;

typedef struct {
    oas_link_t link;
    bool have_status;
    oas_status_t status;
    int64_t last_status_ms;
    int preset[OAS_PROFILE_COUNT][4];
    bool preset_known[OAS_PROFILE_COUNT];
    uint32_t sent_valve_bits; /* last bitset sent to the manifold */
} oas_client_t;

/* Fresh state for a new TCP connection (link = AUTHING, valves closed) */
void oas_client_reset(oas_client_t *c, int64_t now_ms);

/* Feed one received frame */
void oas_client_handle_frame(oas_client_t *c, const uint8_t frame[OAS_FRAME_SIZE], int64_t now_ms);

/* True when authed but no status arrived for OAS_SIGNAL_LOST_MS */
bool oas_client_signal_lost(const oas_client_t *c, int64_t now_ms);

/* Does the target include this corner (OAS_FP..OAS_RD)? */
bool oas_target_has_corner(oas_target_t target, int corner);

/* Valve bitset for raising (dir > 0) or lowering (dir < 0) a target; dir 0 = all closed */
uint32_t oas_valve_bits_for(oas_target_t target, int dir);

const char *oas_target_name(oas_target_t target);

#ifdef __cplusplus
}
#endif

#endif
