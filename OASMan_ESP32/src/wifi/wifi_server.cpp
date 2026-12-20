#include "wifi_server.h"
#include <lwip/sockets.h>
#include <lwip/api.h>
extern "C"
{
#include <lwip/priv/sockets_priv.h> // its lwip_socket_dbg_get_socket() declaration has no C++ guard
}
#include <lwip/priv/tcpip_priv.h>
#include <lwip/tcp.h>
#include <esp_wifi.h>
#include <esp_netif.h>
#include <esp_event.h>
#include <errno.h>
#include "bluetooth/ble.h"
#include "manifoldSaveData.h"

#define WIFI_CLIENT_SILENCE_TIMEOUT_MS 3000 // clients ping every 1 s; covers PSP sleep and half-open TCP
#define WIFI_CLIENT_HELD_VALVE_TIMEOUT_MS 1000 // clients ping every 250 ms while holding a valve, so a lost PSP can't keep one open for 3 s
#define WIFI_REST_QUEUE_DEPTH 10
#define WIFI_RECONCILE_MS 250
#define WIFI_SELECT_TIMEOUT_MS 10
#define WIFI_HEAP_LOG_MS 10000
#define WIFI_STATUS_STALE_MS 1500 // pause status to a client that missed a ping, so a stalled link can't pile up unacked data
#define WIFI_MAX_QUEUED_PBUFS 3   // per client; each is a ~1.5 KB pbuf, so a client that stops reading holds ~4.5 KB at most
#define WIFI_HEAP_FLOOR 12000     // below this every Wi-Fi station is dropped: BLE (controller + app) must keep its headroom
#define WIFI_HEAP_FLOOR_HOLD_MS 500 // a station's broadcast burst dips below the floor briefly; only a flood or leak stays there
#define WIFI_KICK_FLUSH_MS 1000     // how long a kicked client gets to ack its AUTHRESULT_FAIL before the reset

struct WifiClientSlot
{
    volatile bool active;
    volatile bool kick;
    int fd;
    unsigned long lastRxMs;
    bool valvesHeld; // last VALVECONTROL frame from this client was non-zero
    unsigned long kickedAtMs; // 0 until a kick starts flushing the AUTHRESULT_FAIL reply
    uint8_t rx[OAS_WIFI_FRAME_SIZE];
    size_t rxLen;
    uint8_t tx[OAS_WIFI_FRAME_SIZE];
    size_t txLen;
    size_t txOff;
    QueueHandle_t restQueue;
    QueueHandle_t statusMailbox; // depth 1, newest status wins
};

static WifiClientSlot slots[WIFI_MAX_CLIENTS];
static int listenFd = -1;

static uint16_t idOf(int i)
{
    return WIFI_CLIENT_ID_BASE + i;
}

static WifiClientSlot *slotFor(uint16_t client)
{
    if (!isWifiClient(client) || client - WIFI_CLIENT_ID_BASE >= WIFI_MAX_CLIENTS)
    {
        return nullptr;
    }
    return &slots[client - WIFI_CLIENT_ID_BASE];
}

void wifiQueueRest(uint16_t client, BTOasPacket *packet)
{
    WifiClientSlot *s = slotFor(client);
    if (s == nullptr || !s->active)
    {
        return;
    }
    if (xQueueSend(s->restQueue, packet, 0) != pdTRUE)
    {
        log_w("Wi-Fi client %04x REST queue full, dropped cmd %d", client, packet->cmd);
    }
}

void wifiQueueStatus(uint16_t client, const uint8_t *statusPacket)
{
    WifiClientSlot *s = slotFor(client);
    if (s == nullptr || !s->active)
    {
        return;
    }
    xQueueOverwrite(s->statusMailbox, statusPacket);
}

void wifiKickClient(uint16_t client)
{
    WifiClientSlot *s = slotFor(client);
    if (s != nullptr)
    {
        s->kick = true;
    }
}

struct PcbCall
{
    struct tcpip_api_call_data call;
    struct netconn *conn;
    bool abort;
    u16_t queued;
};

static err_t pcbCallOnTcpip(struct tcpip_api_call_data *call)
{
    PcbCall *c = (PcbCall *)call;
    struct tcp_pcb *pcb = c->conn->pcb.tcp;
    if (pcb != nullptr && c->abort)
    {
        tcp_abort(pcb); // lwIP's error callback clears conn->pcb.tcp, so close() then just frees the socket
    }
    else if (pcb != nullptr)
    {
        c->queued = tcp_sndqueuelen(pcb);
    }
    return ERR_OK;
}

