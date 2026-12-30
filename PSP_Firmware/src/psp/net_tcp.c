/*
 * net_tcp.c - PSP Wi-Fi bring-up (sceNetApctl) and the TCP link to the manifold (libcglue POSIX sockets).
 * AP bring-up derived from PSP-Flock (https://github.com/gregsqueeb/PSP-Flock), MIT License, Copyright (c) 2026 Flock Manufacturing.
 */

#include "net_tcp.h"

#include <pspkernel.h>
#include <pspnet.h>
#include <pspnet_inet.h>
#include <pspnet_apctl.h>
#include <psputility.h>

#include <sys/socket.h>
#include <sys/select.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
#include <fcntl.h>
#include <errno.h>
#include <unistd.h>
#include <string.h>
#include <stdio.h>

#define NET_POOL_SIZE (128 * 1024)
#define APCTL_STACK_SIZE 0x1800
#define APCTL_STATE_GOT_IP 4
#define SEND_RETRY_LIMIT 50 /* x 1 ms when the socket buffer is momentarily full */

static int g_sock = -1;
static bool g_open = false;
static uint8_t g_rx[OAS_PACKET_SIZE];
static int g_rx_len = 0;
static char g_debug[96] = "";

int oas_net_init(void) {
    int ret;
    if ((ret = sceUtilityLoadNetModule(PSP_NET_MODULE_COMMON)) < 0) { sprintf(g_debug, "LoadNetModule COMMON 0x%08X", ret); return ret; }
    if ((ret = sceUtilityLoadNetModule(PSP_NET_MODULE_INET)) < 0) { sprintf(g_debug, "LoadNetModule INET 0x%08X", ret); return ret; }
    if ((ret = sceNetInit(NET_POOL_SIZE, 42, 0, 42, 0)) < 0) { sprintf(g_debug, "sceNetInit 0x%08X", ret); return ret; }
    if ((ret = sceNetInetInit()) < 0) { sprintf(g_debug, "sceNetInetInit 0x%08X", ret); return ret; }
    if ((ret = sceNetApctlInit(APCTL_STACK_SIZE, 42)) < 0) { sprintf(g_debug, "sceNetApctlInit 0x%08X", ret); return ret; }
    sprintf(g_debug, "net init OK");
    return 0;
}

void oas_net_connect_ap(int profile_index) {
    int ret = sceNetApctlConnect(profile_index);
    sprintf(g_debug, "apctlConnect(%d) 0x%08X", profile_index, ret);
}

oas_net_status_t oas_net_poll_ap(void) {
    int state = 0;
    if (sceNetApctlGetState(&state) < 0) return OAS_NET_FAILED;
    sprintf(g_debug, "apctl state %d", state);
    return state == APCTL_STATE_GOT_IP ? OAS_NET_OK : OAS_NET_PENDING;
}

bool oas_net_ap_up(void) {
    int state = 0;
    return sceNetApctlGetState(&state) >= 0 && state == APCTL_STATE_GOT_IP;
}

void oas_net_disconnect_ap(void) {
    oas_tcp_close();
    sceNetApctlDisconnect();
}

bool oas_tcp_open(void) {
    oas_tcp_close();
    g_sock = socket(AF_INET, SOCK_STREAM, 0);
    if (g_sock < 0) {
        sprintf(g_debug, "socket errno %d", errno);
        return false;
    }
    fcntl(g_sock, F_SETFL, O_NONBLOCK);
    int one = 1;
    setsockopt(g_sock, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one)); /* valve release must not wait on Nagle */

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(OAS_WIFI_TCP_PORT);
    addr.sin_addr.s_addr = inet_addr(OAS_MANIFOLD_IP);
    if (connect(g_sock, (struct sockaddr *)&addr, sizeof(addr)) == 0) {
        g_open = true;
        return true;
    }
    if (errno != EINPROGRESS && errno != EWOULDBLOCK && errno != EALREADY) {
        sprintf(g_debug, "connect errno %d", errno);
        oas_tcp_close();
        return false;
    }
    sprintf(g_debug, "connecting to %s:%d", OAS_MANIFOLD_IP, OAS_WIFI_TCP_PORT);
    return true;
}

oas_net_status_t oas_tcp_poll_open(void) {
    if (g_sock < 0) return OAS_NET_FAILED;
    if (g_open) return OAS_NET_OK;

    fd_set wfds;
    FD_ZERO(&wfds);
    FD_SET(g_sock, &wfds);
    struct timeval tv = {0, 0};
    int ready = select(g_sock + 1, NULL, &wfds, NULL, &tv);
    if (ready < 0) {
        sprintf(g_debug, "select errno %d", errno);
        return OAS_NET_FAILED;
    }
    if (ready == 0) return OAS_NET_PENDING;

    int err = 0;
    socklen_t len = sizeof(err);
    getsockopt(g_sock, SOL_SOCKET, SO_ERROR, &err, &len);
    if (err != 0) {
        sprintf(g_debug, "connect failed %d", err);
        return OAS_NET_FAILED;
    }
    g_open = true;
    g_rx_len = 0;
    sprintf(g_debug, "connected");
    return OAS_NET_OK;
}

bool oas_tcp_is_open(void) {
    return g_open;
}

bool oas_tcp_send(const oas_packet_t *p) {
    if (!g_open) return false;
    const uint8_t *bytes = (const uint8_t *)p;
    int sent = 0;
    int retries = 0;
    while (sent < OAS_PACKET_SIZE) {
        int n = send(g_sock, bytes + sent, OAS_PACKET_SIZE - sent, 0);
        if (n > 0) {
            sent += n;
            continue;
        }
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK) && retries++ < SEND_RETRY_LIMIT) {
            sceKernelDelayThread(1000);
            continue;
        }
        sprintf(g_debug, "send errno %d", errno);
        return false;
    }
    return true;
}

int oas_tcp_recv(oas_packet_t *p) {
    if (!g_open) return -1;
    int n = recv(g_sock, g_rx + g_rx_len, OAS_PACKET_SIZE - g_rx_len, 0);
    if (n == 0) {
        sprintf(g_debug, "closed by manifold");
        return -1;
    }
    if (n < 0) {
        if (errno == EAGAIN || errno == EWOULDBLOCK) return 0;
        sprintf(g_debug, "recv errno %d", errno);
        return -1;
    }
    g_rx_len += n;
    if (g_rx_len < OAS_PACKET_SIZE) return 0;
    memcpy(p, g_rx, OAS_PACKET_SIZE);
    g_rx_len = 0;
    return 1;
}

void oas_tcp_close(void) {
    if (g_sock >= 0) close(g_sock);
    g_sock = -1;
    g_open = false;
    g_rx_len = 0;
}

void oas_net_shutdown(void) {
    oas_tcp_close();
    sceNetApctlDisconnect();
    sceNetApctlTerm();
    sceNetInetTerm();
    sceNetTerm();
}

const char *oas_net_debug_str(void) {
    return g_debug;
}
