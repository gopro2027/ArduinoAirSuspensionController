#include "ble.h"
#include "esp_bt.h"
#include "wifi/wifi_server.h"
#include <functional>
extern "C"
{
#include "uni_hid_device.h" // Bluepad32's device table, for each gamepad's ACL handle; the header has no C++ guard
}

#define GAMEPAD_SNIFF_SLOTS 18 // 11.25 ms; the manifold only reads gamepads every 100 ms anyway

struct BtstackCall
{
    std::function<void()> fn;
    SemaphoreHandle_t done;
};

static void btstackCallTrampoline(void *context)
{
    BtstackCall *call = (BtstackCall *)context;
    call->fn();
    xSemaphoreGive(call->done);
}

// BTstack is not thread-safe: run fn on its run-loop thread and wait for it (never call from the BTstack thread itself)
static void runOnBtstackThread(std::function<void()> fn)
{
    StaticSemaphore_t doneBuffer;
    BtstackCall call = {fn, xSemaphoreCreateBinaryStatic(&doneBuffer)};
    btstack_context_callback_registration_t registration = {};
    registration.callback = &btstackCallTrampoline;
    registration.context = &call;
    btstack_run_loop_execute_on_main_thread(&registration);
    xSemaphoreTake(call.done, portMAX_DELAY);
    vSemaphoreDelete(call.done);
}

#define ble2_new
#ifdef ble2_new

#pragma region bluetooth packet mover util

// Only used on the BTstack thread (runReceivedPacket, auth reply, blePumpTick), so no lock
namespace packetMover
{

#define BTOASPACKETCOUNT 20 // was: 10; busy clients now keep their packets queued until they disconnect so we bumped it
    struct PacketEntry
    {
        bool taken;
        hci_con_handle_t con_handle;
        BTOasPacket packet;
    };
    PacketEntry packets[BTOASPACKETCOUNT];

    // Next queued packet for this client (its auth reply first), left in the queue; clear ->taken once it has been sent
    PacketEntry *peekNextPacket(hci_con_handle_t con_handle)
    {
        PacketEntry *first = nullptr;
        for (int i = 0; i < BTOASPACKETCOUNT; i++)
        {
            if (packets[i].taken && packets[i].con_handle == con_handle)
            {
                if (packets[i].packet.cmd == BTOasIdentifier::AUTHPACKET)
                {
                    return &packets[i]; // clients ignore everything until they see auth success
                }
                if (first == nullptr)
                {
                    first = &packets[i];
                }
            }
        }
        return first;
    }

    void dropPacketsForGoneClients()
    {
        for (int i = 0; i < BTOASPACKETCOUNT; i++)
        {
            if (packets[i].taken && gap_get_connection_type(packets[i].con_handle) == GAP_CONNECTION_INVALID)
            {
                packets[i].taken = false; // client is gone, drop its packet
            }
        }
    }
    void sendRestPacket(BTOasPacket *packet, hci_con_handle_t con_handle)
    {
        for (int i = 0; i < BTOASPACKETCOUNT; i++)
        {
            if (!packets[i].taken)
            {
                packets[i].taken = true;
                memcpy(&packets[i].packet, packet, BTOAS_PACKET_SIZE);
                packets[i].con_handle = con_handle;
                break;
            }
        }
    }

    void clearPacketsForHandle(hci_con_handle_t con_handle)
    {
        for (int i = 0; i < BTOASPACKETCOUNT; i++)
        {
            if (packets[i].taken && packets[i].con_handle == con_handle)
            {
                packets[i].taken = false;
            }
        }
    }

};

#pragma endregion

// Wi-Fi client ids go to the Wi-Fi transport, BLE handles to the BLE notify queue
static void sendRestToClient(BTOasPacket *packet, hci_con_handle_t client)
{
    if (isWifiClient(client))
    {
        wifiQueueRest(client, packet);
    }
    else
    {
        packetMover::sendRestPacket(packet, client);
    }
}

static void disconnectClient(hci_con_handle_t client, const uint8_t *addr)
{
    if (isWifiClient(client))
    {
        wifiKickClient(client);
    }
    else if (!isBTDeviceARegisteredController(addr)) // BLE only: a Wi-Fi client's zeroed addr matches empty allow-list slots
    {
        gap_disconnect(client);
    }
    else
    {
        log_i("Client is a registered controller, not disconnecting: %s", bd_addr_to_str(addr));
    }
}

// Based on this file: https://github.com/mo-thunderz/Esp32BlePart2/blob/main/Arduino/BLE_server_2characteristics/BLE_server_2characteristics.ino

#define BLE_PUMP_TICK_MS 10 // send requests are re-issued every tick (was delay(10) between status notifies)
static void blePumpTick(btstack_timer_source_t *timer);
static btstack_timer_source_t blePumpTimer;
static void freeNotifySlot(hci_con_handle_t handle);

// Service and characteristic handles
const static uint16_t status_characteristic_value_handle = ATT_CHARACTERISTIC_66fda100_8972_4ec7_971c_3fd30b3072ac_01_VALUE_HANDLE;
const static uint16_t status_characteristic_client_configuration_handle = ATT_CHARACTERISTIC_66fda100_8972_4ec7_971c_3fd30b3072ac_01_CLIENT_CONFIGURATION_HANDLE;

const static uint16_t rest_characteristic_value_handle = ATT_CHARACTERISTIC_f573f13f_b38e_415e_b8f0_59a6a19a4e02_01_VALUE_HANDLE;
const static uint16_t rest_characteristic_client_configuration_handle = ATT_CHARACTERISTIC_f573f13f_b38e_415e_b8f0_59a6a19a4e02_01_CLIENT_CONFIGURATION_HANDLE;

const static uint16_t valve_control_characteristic_value_handle = ATT_CHARACTERISTIC_e225a15a_e816_4e9d_99b7_c384f91f273b_01_VALUE_HANDLE;
const static uint16_t valve_control_characteristic_client_configuration_handle = ATT_CHARACTERISTIC_e225a15a_e816_4e9d_99b7_c384f91f273b_01_CLIENT_CONFIGURATION_HANDLE;

// General Discoverable = 0x02
// BR/EDR Not supported = 0x04
#define APP_AD_FLAGS 0x06

// Connection tracking
const int MAX_CONNECTIONS = 5;

uint64_t currentUserNum = 1;