// lwIP's socket API can't abort or report queued data (no SO_LINGER here), so this runs on the pcb from the tcpip thread; returns pbufs queued
static u16_t pcbCall(int fd, bool abort)
{
    struct lwip_sock *sock = lwip_socket_dbg_get_socket(fd);
    if (sock == nullptr || sock->conn == nullptr)
    {
        return 0;
    }
    PcbCall c = {};
    c.conn = sock->conn;
    c.abort = abort;
    tcpip_api_call(&pcbCallOnTcpip, &c.call);
    return c.queued;
}

// RST, never a graceful close: a vanished or non-acking peer would keep the closed pcb and its queued frames alive for minutes
static void dropClient(int i, const char *reason)
{
    WifiClientSlot &s = slots[i];
    if (!s.active)
    {
        return;
    }
    s.active = false;
    pcbCall(s.fd, true);
    close(s.fd);
    s.fd = -1;
    Serial.printf("Wi-Fi client %04x dropped: %s\n", idOf(i), reason);
    transportClientGone(idOf(i));
}

static void acceptClient()
{
    struct sockaddr_in addr;
    socklen_t addrLen = sizeof(addr);
    int fd = accept(listenFd, (struct sockaddr *)&addr, &addrLen);
    if (fd < 0)
    {
        return;
    }

    int i = 0;
    while (i < WIFI_MAX_CLIENTS && slots[i].active)
    {
        i++;
    }
    if (i == WIFI_MAX_CLIENTS)
    {
        pcbCall(fd, true);
        close(fd);
        Serial.println("Wi-Fi client refused: all slots in use");
        return;
    }

    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
    // Nagle stays on: with TCP_OVERSIZE_MSS every unacked small segment pins a ~1.5 KB pbuf, so NODELAY let one stalled client hold ~25 KB

    WifiClientSlot &s = slots[i];
    xQueueReset(s.restQueue);
    xQueueReset(s.statusMailbox);
    s.fd = fd;
    s.rxLen = 0;
    s.txLen = 0;
    s.txOff = 0;
    s.kick = false;
    s.kickedAtMs = 0;
    s.valvesHeld = false;
    s.lastRxMs = millis();
    s.active = true;
    Serial.printf("Wi-Fi client %04x connected from %s\n", idOf(i), inet_ntoa(addr.sin_addr));
    transportClientConnected(idOf(i)); // starts the same 5 s auth window as BLE
}

static void readClient(int i)
{
    WifiClientSlot &s = slots[i];
    while (s.active)
    {
        int n = recv(s.fd, s.rx + s.rxLen, OAS_WIFI_FRAME_SIZE - s.rxLen, 0);
        if (n == 0)
        {
            dropClient(i, "closed by client");
            return;
        }
        if (n < 0)
        {
            if (errno != EAGAIN && errno != EWOULDBLOCK)
            {
                dropClient(i, "recv error");
            }
            return;
        }
        s.rxLen += n;
        if (s.rxLen < OAS_WIFI_FRAME_SIZE)
        {
            continue;
        }
        s.rxLen = 0;
        s.lastRxMs = millis();
        uint8_t channel = s.rx[0];
        if (channel == OAS_WIFI_CHANNEL_VALVECONTROL)
        {
            s.valvesHeld = (s.rx[1] | s.rx[2] | s.rx[3] | s.rx[4]) != 0;
        }
        if (channel == OAS_WIFI_CHANNEL_REST || channel == OAS_WIFI_CHANNEL_VALVECONTROL)
        {
            transportReceive(idOf(i), channel, s.rx + 1, BTOAS_PACKET_SIZE);
        }
    }
}

