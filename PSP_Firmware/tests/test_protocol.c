/* test_protocol.c - host tests for the BTOasPacket mirror and client state (no PSP SDK needed). */
#include <stdio.h>
#include <string.h>

#include "core/oas_protocol.h"
#include "core/oas_client.h"

static int failures = 0;
#define CHECK(cond) do { if (!(cond)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); failures++; } } while (0)

static void test_sizes(void) {
    CHECK(sizeof(oas_packet_t) == 104);
}

static void test_auth_packet(void) {
    oas_packet_t p;
    const uint8_t *b = (const uint8_t *)&p;
    oas_build_auth(&p, 202777); /* 202777 = 0x00031819 */
    CHECK(b[0] == 22 && b[1] == 0);            /* cmd AUTHPACKET, little-endian */
    CHECK(b[2] == 0 && b[3] == 0);             /* sender, recipient */
    CHECK(b[4] == 0x19 && b[5] == 0x18 && b[6] == 0x03 && b[7] == 0x00); /* args32[0] = passkey */
    for (int i = 8; i < OAS_PACKET_SIZE; i++) CHECK(b[i] == 0);          /* args32[1] = WAITING, rest unused */
}

static void test_airup_and_preset_packets(void) {
    oas_packet_t p;
    const uint8_t *b = (const uint8_t *)&p;
    oas_build_airup(&p, 3);
    CHECK(b[0] == 7 && b[4] == 3 && b[5] == 0);
    oas_build_preset_request(&p, 4);
    CHECK(b[0] == 18);
    CHECK(b[4 + 8] == 4 && b[4 + 9] == 0);     /* args16[4] = profile index */
}

static void test_valve_and_ping_packets(void) {
    oas_packet_t p;
    const uint8_t *b = (const uint8_t *)&p;
    oas_build_valve(&p, 0x81);
    CHECK(b[0] == 40 && b[1] == 0 && b[2] == 0 && b[3] == 0); /* cmd WIFIVALVECONTROL */
    CHECK(b[4] == 0x81);                       /* args32[0] = bitset */
    for (int i = 5; i < OAS_PACKET_SIZE; i++) CHECK(b[i] == 0);
    oas_build_ping(&p);
    for (int i = 0; i < OAS_PACKET_SIZE; i++) CHECK(b[i] == 0); /* IDLE = all zeros */
}

/* Status bytes laid out as StatusPacket::StatusPacket in BTOas.cpp builds them */
static void make_status_packet(oas_packet_t *p) {
    memset(p, 0, sizeof(*p));
    ((uint8_t *)p)[0] = 1;                     /* STATUSREPORT */
    uint8_t *a = p->args;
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
    oas_packet_t p;
    make_status_packet(&p);
    oas_status_t s;
    CHECK(oas_parse_status(&p, &s));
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
    oas_packet_t p;
    oas_client_reset(&c, 0);
    CHECK(c.link == OAS_LINK_AUTHING);

    make_status_packet(&p); /* status before auth is ignored */
    oas_client_handle_packet(&c, &p, 10);
    CHECK(!c.have_status);

    oas_packet_init(&p, OAS_CMD_AUTHPACKET);
    oas_set32(&p, 1, OAS_AUTH_SUCCESS);
    oas_client_handle_packet(&c, &p, 20);
    CHECK(c.link == OAS_LINK_AUTHED);

    make_status_packet(&p);
    oas_client_handle_packet(&c, &p, 30);
    CHECK(c.have_status && c.status.pressure[OAS_TANK] == 300);
    CHECK(!oas_client_signal_lost(&c, 30 + OAS_SIGNAL_LOST_MS));
    CHECK(oas_client_signal_lost(&c, 31 + OAS_SIGNAL_LOST_MS));

    oas_packet_init(&p, OAS_CMD_PRESETREPORT);
    oas_set16(&p, 0, 80); oas_set16(&p, 1, 81); oas_set16(&p, 2, 82); oas_set16(&p, 3, 83); oas_set16(&p, 4, 2);
    oas_client_handle_packet(&c, &p, 40);
    CHECK(c.preset_known[2] && c.preset[2][0] == 80 && c.preset[2][3] == 83);

    oas_client_reset(&c, 0);
    oas_packet_init(&p, OAS_CMD_AUTHPACKET);
    oas_set32(&p, 1, OAS_AUTH_FAIL);
    oas_client_handle_packet(&c, &p, 5);
    CHECK(c.link == OAS_LINK_AUTH_FAILED);
}

int main(void) {
    test_sizes();
    test_auth_packet();
    test_airup_and_preset_packets();
    test_valve_and_ping_packets();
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
