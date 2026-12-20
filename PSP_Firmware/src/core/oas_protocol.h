/* oas_protocol.h - byte-exact mirror of BTOasPacket + the Wi-Fi framing in ESP32_SHARED_LIBS/src/BTOas.h; keep in sync. */
#ifndef OAS_PROTOCOL_H
#define OAS_PROTOCOL_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OAS_WIFI_TCP_PORT 7272
#define OAS_MANIFOLD_IP "192.168.4.1"
#define OAS_PACKET_SIZE 104
#define OAS_FRAME_SIZE (1 + OAS_PACKET_SIZE)
#define OAS_PROFILE_COUNT 5 /* MAX_PROFILE_COUNT in user_defines.h */

/* OasWifiChannel */
enum {
    OAS_CH_REST = 0,
    OAS_CH_STATUS = 1,
    OAS_CH_VALVECONTROL = 2,
    OAS_CH_PING = 3
};

/* BTOasIdentifier (only the ones this client uses) */
enum {
    OAS_CMD_IDLE = 0,
    OAS_CMD_STATUSREPORT = 1,
    OAS_CMD_AIRUPQUICK = 7,
    OAS_CMD_PRESETREPORT = 18,
    OAS_CMD_AUTHPACKET = 22
};

/* AuthResult */
enum {
    OAS_AUTH_WAITING = 0,
    OAS_AUTH_SUCCESS = 1,
    OAS_AUTH_FAIL = 2
};

/* StatusPacketBittset */
enum {
    OAS_STATUS_COMPRESSOR_FROZEN = 0,
    OAS_STATUS_COMPRESSOR_ON = 1,
    OAS_STATUS_ACC_ON = 2,
    OAS_STATUS_TIMER_EXPIRED = 3,
    OAS_STATUS_CLOCK = 4,
    OAS_STATUS_EBRAKE_ON = 5,
    OAS_STATUS_ADJUSTING = 6,
    OAS_STATUS_STABLE = 7,
    OAS_STATUS_PARKED = 8,
    OAS_STATUS_BASELINE_MISSING = 9
};

/* WHEEL_* order in user_defines.h: FP, RP, FD, RD, then the tank */
enum { OAS_FP = 0, OAS_RP = 1, OAS_FD = 2, OAS_RD = 3, OAS_TANK = 4 };

/* SOLENOID_INDEX in user_defines.h: corner c fills on bit 2c and dumps on bit 2c+1 */
#define OAS_VALVE_IN_BIT(corner) (1u << ((corner) * 2))
#define OAS_VALVE_OUT_BIT(corner) (1u << ((corner) * 2 + 1))

typedef struct {
    uint16_t cmd;
    uint8_t sender;
    uint8_t recipient;
    uint8_t args[100];
} oas_packet_t;

_Static_assert(sizeof(oas_packet_t) == OAS_PACKET_SIZE, "oas_packet_t must match BTOasPacket (104 bytes)");

typedef struct {
    int pressure[5]; /* FP, RP, FD, RD, tank */
    uint32_t flags;  /* StatusPacketBittset */
    int ai_percent;
    int battery_mv;  /* 0 = no reading */
} oas_status_t;

/* Little-endian views over args, like BTOasPacket::args16()/args32() */
uint16_t oas_get16(const oas_packet_t *p, int index);
uint32_t oas_get32(const oas_packet_t *p, int index);
void oas_set16(oas_packet_t *p, int index, uint16_t value);
void oas_set32(oas_packet_t *p, int index, uint32_t value);
uint16_t oas_get_cmd(const oas_packet_t *p);
void oas_packet_init(oas_packet_t *p, uint16_t cmd);

/* Frames: 1 channel byte + one packet; pkt NULL sends a zeroed payload */
void oas_frame_build(uint8_t frame[OAS_FRAME_SIZE], uint8_t channel, const oas_packet_t *pkt);
void oas_build_auth(uint8_t frame[OAS_FRAME_SIZE], uint32_t passkey);
void oas_build_airup(uint8_t frame[OAS_FRAME_SIZE], int profile);
void oas_build_preset_request(uint8_t frame[OAS_FRAME_SIZE], int profile);
void oas_build_valve(uint8_t frame[OAS_FRAME_SIZE], uint32_t bits);
void oas_build_ping(uint8_t frame[OAS_FRAME_SIZE]);

/* Parsers return false if the packet is not that type */
bool oas_parse_status(const oas_packet_t *p, oas_status_t *out);
bool oas_parse_auth_result(const oas_packet_t *p, int *result);
bool oas_parse_preset(const oas_packet_t *p, int *profile, int pressures[4]);

#ifdef __cplusplus
}
#endif

#endif