// Characteristic data buffers
static uint8_t status_characteristic_data[BTOAS_PACKET_SIZE];
static uint8_t rest_characteristic_data[BTOAS_PACKET_SIZE];
static uint8_t valve_control_characteristic_data[4]; // 32-bit value

std::set<hci_con_handle_t> authedClients;
bool isAuthed(hci_con_handle_t conn_id)
{
    return std::find(authedClients.begin(), authedClients.end(), conn_id) != authedClients.end();
}
void addAuthed(hci_con_handle_t conn_id)
{
    authedClients.insert(conn_id);
}

__attribute__((noinline))   // This is to prevent LTO from trying to inline this function and realizing that authedClients is never called from the same thread (explained below) and defaulting it to constant 0.
                            // Specifically in the 'is vehicle on' call when BOARD_ALWAYS_ON_ACC_UNUSED_USE_BT_CONN_AS_VEHICLE_ON is true this function is used, and it is the only use in that thread so the threat of compiling as a const 0 is possible depending on the compiler. 
                            // The reason this exists is because this is technically not a thread safe usage, but the risk is very low on the .size() call (no crash risk, just plus or minus 1 of the actual value in an edge case, and it's only compared to 0 in a sample of 5 so it is basically zero risk when used in that case).
                            // Deliberately not mirrored into a std::atomic count: size() is one aligned 32-bit load on ESP32, and a second variable would have to be kept in sync with the set.
int getBLEConnectedClientCount()
{
    return authedClients.size();
}

// code for checking if a client auth times out
struct ClientTime
{
    uint16_t conn_id;
    bd_addr_t addr;
    unsigned long connectTime;
};
std::vector<ClientTime> connectedClientTimer;
void addConnectedClient(ClientTime cl)
{
    connectedClientTimer.push_back(cl);
}

#define AUTH_TIMEOUT 5000
// Must run on the BTstack thread: connectedClientTimer and authedClients are modified there
void checkConnectedClients()
{
    unsigned long curtime = millis();

    std::vector<ClientTime>::iterator iter;
    for (iter = connectedClientTimer.begin(); iter != connectedClientTimer.end();)
    {
        if ((*iter).connectTime + AUTH_TIMEOUT < curtime)
        {
            // check for authed
            if (!isAuthed((*iter).conn_id))
            {
                // not authed, go ahead and disconnect
                log_i("Client auth timed out... disconnecting: %i", (*iter).conn_id);

                disconnectClient((*iter).conn_id, (*iter).addr);
            }
            // remove
            iter = connectedClientTimer.erase(iter);
        }
        else
        {
            ++iter;
        }
    }
}

void removeAuthed(hci_con_handle_t conn_id)
{
    auto index = std::find(authedClients.begin(), authedClients.end(), conn_id);
    while (index != authedClients.end())
    {
        log_i("Removing auth from client: %i", conn_id);
        authedClients.erase(index);
        index = std::find(authedClients.begin(), authedClients.end(), conn_id);
    }

    // now remove it from the security check part
    std::vector<ClientTime>::iterator iter;
    for (iter = connectedClientTimer.begin(); iter != connectedClientTimer.end();)
    {

        if ((*iter).conn_id == conn_id)
        {
            iter = connectedClientTimer.erase(iter);
        }
        else
        {
            ++iter;
        }
    }
}

// ATT read callback
static uint16_t att_read_callback(hci_con_handle_t con_handle, uint16_t att_handle, uint16_t offset, uint8_t *buffer, uint16_t buffer_size)
{
    if (att_handle == status_characteristic_value_handle)
    {
        return att_read_callback_handle_blob(status_characteristic_data, sizeof(status_characteristic_data), offset, buffer, buffer_size);
    }
    if (att_handle == rest_characteristic_value_handle)
    {
        return att_read_callback_handle_blob(rest_characteristic_data, sizeof(rest_characteristic_data), offset, buffer, buffer_size);
    }
    if (att_handle == valve_control_characteristic_value_handle)
    {
        return att_read_callback_handle_blob(valve_control_characteristic_data, sizeof(valve_control_characteristic_data), offset, buffer, buffer_size);
    }
    if (att_handle == status_characteristic_client_configuration_handle)
    {
        return 1; // att_read_callback_handle_little_endian_16(status_characteristic_client_configuration[con_handle], offset, buffer, buffer_size);
    }
    if (att_handle == rest_characteristic_client_configuration_handle)
    {
        return 1; // att_read_callback_handle_little_endian_16(rest_characteristic_client_configuration[con_handle], offset, buffer, buffer_size);
    }
    if (att_handle == valve_control_characteristic_client_configuration_handle)
    {
        return 1; // att_read_callback_handle_little_endian_16(valve_control_characteristic_client_configuration[con_handle], offset, buffer, buffer_size);
    }
    return 0;
}

void runReceivedPacket(hci_con_handle_t con_handle, BTOasPacket *packet);

// Last valve bitset written over the VALVECONTROL characteristic. File scope (was: a
// static local inside att_write_callback) so the disconnect handler can release it.
static unsigned int valveTableValues = 0;

// Safety: a client can drop (out of range, app killed, battery dead) while it is still
// holding a valve open, and nothing would ever write the closing bitset - leaving that
// solenoid energized indefinitely. On any disconnect, force the bitset back to 0 and
// close whatever it had open.
static void releaseHeldValves()
{
    if (valveTableValues == 0)
    {
        return;
    }

    Serial.printf("Client disconnected with valve bitset %u still open, closing all\n", valveTableValues);
    for (int i = 0; i < SOLENOID_COUNT; i++)
    {
        if ((valveTableValues >> i) & 1)
        {
            Serial.print("Closing ");
            Serial.println(i);
            getManifold()->get(i)->close();
        }
    }
    valveTableValues = 0;
}

