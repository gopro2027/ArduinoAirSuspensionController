/* test_protocol.c - host tests for the BTOasPacket mirror and client state (no PSP SDK needed). */
#include <stdio.h>
#include <string.h>

#include "core/oas_protocol.h"
#include "core/oas_client.h"

static int failures = 0;
#define CHECK(cond) do { if (!(cond)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); failures++; } } while (0)

static void test_sizes(void) {
    CHECK(sizeof(oas_packet_t) == 104);
    CHECK(OAS_FRAME_SIZE == 105);
}

static void test_auth_frame(void) {
    uint8_t f[OAS_FRAME_SIZE];
    oas_build_auth(f, 202777); /* 202777 = 0x00031819 */
    CHECK(f[0] == OAS_CH_REST);
    CHECK(f[1] == 22 && f[2] == 0);            /* cmd AUTHPACKET, little-endian */
    CHECK(f[3] == 0 && f[4] == 0);             /* sender, recipient */
    CHECK(f[5] == 0x19 && f[6] == 0x18 && f[7] == 0x03 && f[8] == 0x00); /* args32[0] = passkey */
    CHECK(f[9] == 0 && f[10] == 0 && f[11] == 0 && f[12] == 0);          /* args32[1] = WAITING */
    for (int i = 13; i < OAS_FRAME_SIZE; i++) CHECK(f[i] == 0);
}

static void test_airup_and_preset_frames(void) {
    uint8_t f[OAS_FRAME_SIZE];
    oas_build_airup(f, 3);
    CHECK(f[0] == OAS_CH_REST && f[1] == 7 && f[5] == 3 && f[6] == 0);
    oas_build_preset_request(f, 4);
    CHECK(f[0] == OAS_CH_REST && f[1] == 18);
    CHECK(f[5 + 8] == 4 && f[5 + 9] == 0);     /* args16[4] = profile index */
}

static void test_valve_and_ping_frames(void) {
    uint8_t f[OAS_FRAME_SIZE];
    oas_build_valve(f, 0x81);
    CHECK(f[0] == OAS_CH_VALVECONTROL && f[1] == 0x81 && f[2] == 0 && f[3] == 0 && f[4] == 0);
    oas_build_ping(f);
    CHECK(f[0] == OAS_CH_PING);
    for (int i = 1; i < OAS_FRAME_SIZE; i++) CHECK(f[i] == 0);
}

/* Status bytes laid out as StatusPacket::StatusPacket in BTOas.cpp builds them */
static void make_status_frame(uint8_t f[OAS_FRAME_SIZE]) {
    memset(f, 0, OAS_FRAME_SIZE);
    f[0] = OAS_CH_STATUS;
    f[1] = 1;                                  /* STATUSREPORT */
    uint8_t *a = f + 5;
    a[0] = 100; a[1] = 0;                      /* FP */
    a[2] = 101; a[3] = 0;                      /* RP */
    a[4] = 102; a[5] = 0;                      /* FD */
    a[6] = 103; a[7] = 0;                      /* RD */
    a[8] = 0x2C; a[9] = 0x01;                  /* tank 300 */
    a[10] = 64;                                /* AI % */
    a[12] = 0x42; a[13] = 0x01;                /* bitset: COMPRESSOR_ON | ADJUSTING | PARKED */
    a[16] = 0x9C; a[17] = 0x31;                /* battery 12700 mV */
}

static void test_status_parse(void) {
    uint8_t f[OAS_FRAME_SIZE];
    make_status_frame(f);
    oas_status_t s;
    CHECK(oas_parse_status((const oas_packet_t *)(f + 1), &s));
    CHECK(s.pressure[OAS_FP] == 100 && s.pressure[OAS_RP] == 101 && s.pressure[OAS_FD] == 102 && s.pressure[OAS_RD] == 103);
    CHECK(s.pressure[OAS_TANK] == 300);
    CHECK(s.ai_percent == 64);
    CHECK(s.flags == ((1u << OAS_STATUS_COMPRESSOR_ON) | (1u << OAS_STATUS_ADJUSTING) | (1u << OAS_STATUS_PARKED)));
    CHECK(s.battery_mv == 12700);
}

static void test_valve_bits(void) {
    /* SOLENOID_INDEX: FP_IN 0, FP_OUT 1, RP_IN 2, RP_OUT 3, FD_IN 4, FD_OUT 5, RD_IN 6, RD_OUT 7 */
    CHECK(oas_valve_bits_for(OAS_TARGET_FP, 1) == 0x01);
    CHECK(oas_valve_bits_for(OAS_TARGET_FP, -1) == 0x02);
    CHECK(oas_valve_bits_for(OAS_TARGET_RD, 1) == 0x40);
    CHECK(oas_valve_bits_for(OAS_TARGET_FRONT, 1) == (0x01 | 0x10));
    CHECK(oas_valve_bits_for(OAS_TARGET_REAR, -1) == (0x08 | 0x80));
    CHECK(oas_valve_bits_for(OAS_TARGET_ALL, 1) == 0x55);
    CHECK(oas_valve_bits_for(OAS_TARGET_ALL, -1) == 0xAA);
    CHECK(oas_valve_bits_for(OAS_TARGET_ALL, 0) == 0);
}

static void test_client_flow(void) {
    oas_client_t c;
    uint8_t f[OAS_FRAME_SIZE];
    oas_client_reset(&c, 0);
    CHECK(c.link == OAS_LINK_AUTHING);

    make_status_frame(f); /* status before auth is ignored */
    oas_client_handle_frame(&c, f, 10);
    CHECK(!c.have_status);

    oas_packet_t p;
    oas_packet_init(&p, OAS_CMD_AUTHPACKET);
    oas_set32(&p, 1, OAS_AUTH_SUCCESS);
    oas_frame_build(f, OAS_CH_REST, &p);
    oas_client_handle_frame(&c, f, 20);
    CHECK(c.link == OAS_LINK_AUTHED);

    make_status_frame(f);
    oas_client_handle_frame(&c, f, 30);
    CHECK(c.have_status && c.status.pressure[OAS_TANK] == 300);
    CHECK(!oas_client_signal_lost(&c, 30 + OAS_SIGNAL_LOST_MS));
    CHECK(oas_client_signal_lost(&c, 31 + OAS_SIGNAL_LOST_MS));

    oas_packet_init(&p, OAS_CMD_PRESETREPORT);
    oas_set16(&p, 0, 80); oas_set16(&p, 1, 81); oas_set16(&p, 2, 82); oas_set16(&p, 3, 83); oas_set16(&p, 4, 2);
    oas_frame_build(f, OAS_CH_REST, &p);
    oas_client_handle_frame(&c, f, 40);
    CHECK(c.preset_known[2] && c.preset[2][0] == 80 && c.preset[2][3] == 83);

    oas_client_reset(&c, 0);
    oas_packet_init(&p, OAS_CMD_AUTHPACKET);
    oas_set32(&p, 1, OAS_AUTH_FAIL);
    oas_frame_build(f, OAS_CH_REST, &p);
    oas_client_handle_frame(&c, f, 5);
    CHECK(c.link == OAS_LINK_AUTH_FAILED);
}

int main(void) {
    test_sizes();
    test_auth_frame();
    test_airup_and_preset_frames();
    test_valve_and_ping_frames();
    test_status_parse();
    test_valve_bits();
    test_client_flow();
    if (failures) {
        printf("%d check(s) failed\n", failures);
        return 1;
    }
    printf("all protocol tests passed\n");
    return 0;
}