// REST replies go out before status, like the BLE pump
static void writeClient(int i)
{
    WifiClientSlot &s = slots[i];
    while (s.active)
    {
        if (s.txOff >= s.txLen)
        {
            bool statusDue = millis() - s.lastRxMs < WIFI_STATUS_STALE_MS && uxQueueMessagesWaiting(s.statusMailbox) > 0;
            if ((uxQueueMessagesWaiting(s.restQueue) == 0 && !statusDue) || pcbCall(s.fd, false) >= WIFI_MAX_QUEUED_PBUFS)
            {
                return; // nothing to send, or the client isn't reading what it already has
            }
            if (xQueueReceive(s.restQueue, s.tx + 1, 0) == pdTRUE)
            {
                s.tx[0] = OAS_WIFI_CHANNEL_REST;
            }
            else if (millis() - s.lastRxMs < WIFI_STATUS_STALE_MS && xQueueReceive(s.statusMailbox, s.tx + 1, 0) == pdTRUE)
            {
                s.tx[0] = OAS_WIFI_CHANNEL_STATUS;
            }
            else
            {
                return;
            }
            s.txLen = OAS_WIFI_FRAME_SIZE;
            s.txOff = 0;
        }
        int n = send(s.fd, s.tx + s.txOff, s.txLen - s.txOff, 0);
        if (n < 0)
        {
            if (errno != EAGAIN && errno != EWOULDBLOCK)
            {
                dropClient(i, "send error");
            }
            return;
        }
        s.txOff += n;
    }
}

static void serviceSockets()
{
    fd_set readSet;
    FD_ZERO(&readSet);
    FD_SET(listenFd, &readSet);
    int maxFd = listenFd;
    for (int i = 0; i < WIFI_MAX_CLIENTS; i++)
    {
        if (slots[i].active && !slots[i].kick) // a kicked client gets no further reads, so no second passkey guess
        {
            FD_SET(slots[i].fd, &readSet);
            maxFd = max(maxFd, slots[i].fd);
        }
    }

    struct timeval timeout = {0, WIFI_SELECT_TIMEOUT_MS * 1000};
    int ready = select(maxFd + 1, &readSet, nullptr, nullptr, &timeout);
    if (ready < 0)
    {
        log_w("Wi-Fi select error %d", errno);
        delay(WIFI_SELECT_TIMEOUT_MS);
        ready = 0; // still run the kick and timeout checks below so held valves get released
    }

    for (int i = 0; i < WIFI_MAX_CLIENTS; i++)
    {
        WifiClientSlot &s = slots[i];
        if (!s.active)
        {
            continue;
        }
        if (ready > 0 && FD_ISSET(s.fd, &readSet))
        {
            readClient(i);
        }
        if (!s.active)
        {
            continue;
        }
        if (s.kick)
        {
            if (s.kickedAtMs == 0)
            {
                s.kickedAtMs = millis();
                writeClient(i); // send a queued AUTHRESULT_FAIL reply, then reset once it's acked or after WIFI_KICK_FLUSH_MS
            }
            if (pcbCall(s.fd, false) == 0 || millis() - s.kickedAtMs >= WIFI_KICK_FLUSH_MS)
            {
                dropClient(i, "kicked (auth failed or timed out)");
            }
            continue;
        }
        if (millis() - s.lastRxMs > (s.valvesHeld ? WIFI_CLIENT_HELD_VALVE_TIMEOUT_MS : WIFI_CLIENT_SILENCE_TIMEOUT_MS))
        {
            dropClient(i, s.valvesHeld ? "silent while holding a valve" : "no frames for 3 s");
            continue;
        }
        writeClient(i);
    }

    if (ready > 0 && FD_ISSET(listenFd, &readSet))
    {
        acceptClient();
    }
}

static bool openListenSocket()
{
    listenFd = socket(AF_INET, SOCK_STREAM, IPPROTO_IP);
    if (listenFd < 0)
    {
        return false;
    }
    int one = 1;
    setsockopt(listenFd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct sockaddr_in addr = {};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(OAS_WIFI_TCP_PORT);
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(listenFd, (struct sockaddr *)&addr, sizeof(addr)) < 0 || listen(listenFd, WIFI_MAX_CLIENTS) < 0)
    {
        close(listenFd);
        listenFd = -1;
        return false;
    }
    fcntl(listenFd, F_SETFL, fcntl(listenFd, F_GETFL, 0) | O_NONBLOCK);
    return true;
}

static esp_netif_t *apNetif = nullptr;
static volatile int stations = 0;