// REST write from any transport (BLE characteristic or Wi-Fi frame); BTstack thread only
static void handleRestWrite(hci_con_handle_t con_handle, const uint8_t *buffer, uint16_t buffer_size)
{
    if (buffer_size == 0)
    {
        return;
    }

    // Zero-fill before parsing: clients may write fewer than BTOAS_PACKET_SIZE
    // bytes; unset args (especially setValues) must not read stack garbage.
    static BTOasPacket rxRestPacket;
    memset(&rxRestPacket, 0, sizeof(rxRestPacket));
    const uint16_t copyLen =
        buffer_size < BTOAS_PACKET_SIZE ? buffer_size : BTOAS_PACKET_SIZE;
    memcpy(&rxRestPacket, buffer, copyLen);
    if (isAuthed(con_handle))
    {
        rxRestPacket.dump(); // authed clients only: ~18 ms of serial on this thread, so a stranger on the open AP could stall BLE with it
        runReceivedPacket(con_handle, &rxRestPacket);
    }

    // Authed thing on connect
    if (rxRestPacket.cmd == BTOasIdentifier::AUTHPACKET)
    {
        AuthPacket *ap = ((AuthPacket *)&rxRestPacket);
        if (ap->getBleAuthResult() == AuthResult::AUTHRESULT_WAITING)
        {
            // AUTH REQUEST
            bool passkeyCorrect = ap->getBlePasskey() == getblePasskey();
            if (passkeyCorrect)
            {
                addAuthed(con_handle);
            }
            ap->setBleAuthResult(passkeyCorrect ? AuthResult::AUTHRESULT_SUCCESS : AuthResult::AUTHRESULT_FAIL);
            sendRestToClient(ap, con_handle);
            if (!passkeyCorrect && isWifiClient(con_handle)) // open AP: one passkey guess per connection; BLE can retry until AUTH_TIMEOUT
            {
                wifiKickClient(con_handle); // after the reply is queued, or the kick could beat it
            }
            //  memcpy(rest_characteristic_data, ap->tx(), BTOAS_PACKET_SIZE);
            //  att_server_notify_SAFE(con_handle, rest_characteristic_value_handle, rest_characteristic_data, BTOAS_PACKET_SIZE);
        }
    }
}

// Valve bitset write from any transport; BTstack thread only
static void handleValveWrite(hci_con_handle_t con_handle, const uint8_t *buffer, uint16_t buffer_size)
{
    if (isAuthed(con_handle))
    {
        // for some reason some devices send less than the 4 bytes required for this (notably, only 1 byte gets sent from the mobile app). So this little trick gets us into a 4 byte buffer safely
        uint8_t valveControlBittsetArr[4] = {0};
        memcpy(valveControlBittsetArr, buffer, buffer_size > 3 ? 4 : buffer_size);

        unsigned int valveControlBittset = *(unsigned int *)&valveControlBittsetArr; // little_endian_read_32(buffer, 0);
        Serial.printf("Value received for valve: %i\n", valveControlBittset);

        for (int i = 0; i < SOLENOID_COUNT; i++)
        {
            bool prevVal = (valveTableValues >> i) & 1;
            bool curVal = (valveControlBittset >> i) & 1;
            if (prevVal != curVal)
            {
                if (curVal)
                {
                    Serial.print("Opening ");
                    Serial.println(i);
                    getManifold()->get(i)->open();
                }
                else
                {
                    Serial.print("Closing ");
                    Serial.println(i);
                    getManifold()->get(i)->close();
                }
            }
        }
        valveTableValues = valveControlBittset;
    }
}

// ATT write callback
static int att_write_callback(hci_con_handle_t con_handle, uint16_t att_handle, uint16_t transaction_mode, uint16_t offset, uint8_t *buffer, uint16_t buffer_size)
{
    if (att_handle == rest_characteristic_value_handle)
    {
        handleRestWrite(con_handle, buffer, buffer_size);
        return 0;
    }

    if (att_handle == valve_control_characteristic_value_handle)
    {
        handleValveWrite(con_handle, buffer, buffer_size);
        return 0;
    }

    // if (att_handle == status_characteristic_client_configuration_handle)
    // {
    //     log_i("STATUS CHARACTERISTIC WRITTEN?? %i", little_endian_read_16(buffer, 0));
    //     // status_characteristic_client_configuration[con_handle] = little_endian_read_16(buffer, 0); // setting status_characteristic_client_configuration to 1
    //     return 0;
    // }
    // if (att_handle == rest_characteristic_client_configuration_handle)
    // {
    //     log_i("REST CHARACTERISTIC WRITTEN?? %i", little_endian_read_16(buffer, 0));
    //     // rest_characteristic_client_configuration[con_handle] = little_endian_read_16(buffer, 0);
    //     return 0;
    // }
    // if (att_handle == valve_control_characteristic_client_configuration_handle)
    // {
    //     log_i("VALVE CHARACTERISTIC WRITTEN?? %i", little_endian_read_16(buffer, 0));
    //     // valve_control_characteristic_client_configuration[con_handle] = little_endian_read_16(buffer, 0);
    //     return 0;
    // }

    return 0;
}

static void handle_connection_complete(uint8_t *packet)
{
    hci_con_handle_t handle = hci_subevent_le_connection_complete_get_connection_handle(packet);
    uint8_t status = hci_subevent_le_connection_complete_get_status(packet);

    bd_addr_t addr;
    hci_subevent_le_connection_complete_get_peer_address(packet, addr);
    printf("Connected to device with MAC: %s\n", bd_addr_to_str(addr));

    if (status != ERROR_CODE_SUCCESS)
    {
        printf("Connection failed with status 0x%02x\n", status);
        return;
    }

    log_i("Connection established, handle: %04x", handle);

    // Send assign recipient packet
    // AssignRecipientPacket arp(currentUserNum);
    // memcpy(rest_characteristic_data, arp.tx(), BTOAS_PACKET_SIZE);
    currentUserNum++;

    ClientTime ct = {};
    ct.conn_id = handle;
    ct.connectTime = millis();
    memcpy(ct.addr, addr, sizeof(bd_addr_t));

    addConnectedClient(ct);

    gap_advertisements_enable(1);

    // Request faster connection parameters
    gap_request_connection_parameter_update(
        handle,
        12, // min_interval: 15ms
        24, // max_interval: 30ms
        0,  // latency
        100 // timeout: 1000ms
    );
}

