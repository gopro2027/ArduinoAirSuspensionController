/* oas_protocol.c - BTOasPacket encode/decode; layouts follow ESP32_SHARED_LIBS/src/BTOas.cpp. */
#include "oas_protocol.h"

#include <string.h>

uint16_t oas_get16(const oas_packet_t *p, int index) {
    const uint8_t *b = &p->args[index * 2];
    return (uint16_t)(b[0] | (b[1] << 8));
}

uint32_t oas_get32(const oas_packet_t *p, int index) {
    const uint8_t *b = &p->args[index * 4];
    return (uint32_t)b[0] | ((uint32_t)b[1] << 8) | ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 24);
}

void oas_set16(oas_packet_t *p, int index, uint16_t value) {
    uint8_t *b = &p->args[index * 2];
    b[0] = (uint8_t)value;
    b[1] = (uint8_t)(value >> 8);
}

void oas_set32(oas_packet_t *p, int index, uint32_t value) {
    uint8_t *b = &p->args[index * 4];
    b[0] = (uint8_t)value;
    b[1] = (uint8_t)(value >> 8);
    b[2] = (uint8_t)(value >> 16);
    b[3] = (uint8_t)(value >> 24);
}

uint16_t oas_get_cmd(const oas_packet_t *p) {
    const uint8_t *b = (const uint8_t *)p;
    return (uint16_t)(b[0] | (b[1] << 8));
}

void oas_packet_init(oas_packet_t *p, uint16_t cmd) {
    memset(p, 0, sizeof(*p));
    uint8_t *b = (uint8_t *)p;
    b[0] = (uint8_t)cmd;
    b[1] = (uint8_t)(cmd >> 8);
}

void oas_frame_build(uint8_t frame[OAS_FRAME_SIZE], uint8_t channel, const oas_packet_t *pkt) {
    frame[0] = channel;
    if (pkt) {
        memcpy(frame + 1, pkt, OAS_PACKET_SIZE);
    } else {
        memset(frame + 1, 0, OAS_PACKET_SIZE);
    }
}

void oas_build_auth(uint8_t frame[OAS_FRAME_SIZE], uint32_t passkey) {
    oas_packet_t p;
    oas_packet_init(&p, OAS_CMD_AUTHPACKET);
    oas_set32(&p, 0, passkey);
    oas_set32(&p, 1, OAS_AUTH_WAITING);
    oas_frame_build(frame, OAS_CH_REST, &p);
}

void oas_build_airup(uint8_t frame[OAS_FRAME_SIZE], int profile) {
    oas_packet_t p;
    oas_packet_init(&p, OAS_CMD_AIRUPQUICK);
    oas_set32(&p, 0, (uint32_t)profile);
    oas_frame_build(frame, OAS_CH_REST, &p);
}

void oas_build_preset_request(uint8_t frame[OAS_FRAME_SIZE], int profile) {
    oas_packet_t p;
    oas_packet_init(&p, OAS_CMD_PRESETREPORT);
    oas_set16(&p, 4, (uint16_t)profile);
    oas_frame_build(frame, OAS_CH_REST, &p);
}

void oas_build_valve(uint8_t frame[OAS_FRAME_SIZE], uint32_t bits) {
    memset(frame, 0, OAS_FRAME_SIZE);
    frame[0] = OAS_CH_VALVECONTROL;
    frame[1] = (uint8_t)bits;
    frame[2] = (uint8_t)(bits >> 8);
    frame[3] = (uint8_t)(bits >> 16);
    frame[4] = (uint8_t)(bits >> 24);
}

void oas_build_ping(uint8_t frame[OAS_FRAME_SIZE]) {
    oas_frame_build(frame, OAS_CH_PING, NULL);
}

bool oas_parse_status(const oas_packet_t *p, oas_status_t *out) {
    if (oas_get_cmd(p) != OAS_CMD_STATUSREPORT) return false;
    for (int i = 0; i < 5; i++) out->pressure[i] = oas_get16(p, i);
    out->ai_percent = p->args[10];
    out->flags = oas_get32(p, 3);
    out->battery_mv = oas_get16(p, 8);
    return true;
}

bool oas_parse_auth_result(const oas_packet_t *p, int *result) {
    if (oas_get_cmd(p) != OAS_CMD_AUTHPACKET) return false;
    *result = (int)oas_get32(p, 1);
    return true;
}

bool oas_parse_preset(const oas_packet_t *p, int *profile, int pressures[4]) {
    if (oas_get_cmd(p) != OAS_CMD_PRESETREPORT) return false;
    for (int i = 0; i < 4; i++) pressures[i] = oas_get16(p, i);
    *profile = oas_get16(p, 4);
    return true;
}
