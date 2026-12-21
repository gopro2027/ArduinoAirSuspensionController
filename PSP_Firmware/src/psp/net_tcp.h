/*
 * net_tcp.h - PSP Wi-Fi bring-up and the TCP link to the manifold.
 * AP bring-up derived from PSP-Flock (https://github.com/gregsqueeb/PSP-Flock), MIT License, Copyright (c) 2026 Flock Manufacturing.
 */

#ifndef OAS_NET_TCP_H
#define OAS_NET_TCP_H

#include <stdbool.h>
#include <stdint.h>
#include "../core/oas_protocol.h"

typedef enum {
    OAS_NET_PENDING,
    OAS_NET_OK,
    OAS_NET_FAILED
} oas_net_status_t;

/* Load network modules and init the stack; call once. Returns 0 on success */
int oas_net_init(void);

/* Join the saved AP profile (async); poll until OK or FAILED */
void oas_net_connect_ap(int profile_index);
oas_net_status_t oas_net_poll_ap(void);
bool oas_net_ap_up(void);
void oas_net_disconnect_ap(void);

/* Non-blocking TCP connect to the manifold; poll until OK or FAILED */
bool oas_tcp_open(void);
oas_net_status_t oas_tcp_poll_open(void);
bool oas_tcp_is_open(void);
/* Sends one whole frame; false means the link is broken */
bool oas_tcp_send(const uint8_t frame[OAS_FRAME_SIZE]);
/* 1 = a full frame was received, 0 = nothing yet, -1 = link closed or broken */
int oas_tcp_recv(uint8_t frame[OAS_FRAME_SIZE]);
void oas_tcp_close(void);

void oas_net_shutdown(void);
const char *oas_net_debug_str(void);

#endif