static void onWifiEvent(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == WIFI_EVENT && id == WIFI_EVENT_AP_STACONNECTED)
    {
        stations++;
        Serial.printf("Wi-Fi station " MACSTR " joined, free heap %u\n", MAC2STR(((wifi_event_ap_staconnected_t *)data)->mac), ESP.getFreeHeap());
    }
    else if (base == WIFI_EVENT && id == WIFI_EVENT_AP_STADISCONNECTED)
    {
        stations = stations > 0 ? stations - 1 : 0;
        Serial.printf("Wi-Fi station " MACSTR " left, free heap %u\n", MAC2STR(((wifi_event_ap_stadisconnected_t *)data)->mac), ESP.getFreeHeap());
    }
}

// Plain ESP-IDF instead of Arduino's WiFi.mode(): Arduino allows 32 dynamic RX buffers + A-MPDU, so one chatty laptop could drain the heap BLE needs
static bool initWifiDriver()
{
    if (apNetif == nullptr)
    {
        esp_netif_init();
        esp_err_t err = esp_event_loop_create_default();
        if (err != ESP_OK && err != ESP_ERR_INVALID_STATE)
        {
            return false;
        }
        apNetif = esp_netif_create_default_wifi_ap(); // kept across stop/start, like Arduino does
        if (apNetif == nullptr)
        {
            return false;
        }
        esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, &onWifiEvent, nullptr);
    }
    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    cfg.static_rx_buf_num = 4;
    cfg.dynamic_rx_buf_num = 8; // caps what a flooding station can take (~1.6 KB each); was 32 under Arduino
    cfg.tx_buf_type = 1;        // dynamic, as Arduino uses
    cfg.static_tx_buf_num = 0;
    cfg.dynamic_tx_buf_num = 8;
    cfg.cache_tx_buf_num = 4;   // can't be zero
    cfg.ampdu_rx_enable = 0;
    cfg.ampdu_tx_enable = 0;
    cfg.nvs_enable = 0;         // keep the AP config out of NVS
    return esp_wifi_init(&cfg) == ESP_OK;
}

// Restart DHCP on 192.168.4.1/24 once the netif is up, like Arduino's softAPConfig; the one build without it gave no PC a lease
static void configureApIp()
{
    for (int i = 0; i < 100 && !esp_netif_is_netif_up(apNetif); i++)
    {
        delay(10); // the AP_START event brings the netif up and starts DHCP with defaults; reconfigure after that, like Arduino's softAPConfig
    }
    esp_netif_dhcp_status_t status;
    if (esp_netif_dhcps_get_status(apNetif, &status) == ESP_OK && status != ESP_NETIF_DHCP_STOPPED)
    {
        esp_netif_dhcps_stop(apNetif);
    }
    esp_netif_ip_info_t ip = {};
    IP4_ADDR(&ip.ip, 192, 168, 4, 1);
    IP4_ADDR(&ip.netmask, 255, 255, 255, 0);
    IP4_ADDR(&ip.gw, 192, 168, 4, 1);
    esp_netif_set_ip_info(apNetif, &ip);
    esp_netif_dhcps_start(apNetif);
}

static bool startAp()
{
    for (int i = 0; i < WIFI_MAX_CLIENTS; i++)
    {
        if (slots[i].restQueue == nullptr)
        {
            slots[i].fd = -1;
            slots[i].restQueue = xQueueCreate(WIFI_REST_QUEUE_DEPTH, BTOAS_PACKET_SIZE);
            slots[i].statusMailbox = xQueueCreate(1, BTOAS_PACKET_SIZE);
        }
    }

    uint32_t heapBefore = ESP.getFreeHeap();
    String ssid = getbleName();
    wifi_config_t conf = {};
    strlcpy((char *)conf.ap.ssid, ssid.c_str(), sizeof(conf.ap.ssid));
    conf.ap.ssid_len = strlen((char *)conf.ap.ssid);
    conf.ap.channel = 1;
    conf.ap.authmode = WIFI_AUTH_OPEN;
    conf.ap.max_connection = WIFI_MAX_CLIENTS;
    conf.ap.beacon_interval = 100;
    // never esp_wifi_set_ps(WIFI_PS_NONE) here: with BT running IDF requires modem sleep
    bool driverUp = initWifiDriver();
    // b/g only: the PSP is 802.11b, and without 11n no station can send aggregated multi-KB frames into our few RX buffers
    if (!driverUp || esp_wifi_set_mode(WIFI_MODE_AP) != ESP_OK || esp_wifi_set_protocol(WIFI_IF_AP, WIFI_PROTOCOL_11B | WIFI_PROTOCOL_11G) != ESP_OK ||
        esp_wifi_set_config(WIFI_IF_AP, &conf) != ESP_OK || esp_wifi_start() != ESP_OK)
    {
        Serial.printf("Wi-Fi AP failed to start (free heap %u), staying off until toggled\n", heapBefore);
        if (driverUp)
        {
            esp_wifi_stop();
            esp_wifi_deinit();
        }
        return false;
    }
    configureApIp();
    if (!openListenSocket())
    {
        Serial.println("Wi-Fi AP: listen socket failed, staying off until toggled");
        esp_wifi_stop();
        esp_wifi_deinit();
        return false;
    }
    Serial.printf("Wi-Fi AP '%s' (open) up at 192.168.4.1:%d, free heap %u -> %u\n", ssid.c_str(), OAS_WIFI_TCP_PORT, heapBefore, ESP.getFreeHeap());
    return true;
}