// HCI event handler
static void hci_event_handler(uint8_t packet_type, uint16_t channel, uint8_t *packet, uint16_t size)
{
    UNUSED(channel);
    UNUSED(size);

    log_i("hci_event_handler called");

    if (packet_type != HCI_EVENT_PACKET)
        return;

    switch (hci_event_packet_get_type(packet))
    {
    case HCI_EVENT_DISCONNECTION_COMPLETE:
        log_i("Client disconnected!");
        {
            hci_con_handle_t disconnected = hci_event_disconnection_complete_get_connection_handle(packet);
            removeAuthed(disconnected);
            packetMover::clearPacketsForHandle(disconnected);
            freeNotifySlot(disconnected);
        }
        // don't leave a valve open because the client disconnected mid-hold
        releaseHeldValves();
        gap_advertisements_enable(1);
        break;

    case HCI_EVENT_LE_META:
        switch (hci_event_le_meta_get_subevent_code(packet))
        {
        case HCI_SUBEVENT_LE_CONNECTION_COMPLETE:
            handle_connection_complete(packet);
            break;
        }
        break;

    case BTSTACK_EVENT_STATE:
        if (btstack_event_state_get_state(packet) == HCI_STATE_WORKING)
        {
            log_i("BTstack activated, start advertising");
            gap_advertisements_enable(1);
        }
        break;

    default:
        break;
    }
}
#define ESP_GATT_MAX_MTU_SIZE 517
#include "btstack.h"

static std::vector<uint8_t> adv_data;
void generateAdvData(String name)
{
    static bool advDataGenerated = false;
    if (advDataGenerated)
        return;
    advDataGenerated = true;

    uint8_t nameLength = name.length();
    if (nameLength > 8)
        nameLength = 8;

    adv_data.insert(adv_data.end(), {2, BLUETOOTH_DATA_TYPE_FLAGS, APP_AD_FLAGS});
    adv_data.insert(adv_data.end(), {(uint8_t)(nameLength + 1), BLUETOOTH_DATA_TYPE_COMPLETE_LOCAL_NAME});
    for (uint8_t c : name)
    {
        adv_data.push_back(c);
    }
    adv_data.insert(adv_data.end(), {17, BLUETOOTH_DATA_TYPE_COMPLETE_LIST_OF_128_BIT_SERVICE_CLASS_UUIDS, 0xf0, 0x25, 0xb6, 0x15, 0x3d, 0x3e, 0xb2, 0x9e, 0x91, 0x44, 0xb4, 0xd3, 0xc8, 0x25, 0x94, 0x67}); // 128-bit Service UUIDs (complete list)
}

static volatile bool bleSetupDone = false; // read from the Wi-Fi task

void ble_setup()
{
    // raise BLE TX power from the +3 dBm default to +9 dBm max; BTstack is already up here so the STATE event is missed
    esp_err_t pwrDefault = esp_ble_tx_power_set(ESP_BLE_PWR_TYPE_DEFAULT, ESP_PWR_LVL_P9);
    esp_err_t pwrAdv = esp_ble_tx_power_set(ESP_BLE_PWR_TYPE_ADV, ESP_PWR_LVL_P9);
    esp_err_t pwrScan = esp_ble_tx_power_set(ESP_BLE_PWR_TYPE_SCAN, ESP_PWR_LVL_P9);
    Serial.printf("BLE TX power set err=%d/%d/%d level default=%d adv=%d (7 = +9 dBm)\n", pwrDefault, pwrAdv, pwrScan, esp_ble_tx_power_get(ESP_BLE_PWR_TYPE_DEFAULT), esp_ble_tx_power_get(ESP_BLE_PWR_TYPE_ADV));

    runOnBtstackThread([&]() {
        // Initialize characteristic data
        IdlePacket idlepacket;
        memcpy(rest_characteristic_data, idlepacket.tx(), BTOAS_PACKET_SIZE);

        int valveValue = 0;
        little_endian_store_32(valve_control_characteristic_data, 0, valveValue);

        // Initialize ATT Server with our database
        att_server_init(profile_data, att_read_callback, att_write_callback);

        att_server_register_packet_handler(hci_event_handler);

        // Set device name
        // Update GAP local name (used by GATT Device Name characteristic)
        static String localName; // BTstack keeps this pointer, so it must outlive the call
        localName = getbleName();
        gap_set_local_name(localName.c_str());
        gap_discoverable_control(1);

        gap_set_max_number_peripheral_connections(MAX_CONNECTIONS);

        l2cap_set_max_le_mtu(ESP_GATT_MAX_MTU_SIZE);

        // Set advertisement parameters

        uint16_t adv_int_min = 32;
        uint16_t adv_int_max = 48;
        uint8_t adv_type = 0;
        bd_addr_t null_addr;
        memset(null_addr, 0, 6);

        gap_advertisements_set_params(adv_int_min, adv_int_max, adv_type, 0, null_addr, 0x07, 0x00);

        generateAdvData(getbleName());

        // Apply adv data
        gap_advertisements_set_data(adv_data.size(), adv_data.data());
        gap_advertisements_enable(true);

        // Start the send pump; from here on all BLE traffic runs on this thread
        btstack_run_loop_set_timer_handler(&blePumpTimer, &blePumpTick);
        btstack_run_loop_set_timer(&blePumpTimer, BLE_PUMP_TICK_MS);
        btstack_run_loop_add_timer(&blePumpTimer);
    });

    Serial.print("Broadcast started, name:");
    Serial.println(getbleName().c_str());
    Serial.println("Waiting a client connection to notify...");
    bleSetupDone = true;
}

#pragma region externally used

bool isBleSetupDone()
{
    return bleSetupDone;
}

// Non-BLE transports (Wi-Fi) enter here from their own task; each call hops onto the BTstack thread
void transportClientConnected(uint16_t client)
{
    runOnBtstackThread([client]() {
        ClientTime ct = {};
        ct.conn_id = client;
        ct.connectTime = millis();
        addConnectedClient(ct);
    });
}

void transportReceive(uint16_t client, const BTOasPacket *packet)
{
    runOnBtstackThread([&]() {
        handleRestWrite(client, (const uint8_t *)packet, BTOAS_PACKET_SIZE);
    });
}

void transportClientGone(uint16_t client)
{
    runOnBtstackThread([client]() {
        removeAuthed(client);
        releaseHeldValves(); // same as a BLE disconnect: never leave a valve open
    });
}

// An active gamepad link leaves the SoftAP almost no airtime (Espressif rates SoftAP + BR/EDR as unstable); sniff mode frees it between reports
void bleSetGamepadSniff(bool on)
{
    runOnBtstackThread([on]() {
        for (int i = 0; i < CONFIG_BLUEPAD32_MAX_DEVICES; i++)
        {
            uni_hid_device_t *d = uni_hid_device_get_instance_for_idx(i);
            if (d == nullptr || !d->conn.connected || gap_get_connection_type(d->conn.handle) != GAP_CONNECTION_ACL)
            {
                continue;
            }
            uint8_t status = on ? gap_sniff_mode_enter(d->conn.handle, GAMEPAD_SNIFF_SLOTS, GAMEPAD_SNIFF_SLOTS, 4, 2) : gap_sniff_mode_exit(d->conn.handle);
            Serial.printf("BP32: gamepad link %04x sniff %s, status %u\n", d->conn.handle, on ? "on" : "off", status);
        }
    });
}

