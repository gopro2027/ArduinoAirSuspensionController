#include "wifi_server.h"
#include <WiFi.h>
#include <lwip/sockets.h>
#include <errno.h>
#include "bluetooth/ble.h"
#include "manifoldSaveData.h"

#define WIFI_CLIENT_SILENCE_TIMEOUT_MS 3000 // clients ping every 1 s; covers PSP sleep and half-open TCP
#define WIFI_CLIENT_HELD_VALVE_TIMEOUT_MS 1000 // clients ping every 250 ms while holding a valve, so a lost PSP can't keep one open for 3 s
#define WIFI_REST_QUEUE_DEPTH 10
#define WIFI_RECONCILE_MS 250
#define WIFI_SELECT_TIMEOUT_MS 10

struct WifiClientSlot
{
    volatile bool active;
    volatile bool kick;
    int fd;
    unsigned long lastRxMs;
    bool valvesHeld; // last VALVECONTROL frame from this client was non-zero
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

static void dropClient(int i, const char *reason)
{
    WifiClientSlot &s = slots[i];
    if (!s.active)
    {
        return;
    }
    s.active = false;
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
        close(fd);
        Serial.println("Wi-Fi client refused: all slots in use");
        return;
    }

    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
    int one = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));

    WifiClientSlot &s = slots[i];
    xQueueReset(s.restQueue);
    xQueueReset(s.statusMailbox);
    s.fd = fd;
    s.rxLen = 0;
    s.txLen = 0;
    s.txOff = 0;
    s.kick = false;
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
            if (xQueueReceive(s.restQueue, s.tx + 1, 0) == pdTRUE)
            {
                s.tx[0] = OAS_WIFI_CHANNEL_REST;
            }
            else if (xQueueReceive(s.statusMailbox, s.tx + 1, 0) == pdTRUE)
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
        if (slots[i].active)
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
            writeClient(i); // flush a queued AUTHRESULT_FAIL reply first
            dropClient(i, "kicked (auth failed or timed out)");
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
    WiFi.persistent(false); // keep the AP config out of NVS
    // never WiFi.setSleep(false) here: with BT running IDF requires modem sleep
    if (!WiFi.mode(WIFI_AP) || !WiFi.softAP(ssid.c_str(), nullptr, 1, 0, WIFI_MAX_CLIENTS) || !openListenSocket())
    {
        Serial.printf("Wi-Fi AP failed to start (free heap %u), staying off until toggled\n", heapBefore);
        WiFi.mode(WIFI_OFF);
        return false;
    }
    Serial.printf("Wi-Fi AP '%s' (open) up at %s:%d, free heap %u -> %u\n", ssid.c_str(), WiFi.softAPIP().toString().c_str(), OAS_WIFI_TCP_PORT, heapBefore, ESP.getFreeHeap());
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
    WiFi.softAPdisconnect(true);
    WiFi.mode(WIFI_OFF);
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
                Serial.printf("Wi-Fi task stack headroom (bytes): %u\n", uxTaskGetStackHighWaterMark(NULL));
            }
            else if (!wanted && apRunning)
            {
                stopAp();
                apRunning = false;
            }
        }

        if (apRunning)
        {
            serviceSockets();
        }
        else
        {
            delay(WIFI_RECONCILE_MS);
        }
    }
}