static void stopAp()
{
    for (int i = 0; i < WIFI_MAX_CLIENTS; i++)
    {
        dropClient(i, "Wi-Fi AP turned off");
    }
    if (listenFd >= 0)
    {
        close(listenFd);
        listenFd = -1;
    }
    esp_wifi_stop();
    esp_wifi_deinit(); // frees the driver's buffers until the next start
    stations = 0;
    Serial.printf("Wi-Fi AP off, free heap %u\n", ESP.getFreeHeap());
}

void task_wifi(void *parameters)
{
    while (!bleSetupDone)
    {
        delay(100); // transportClient* hop onto the BTstack thread, so BLE must be up first
    }

    bool apRunning = false;
    esp_reset_reason_t resetReason = esp_reset_reason();
    // a failed start is not retried until the setting is toggled off and on; after a crash reset we don't auto-start either, so a crashing AP can't boot-loop the manifold
    bool startFailed = resetReason == ESP_RST_PANIC || resetReason == ESP_RST_INT_WDT || resetReason == ESP_RST_TASK_WDT || resetReason == ESP_RST_WDT;
    if (startFailed && getwifiApEnabled())
    {
        Serial.printf("Wi-Fi AP not auto-started after crash reset (reason %d); toggle it off and on to start\n", resetReason);
    }
    unsigned long lastReconcileMs = 0;
    for (;;)
    {
        if (millis() - lastReconcileMs >= WIFI_RECONCILE_MS)
        {
            lastReconcileMs = millis();
            bool wanted = getwifiApEnabled();
            if (!wanted)
            {
                startFailed = false;
            }
            if (wanted && !apRunning && !startFailed)
            {
                apRunning = startAp();
                startFailed = !apRunning;
                if (apRunning)
                {
                    bleSetGamepadSniff(true); // gamepads that connect later are switched by bp32's connect callback
                }
                Serial.printf("Wi-Fi task stack headroom (bytes): %u\n", uxTaskGetStackHighWaterMark(NULL));
            }
            else if (!wanted && apRunning)
            {
                stopAp();
                apRunning = false;
                bleSetGamepadSniff(false);
            }
        }

        if (apRunning)
        {
            serviceSockets();
            static unsigned long belowFloorSinceMs = 0;
            if (ESP.getFreeHeap() >= WIFI_HEAP_FLOOR)
            {
                belowFloorSinceMs = 0;
            }
            else if (belowFloorSinceMs == 0)
            {
                belowFloorSinceMs = millis();
            }
            else if (millis() - belowFloorSinceMs >= WIFI_HEAP_FLOOR_HOLD_MS)
            {
                belowFloorSinceMs = 0;
                Serial.printf("Wi-Fi AP: free heap %u below floor, dropping all Wi-Fi clients and stations\n", ESP.getFreeHeap());
                for (int i = 0; i < WIFI_MAX_CLIENTS; i++)
                {
                    dropClient(i, "heap floor");
                }
                esp_wifi_deauth_sta(0); // 0 = every station
            }
            static unsigned long lastHeapLogMs = 0;
            if (millis() - lastHeapLogMs >= WIFI_HEAP_LOG_MS)
            {
                lastHeapLogMs = millis();
                Serial.printf("Wi-Fi AP: %d station(s), free heap %u, min %u, largest block %u\n", stations, ESP.getFreeHeap(), ESP.getMinFreeHeap(), ESP.getMaxAllocHeap());
            }
        }
        else
        {
            delay(WIFI_RECONCILE_MS);
        }
    }
}