#pragma endregion

ConfigValuesPacket buildCurrentConfigValuesPacket()
{
    uint32_t configFlagsBits = 0;
    if (getriseOnStart())
        configFlagsBits |= (1 << ConfigFlagsBit::CONFIG_RISE_ON_START);
    if (getmaintainPressure())
        configFlagsBits |= (1 << ConfigFlagsBit::CONFIG_MAINTAIN_PRESSURE);
#if ENABLE_AIR_OUT_ON_SHUTOFF
    if (getairOutOnShutoff())
        configFlagsBits |= (1 << ConfigFlagsBit::CONFIG_AIR_OUT_ON_SHUTOFF);
#endif
    if (getheightSensorMode())
        configFlagsBits |= (1 << ConfigFlagsBit::CONFIG_HEIGHT_SENSOR_MODE);
    if (getsafetyMode())
        configFlagsBits |= (1 << ConfigFlagsBit::CONFIG_SAFETY_MODE);
    if (getsensorlessLeveling())
        configFlagsBits |= (1 << ConfigFlagsBit::CONFIG_SENSORLESS_LEVELING);
    if (getebrakeConnected())
        configFlagsBits |= (1 << ConfigFlagsBit::CONFIG_EBRAKE_CONNECTED);
    if (getwifiApEnabled())
        configFlagsBits |= (1 << ConfigFlagsBit::CONFIG_WIFI_AP_ENABLED);

    AuxillaryOutputModePayload auxillaryOutputConfig;
    auxillaryOutputConfig.mode = (AuxillaryOutputMode)getauxillaryOutputMode();
    auxillaryOutputConfig.timeUnit = (AuxillaryOutputModeTimeUnit)getauxillaryOutputModeTimeUnit();
    auxillaryOutputConfig.time = getauxillaryOutputTime();
    auxillaryOutputConfig.interval = getauxillaryOutputInterval();
    return ConfigValuesPacket(false, getbagMaxPressure(), getsystemShutoffTimeM(), getcompressorOnPSI(), getcompressorOffPSI(), getpressureSensorMax(), getrfButtonAPreset(), getrfButtonBPreset(), getrfButtonCPreset(), getrfButtonDPreset(), getAirUpBagStretchTriggerBelowPressure(), getAirUpBagStretchPressure(), getcompressorCrankOffset(), configFlagsBits, auxillaryOutputConfig);
}

#define REST_MIN_SPACING_MS 80       // was delay(40) before + delay(40) after each REST packet

static unsigned long lastRestSentMs = 0;

// One per connection; BTstack holds `request` in that connection's list until the callback fires or the connection is gone
struct NotifySlot
{
    bool used;
    hci_con_handle_t handle;
    bool statusPending;
    btstack_context_callback_registration_t request;
};
static NotifySlot notifySlots[MAX_CONNECTIONS];

static NotifySlot *notifySlotFor(hci_con_handle_t handle)
{
    NotifySlot *freeSlot = nullptr;
    for (NotifySlot &slot : notifySlots)
    {
        if (slot.used && slot.handle == handle)
        {
            return &slot;
        }
        if (!slot.used && freeSlot == nullptr)
        {
            freeSlot = &slot;
        }
    }
    if (freeSlot != nullptr)
    {
        *freeSlot = {};
        freeSlot->used = true;
        freeSlot->handle = handle;
    }
    return freeSlot;
}

// Sends the current status_characteristic_data
static void sendStatusToClient(hci_con_handle_t client)
{
    if (isWifiClient(client))
    {
        wifiQueueStatus(client, status_characteristic_data);
        return;
    }
    NotifySlot *slot = notifySlotFor(client);
    if (slot != nullptr)
    {
        slot->statusPending = true; // a client still pending from last round just gets this newer status
    }
}

static void freeNotifySlot(hci_con_handle_t handle)
{
    for (NotifySlot &slot : notifySlots)
    {
        if (slot.used && slot.handle == handle)
        {
            slot.used = false;
        }
    }
}

// BTstack calls this once the client can take a notification: send its queued REST packet first, else its pending status
static void notifyCanSend(void *context)
{
    NotifySlot *slot = (NotifySlot *)context;
    if (!slot->used)
    {
        return;
    }
    unsigned long now = millis();
    packetMover::PacketEntry *entry = packetMover::peekNextPacket(slot->handle);
    if (entry != nullptr && now - lastRestSentMs >= REST_MIN_SPACING_MS)
    {
        memcpy(rest_characteristic_data, entry->packet.tx(), BTOAS_PACKET_SIZE);
        if (att_server_notify(slot->handle, rest_characteristic_value_handle, rest_characteristic_data, BTOAS_PACKET_SIZE) == ERROR_CODE_SUCCESS)
        {
            entry->taken = false; // on failure it stays queued and the next tick retries
            lastRestSentMs = now;
        }
    }
    else if (slot->statusPending)
    {
        if (att_server_notify(slot->handle, status_characteristic_value_handle, status_characteristic_data, BTOAS_PACKET_SIZE) == ERROR_CODE_SUCCESS)
        {
            slot->statusPending = false;
        }
    }
}

// Ask BTstack for a can-send callback for every client with something to send
static void requestPendingSends()
{
    packetMover::dropPacketsForGoneClients();
    bool restSpacingOk = millis() - lastRestSentMs >= REST_MIN_SPACING_MS;
    if (restSpacingOk)
    {
        for (packetMover::PacketEntry &entry : packetMover::packets)
        {
            if (entry.taken)
            {
                notifySlotFor(entry.con_handle); // unauthed clients get REST replies too (auth result)
            }
        }
    }
    for (NotifySlot &slot : notifySlots)
    {
        if (slot.used && (slot.statusPending || (restSpacingOk && packetMover::peekNextPacket(slot.handle) != nullptr)))
        {
            slot.request.callback = &notifyCanSend;
            slot.request.context = &slot;
            att_server_request_to_send_notification(&slot.request, slot.handle); // COMMAND_DISALLOWED just means it's already queued
        }
    }
}

// Runs every BLE_PUMP_TICK_MS on the BTstack thread; all outgoing BLE traffic happens here
static void blePumpTick(btstack_timer_source_t *timer)
{
    static int prevConnectedCount = -1;
    int connectedCount = authedClients.size();
    if (connectedCount != prevConnectedCount)
    {
        Serial.printf("connectedCount: %d\n", connectedCount);
    }
    prevConnectedCount = connectedCount;

    // BTstack thread (IDF main task, 4600 bytes) also runs runReceivedPacket; log each new low in stack headroom
    static UBaseType_t prevStackHeadroom = 0;
    UBaseType_t stackHeadroom = uxTaskGetStackHighWaterMark(NULL);
    if (stackHeadroom != prevStackHeadroom)
    {
        Serial.printf("BTstack thread stack headroom (bytes): %u\n", stackHeadroom);
        prevStackHeadroom = stackHeadroom;
    }

    checkConnectedClients();

    // A background task (e.g. sensorless levelling auto-disable) asked us to re-broadcast config.
    if (sendConfigBT)
    {
        sendConfigBT = false;
        if (authedClients.size() > 0)
        {
            ConfigValuesPacket cfgPkt = buildCurrentConfigValuesPacket();
            for (hci_con_handle_t handle : authedClients)
            {
                sendRestToClient(&cfgPkt, handle);
            }
        }
    }

    //  calculate whether or not to do stuff at a specific interval, in this case, every 1 second we want to send out a notify.
    static bool prevTime = false;
    bool timeChange = (millis() / 250) % 2; // changes from 0 to 1 every 250ms
    bool runNotifications = false;
    if (prevTime != timeChange)
    {
        runNotifications = true;
    }
    prevTime = timeChange;
    if (runNotifications && authedClients.size() > 0)
    {
        uint32_t statusBittset = 0;
        if (getCompressor()->isFrozen())
        {
            statusBittset = statusBittset | (1 << StatusPacketBittset::COMPRESSOR_FROZEN);
        }
        if (getCompressor()->isOn())
        {
            statusBittset = statusBittset | (1 << StatusPacketBittset::COMPRESSOR_STATUS_ON);
        }
        if (isVehicleOn())
        {
            statusBittset = statusBittset | (1 << StatusPacketBittset::ACC_STATUS_ON);
        }
        if (getebrakeConnected() && isEBrakeOn())
        {
            statusBittset = statusBittset | (1 << StatusPacketBittset::EBRAKE_STATUS_ON);
        }
        if (isAnyWheelActive())
        {
            statusBittset = statusBittset | (1 << StatusPacketBittset::ADJUSTMENT_IN_PROGRESS);
        }
        if (isVehicleInAStableState())
        {
            statusBittset = statusBittset | (1 << StatusPacketBittset::VEHICLE_STABLE);
        }
        if (isVehicleDefinitelyParked(false))
        {
            statusBittset = statusBittset | (1 << StatusPacketBittset::VEHICLE_PARKED);
        }
        for (int i = 0; i < 4; i++)
        {
            if (!getWheel(i)->hasBaseline())
            {
                statusBittset = statusBittset | (1 << StatusPacketBittset::BASELINE_MISSING);
                break;
            }
        }
        if (isKeepAliveTimerExpired())
        {
            statusBittset = statusBittset | (1 << StatusPacketBittset::TIMER_STATUS_EXPIRED);
        }
        if (timeChange)
        {
            statusBittset = statusBittset | (1 << StatusPacketBittset::CLOCK);
        }

        StatusPacket statusPacket(getWheel(WHEEL_FRONT_PASSENGER)->getSelectedInputValue(), getWheel(WHEEL_REAR_PASSENGER)->getSelectedInputValue(), getWheel(WHEEL_FRONT_DRIVER)->getSelectedInputValue(), getWheel(WHEEL_REAR_DRIVER)->getSelectedInputValue(), getCompressor()->getTankPressure(), statusBittset, AIPercentage, getBatteryMilliVolts());

        memcpy(status_characteristic_data, statusPacket.tx(), BTOAS_PACKET_SIZE);
        for (hci_con_handle_t handle : authedClients)
        {
            sendStatusToClient(handle);
        }
    }

    requestPendingSends();

    btstack_run_loop_set_timer(timer, BLE_PUMP_TICK_MS);
    btstack_run_loop_add_timer(timer);
}

void runReceivedPacket(hci_con_handle_t con_handle, BTOasPacket *packet)
{
    notifyKeepAlive();
    switch (packet->cmd)
    {
    case BTOasIdentifier::IDLE:
        break;
    case BTOasIdentifier::ASSIGNRECEPIENT: // ignore from server
        break;
    case BTOasIdentifier::SAVECURRENTPRESSURESTOPROFILE:
        if (((SaveCurrentPressuresToProfilePacket *)packet)->getProfileIndex() < 0 || ((SaveCurrentPressuresToProfilePacket *)packet)->getProfileIndex() >= MAX_PROFILE_COUNT)
        {
            break;
        }
        Serial.println("Calling Save Current Pressures To Profile!");
        savePressuresToProfile(((SaveCurrentPressuresToProfilePacket *)packet)->getProfileIndex(), getWheel(WHEEL_FRONT_PASSENGER)->getSelectedInputValue(), getWheel(WHEEL_REAR_PASSENGER)->getSelectedInputValue(), getWheel(WHEEL_FRONT_DRIVER)->getSelectedInputValue(), getWheel(WHEEL_REAR_DRIVER)->getSelectedInputValue());
        break;
    case BTOasIdentifier::AIRUPQUICK:
        // load profile then air up. This is the main method for air up on the controller
        Serial.println("Calling air up quick!");
        loadProfileAirUp(((AirupQuickPacket *)packet)->getProfileIndex());
        break;
    case BTOasIdentifier::BASEPROFILE:
        setbaseProfile(((BaseProfilePacket *)packet)->getProfileIndex());
        break;
    case BTOasIdentifier::DETECTPRESSURESENSORS:
        setlearnPressureSensors(true);
        setinternalReboot(true);
        break;
    case BTOasIdentifier::RAISEONPRESSURESET:
        setraiseOnPressure(((RaiseOnPressureSetPacket *)packet)->getBoolean());
        break;
    case BTOasIdentifier::REBOOT:
        setinternalReboot(true);
        Serial.println(F("Rebooting..."));
        break;
    case BTOasIdentifier::TURNOFF:
        Serial.println(F("Turning off..."));
        forceShutoff = true;
        break;
    case BTOasIdentifier::RESETAIPKT:
        clearPressureData();
        break;
    case BTOasIdentifier::CALIBRATE:
        Serial.println("Feature unfinished");
        break;
    case BTOasIdentifier::STARTWEB:
        Serial.println(F("Starting OTA..."));
        setwifiSSID(((StartwebPacket *)packet)->getSSID());
        setwifiPassword(((StartwebPacket *)packet)->getPassword());
        setotaInsecure(((StartwebPacket *)packet)->getAllowInsecure());
        setupdateMode(true);
        setinternalReboot(true);
        break;
    case BTOasIdentifier::PRESETREPORT:
    {
        if (((PresetPacket *)packet)->getProfile() < 0 || ((PresetPacket *)packet)->getProfile() >= MAX_PROFILE_COUNT)
        {
            break;
        }
        ProfileRaw p = readProfile(((PresetPacket *)packet)->getProfile());
        PresetPacket presetPacket(((PresetPacket *)packet)->getProfile(), p.pressure[WHEEL_FRONT_PASSENGER], p.pressure[WHEEL_REAR_PASSENGER], p.pressure[WHEEL_FRONT_DRIVER], p.pressure[WHEEL_REAR_DRIVER]);
        sendRestToClient(&presetPacket, con_handle);
        presetPacket.dump();

        // memcpy(rest_characteristic_data, presetPacket.tx(), BTOAS_PACKET_SIZE);
        // att_server_notify_SAFE(con_handle, rest_characteristic_value_handle, rest_characteristic_data, BTOAS_PACKET_SIZE);
        break;
    }
    case BTOasIdentifier::COMPRESSORSTATUS:
        // TODO: THIS MIGHT HAVE THREADING ISSUES BUT IDK
        getCompressor()->enableDisableOverride(((CompressorStatusPacket *)packet)->getBoolean());
        break;
    case BTOasIdentifier::GETCONFIGVALUES:
    {
        ConfigValuesPacket *recpkt = (ConfigValuesPacket *)packet;
        if (*recpkt->_setValues())
        {
            setbagMaxPressure(*recpkt->_bagMaxPressure());
            setsystemShutoffTimeM(*recpkt->_systemShutoffTimeM());
            setcompressorOnPSI(*recpkt->_compressorOnPSI());
            setcompressorOffPSI(*recpkt->_compressorOffPSI());
            setpressureSensorMax(*recpkt->_pressureSensorMax());
            setAirUpBagStretchTriggerBelowPressure(*recpkt->_AirUpBagStretchTriggerBelowPressure());
            setAirUpBagStretchPressure(*recpkt->_AirUpBagStretchPressure());
            setcompressorCrankOffset(*recpkt->_compressorCrankOffset());
            uint32_t flags = *recpkt->_configFlagsBits();
            setriseOnStart((flags & (1 << ConfigFlagsBit::CONFIG_RISE_ON_START)) != 0);
#if ENABLE_AIR_OUT_ON_SHUTOFF
            setairOutOnShutoff((flags & (1 << ConfigFlagsBit::CONFIG_AIR_OUT_ON_SHUTOFF)) != 0);
#endif
            setheightSensorMode((flags & (1 << ConfigFlagsBit::CONFIG_HEIGHT_SENSOR_MODE)) != 0);
            setsafetyMode((flags & (1 << ConfigFlagsBit::CONFIG_SAFETY_MODE)) != 0);
            setebrakeConnected((flags & (1 << ConfigFlagsBit::CONFIG_EBRAKE_CONNECTED)) != 0);
            setwifiApEnabled((flags & (1 << ConfigFlagsBit::CONFIG_WIFI_AP_ENABLED)) != 0); // task_wifi starts/stops the AP within 250 ms
            saveAuxillaryOutputPreference(*recpkt->_auxillaryOutputConfig());



            // sensorlessLevelling and maintain pressure are mutually exclusive, so if one is enabled, the other must be disabled
            bool sensorlessLeveling = (flags & (1 << ConfigFlagsBit::CONFIG_SENSORLESS_LEVELING)) != 0;
            bool maintainPressure = (flags & (1 << ConfigFlagsBit::CONFIG_MAINTAIN_PRESSURE)) != 0;
            if (maintainPressure == true && getmaintainPressure() == false) {
                // maintain pressure was just switched to enable, so we disable sensorless leveling
                sensorlessLeveling = false;
            }
            if (sensorlessLeveling == true && getsensorlessLeveling() == false) {
                // sensorless leveling was just switched to enable, so we disable maintain pressure
                maintainPressure = false;
            }
            setmaintainPressure(maintainPressure);
            setsensorlessLeveling(sensorlessLeveling);

            // if height sensor mode is enabled, we disable sensorless leveling
            if (getheightSensorMode()) {
                setsensorlessLeveling(false);
            }
        }
        ConfigValuesPacket pkt = buildCurrentConfigValuesPacket();
        if (*recpkt->_setValues())
        {
            // if we changes values, update all the connected clients
            for (hci_con_handle_t handle : authedClients)
            {
                sendRestToClient(&pkt, handle);
            }
        } else {
            // if we didn't change values, only send to the client that sent the packet (they are simply requesting the values)
            sendRestToClient(&pkt, con_handle);
        }
        //  memcpy(rest_characteristic_data, pkt.tx(), BTOAS_PACKET_SIZE);
        //  att_server_notify_SAFE(con_handle, rest_characteristic_value_handle, rest_characteristic_data, BTOAS_PACKET_SIZE);
        break;
    }
    case BTOasIdentifier::AUTHPACKET:
        if (((AuthPacket *)packet)->getBleAuthResult() == AuthResult::AUTHRESULT_UPDATEKEY)
        {
            if (((AuthPacket *)packet)->getBlePasskey() != getblePasskey())
            {
                setblePasskey(((AuthPacket *)packet)->getBlePasskey());
            }
        }
        break;
    case BTOasIdentifier::BROADCASTNAME:

        if (((BroadcastNamePacket *)packet)->getBroadcastName() != getbleName())
        {
            setbleName(((BroadcastNamePacket *)packet)->getBroadcastName());
            Serial.print("new broacast name:");
            Serial.println(getbleName());
        }
        break;
    case BTOasIdentifier::BP32PKT:
    {
        BP32CMD bp32cmd = (BP32CMD)((BP32Packet *)packet)->args16()[0].i;
        bool bp32val = ((BP32Packet *)packet)->args16()[1].i;
        switch (bp32cmd)
        {
        case BP32CMD::BP32CMD_ENABLE_NEW_CONN:
            Serial.println("Enabling new connections!");
            bp32_setAllowNewConnections(bp32val);
            break;
        case BP32CMD::BP32CMD_FORGET_DEVICES:
            Serial.println("Forgetting controllers!");
            bp32_forgetDevices();
            break;
        case BP32CMD::BP32CMD_DISCONNECT_DEVICES:
            Serial.println("disconnecting controllers!");
            bp32_disconnectControllers();
            break;
        }
    }
    break;
    case UPDATESTATUSREQUEST:
    {
        UpdateStatusRequestPacket pkt;
        byte updateResult = getupdateResult();
        switch (updateResult)
        {
        case UPDATE_STATUS::UPDATE_STATUS_FAIL_FILE_REQUEST:
            pkt.setStatus("[F] FW DL");
            break;
        case UPDATE_STATUS::UPDATE_STATUS_FAIL_GENERIC:
            pkt.setStatus("[F] Install");
            break;
        case UPDATE_STATUS::UPDATE_STATUS_FAIL_VERSION_REQUEST:
            pkt.setStatus("[F] Finding");
            break;
        case UPDATE_STATUS::UPDATE_STATUS_FAIL_WIFI_CONNECTION:
            pkt.setStatus("[F] No WiFi");
            break;
        case UPDATE_STATUS::UPDATE_STATUS_FAIL_WIFI_PASSWORD:
            pkt.setStatus("[F] Password");
            break;
        case UPDATE_STATUS::UPDATE_STATUS_FAIL_WIFI_NO_NETWORK:
            pkt.setStatus("[F] No SSID");
            break;
        case UPDATE_STATUS::UPDATE_STATUS_FAIL_CORRUPT_DOWNLOAD:
            pkt.setStatus("[F] Corrupt");
            break;
        case UPDATE_STATUS::UPDATE_STATUS_FAIL_WEAK_CONNECTION:
            pkt.setStatus("[F] Timeout");
            break;
        case UPDATE_STATUS::UPDATE_STATUS_FAIL_ROLLED_BACK:
            pkt.setStatus("[F] Rollback");
            break;
        case UPDATE_STATUS::UPDATE_STATUS_FAIL_SECURE_CONNECTION:
            pkt.setStatus("[F] Cert");
            break;
        case UPDATE_STATUS::UPDATE_STATUS_FAIL_ALREADY_UP_TO_DATE:
        case UPDATE_STATUS::UPDATE_STATUS_NONE:
        case UPDATE_STATUS::UPDATE_STATUS_SUCCESS:
            pkt.setStatus("v" EVALUATE_AND_STRINGIFY(RELEASE_VERSION));
            break;
        default:
            // This can only happen if they downgrade their firmware or a corrupted flash
            pkt.setStatus("[F] Unknown");
            break;
        }

        sendRestToClient(&pkt, con_handle);
    }
    break;
    case BTOasIdentifier::RFCOMMAND:
    {
        RfCommandPacket *rfpkt = (RfCommandPacket *)packet;
        switch (rfpkt->getCommandType())
        {
            case RfCommandType::RF_COMMAND_CHIP_CMD:
            switch (rfpkt->getChipCommandNumber())
            {
            case RfCommandChipNumber::RF_CMD_DELETE:
                Serial.println("Starting RF Delete");
                getRfReceiver()->programDelete();
                break;
            case RfCommandChipNumber::RF_CMD_LEARN_MOMENTARY:
                Serial.println("Starting RF Learn Momentary Mode");
                getRfReceiver()->programLearnMomentary();
                break;
            case RfCommandChipNumber::RF_CMD_LEARN_TOGGLE:
                Serial.println("Starting RF Learn Toggle Mode");
                getRfReceiver()->programLearnToggle();
                break;
            case RfCommandChipNumber::RF_CMD_LEARN_RADIOBUTTON:
                Serial.println("Starting RF Learn RadioButton Mode");
                getRfReceiver()->programLearnRadioButton();
                break;
            }
            break;
            case RfCommandType::RF_COMMAND_BUTTON_ASSIGN:
            {
                RfCommandButtonNumber buttonNumber = rfpkt->getButtonNumber();
                int presetNumber = rfpkt->getPresetNumber();
                Serial.print("Assigning RF Button ");
                Serial.print(buttonNumber);
                Serial.print(" to preset ");
                Serial.println(presetNumber);
                switch (buttonNumber) {
                    case RfCommandButtonNumber::RF_BUTTON_A:
                        setrfButtonAPreset(presetNumber);
                        break;
                    case RfCommandButtonNumber::RF_BUTTON_B:
                        setrfButtonBPreset(presetNumber);
                        break;
                    case RfCommandButtonNumber::RF_BUTTON_C:
                        setrfButtonCPreset(presetNumber);
                        break;
                    case RfCommandButtonNumber::RF_BUTTON_D:
                        setrfButtonDPreset(presetNumber);
                        break;
                }
            }
            break;
        }
        
    }
    break;
    case BTOasIdentifier::AUXILLARYOUTPUTCONTROL:
        getAuxillaryOutput()->onOffOverride(((AuxillaryOutputControlPacket *)packet)->getBoolean());
        break;
    case BTOasIdentifier::CALIBRATEHEIGHTSENSORS:
    {
        uint8_t calType = ((CalibrateHeightSensorsPacket *)packet)->getCalibrationType();
        for (int i = 0; i < 4; i++)
        {
            float raw = getWheel(i)->readLevelSensorRaw();
            switch (calType)
            {
            case HEIGHT_CAL_MIN:
                setheightCalMin(i, raw);
                break;
            case HEIGHT_CAL_MAX:
                setheightCalMax(i, raw);
                break;
            case HEIGHT_CAL_MIN_RIDE_HEIGHT:
                setheightCalMinRide(i, getWheel(i)->getSelectedInputValue());
                break;
            }
        }
        break;
    }
    case BTOasIdentifier::WIFIVALVECONTROL:
        if (isWifiClient(con_handle)) // BLE clients must use the VALVECONTROL characteristic
        {
            handleValveWrite(con_handle, packet->args, sizeof(uint32_t));
        }
        break;
    }
}

#endif
