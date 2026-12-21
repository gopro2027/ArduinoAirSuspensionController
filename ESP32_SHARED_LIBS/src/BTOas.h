// This definition includes all the functions to create packets

// NOTICE: If this file is renamed/moved/or other imports added... please be mindfull of how it will affect the Wireless_Controller project

#ifndef BTOas_h
#define BTOas_h
#include <Arduino.h>
#include <string>

#include "user_defines.h"

enum BTOasIdentifier
{
    IDLE = 0,
    STATUSREPORT = 1,
    AIRSM = 4,
    AIRUPQUICK = 7,
    BASEPROFILE = 8,
    RAISEONPRESSURESET = 11,
    REBOOT = 12,
    CALIBRATE = 13,
    STARTWEB = 14,
    ASSIGNRECEPIENT = 15,
    // 16 retired (formerly MessagePacket); do not reuse
    SAVECURRENTPRESSURESTOPROFILE = 17,
    PRESETREPORT = 18,
    GETCONFIGVALUES = 21,
    AUTHPACKET = 22,
    COMPRESSORSTATUS = 24,
    TURNOFF = 25,
    DETECTPRESSURESENSORS = 27,
    RESETAIPKT = 29,
    BP32PKT = 30,
    BROADCASTNAME = 35,
    UPDATESTATUSREQUEST = 36,
    RFCOMMAND = 37,
    AUXILLARYOUTPUTCONTROL = 38,
    CALIBRATEHEIGHTSENSORS = 39
};

enum StatusPacketBittset
{
    COMPRESSOR_FROZEN,
    COMPRESSOR_STATUS_ON,
    ACC_STATUS_ON,
    TIMER_STATUS_EXPIRED, // not really used
    CLOCK,                // not really used
    EBRAKE_STATUS_ON,
    ADJUSTMENT_IN_PROGRESS, // isAnyWheelActive() on the manifold: a corner is actively filling/dumping to a target
    VEHICLE_STABLE,         // isVehicleInAStableState() on the manifold
    VEHICLE_PARKED,         // isVehicleDefinitelyParked(false) on the manifold
    BASELINE_MISSING        // at least one corner has slBaselineCaptured == false (no maintain target until it settles)
};

// User-config flags carried in ConfigValuesPacket (not live status). Single bit / on off config variables can go in here instead of getting a full byte of data
enum ConfigFlagsBit
{
    CONFIG_MAINTAIN_PRESSURE = 0,
    CONFIG_RISE_ON_START = 1,
    CONFIG_AIR_OUT_ON_SHUTOFF = 2,
    CONFIG_HEIGHT_SENSOR_MODE = 3,
    CONFIG_SAFETY_MODE = 4,
    CONFIG_AI_STATUS_ENABLED = 5, // retired: manifold/controller no longer use it; bit reserved (mobile app may still read it). Do not reuse.
    CONFIG_SENSORLESS_LEVELING = 6,
    CONFIG_EBRAKE_CONNECTED = 7, // off = ebrake wire not plugged in, manifold ignores the ebrake input
    CONFIG_WIFI_AP_ENABLED = 8   // manifold runs the open Wi-Fi AP + TCP server (PSP client); off by default
};

// Wi-Fi transport: fixed frames of 1 channel byte + one BTOasPacket, mirrored in PSP_Firmware/src/core/oas_protocol.h
#define OAS_WIFI_TCP_PORT 7272
enum OasWifiChannel : uint8_t
{
    OAS_WIFI_CHANNEL_REST = 0,         // both directions, payload is a BTOasPacket
    OAS_WIFI_CHANNEL_STATUS = 1,       // manifold -> client, StatusPacket
    OAS_WIFI_CHANNEL_VALVECONTROL = 2, // client -> manifold, first 4 bytes = little-endian valve bitset
    OAS_WIFI_CHANNEL_PING = 3          // client -> manifold heartbeat, consumed by the transport (does not feed keep-alive)
};

enum AuthResult
{
    AUTHRESULT_WAITING,
    AUTHRESULT_SUCCESS,
    AUTHRESULT_FAIL,
    AUTHRESULT_UPDATEKEY
};

enum AuxillaryOutputMode : uint8_t
{
    AUX_MODE_NONE,
    AUX_MODE_STARTUP_TIMED,
    AUX_MODE_SHUTDOWN_TIMED,
};

enum AuxillaryOutputModeTimeUnit : uint8_t
{
    AUX_MODE_TIME_DECISECONDS,
    AUX_MODE_TIME_SECONDS,
    AUX_MODE_TIME_MINUTES,
    AUX_MODE_TIME_HOURS
};

struct AuxillaryOutputModePayload
{
    AuxillaryOutputMode mode;
    AuxillaryOutputModeTimeUnit timeUnit;
    uint8_t time;
    uint8_t interval;
};
static_assert(sizeof(AuxillaryOutputModePayload) == 4,
              "AuxillaryOutputModePayload must pack into 32 bits");

enum RfCommandType
{
    RF_COMMAND_CHIP_CMD = 1,
    RF_COMMAND_BUTTON_ASSIGN = 2
};

enum RfCommandChipNumber
{
    RF_CMD_DELETE = 1,
    RF_CMD_LEARN_MOMENTARY = 2,
    RF_CMD_LEARN_TOGGLE = 3,
    RF_CMD_LEARN_RADIOBUTTON = 4
};

enum RfCommandButtonNumber
{
    RF_BUTTON_A = 1,
    RF_BUTTON_B = 2,
    RF_BUTTON_C = 3,
    RF_BUTTON_D = 4
};


enum BP32CMD
{
    BP32CMD_ENABLE_NEW_CONN,
    BP32CMD_FORGET_DEVICES,
    BP32CMD_DISCONNECT_DEVICES
};

// Which per-wheel height calibration point CalibrateHeightSensorsPacket should capture.
enum HeightCalibrationType : uint8_t
{
    HEIGHT_CAL_MIN = 0,             // lowest the vehicle physically goes
    HEIGHT_CAL_MAX = 1,             // highest the vehicle physically goes
    HEIGHT_CAL_MIN_RIDE_HEIGHT = 2  // lowest ride height allowed during normal use
};

union BTOasValue32
{
    uint32_t i;
    float f;
};

union BTOasValue16
{
    uint16_t i;
};

union BTOasValue8
{
    uint8_t i;
};

// NOTE: Default max for BLE is 23 bytes. We can do some compression if we need in the future but for now this uses 20 total (5 x 32 bits)
// I have set it to max, 517, but not guaranteed all devices will negotiate that mutex fully.
struct BTOasPacket
{
    uint16_t cmd; // BTOasIdentifier
    uint8_t sender;
    uint8_t recipient;
    uint8_t args[100]; // 6/22/2025 - originally 16. Currently the code base only supports 1 defualt args size. Right now StartwebPacket uses 100 bytes, all the rest fit into the default MTU but not guaranteeing it will stay that way in the future. MTU set to 517 if negotiated properly from both sides.

    uint8_t *tx();
    BTOasValue8 *args8();
    BTOasValue16 *args16();
    BTOasValue32 *args32();

    void dump();

    BTOasPacket();
};

#define BTOAS_PACKET_SIZE sizeof(BTOasPacket)
#define OAS_WIFI_FRAME_SIZE (1 + BTOAS_PACKET_SIZE) // OasWifiChannel byte + packet

// StatusPacket layout. Pressures use args16 slots WHEEL_* (0-3) and _TANK_INDEX (4), arg bytes 0-9
#define _STATUS_AI_PERCENTAGE_INDEX 10 // args8 slot (arg byte 10) for AI percentage
#define _STATUS_RESERVED_INDEX 11      // args8 slot (arg byte 11), reserved, formerly AIReadyBittset
#define _STATUS_BITTSET_INDEX 3        // args32 slot (arg bytes 12-15) for the StatusPacketBittset flags
#define _STATUS_BATTERY_MV_INDEX 8 // args16 slot (arg bytes 16-17) for manifold battery mV, 0 = no reading (older manifolds always send 0)

// Outgoing packets
struct StatusPacket : BTOasPacket
{
    StatusPacket(float WHEEL_FRONT_PASSENGER_PRESSURE, float WHEEL_REAR_PASSENGER_PRESSURE, float WHEEL_FRONT_DRIVER_PRESSURE, float WHEEL_REAR_DRIVER_PRESSURE, float TANK_PRESSURE, uint32_t bittset, uint8_t AIPercentage, uint16_t batteryMilliVolts);
};

struct PresetPacket : BTOasPacket
{
    PresetPacket(int profileIndex, float WHEEL_FRONT_PASSENGER_PRESSURE, float WHEEL_REAR_PASSENGER_PRESSURE, float WHEEL_FRONT_DRIVER_PRESSURE, float WHEEL_REAR_DRIVER_PRESSURE);
    int getProfile();
};

struct AssignRecipientPacket : BTOasPacket
{
    AssignRecipientPacket(int assignmentNumber);
};

struct IdlePacket : BTOasPacket
{
    IdlePacket();
};

// Incoming packets
struct DetectPressureSensorsPacket : BTOasPacket
{
    DetectPressureSensorsPacket();
};
struct CalibratePacket : BTOasPacket
{
    CalibratePacket();
};
struct ProfilePacket : BTOasPacket
{
    int getProfileIndex();
};
struct BooleanPacket : BTOasPacket
{
    bool getBoolean();
};
struct SaveCurrentPressuresToProfilePacket : ProfilePacket
{
    SaveCurrentPressuresToProfilePacket(int profileIndex);
};
struct AirupQuickPacket : ProfilePacket
{
    AirupQuickPacket(int profileIndex);
};
struct BaseProfilePacket : ProfilePacket
{
    BaseProfilePacket(int profileIndex);
};
// TODO: This is just straight up not used by the controller currently. It's related to the og pressure preset code, where you manually set the values when we only had rest based communication on the original bluetooth (not ble). We really need to remove all of the unused functionality from that.
struct RaiseOnPressureSetPacket : BooleanPacket
{
    RaiseOnPressureSetPacket(bool enable);
};
// This is a 1 way packet, to manually enable/disable the compressor from the controller. The reason this has to stay as a packet is because the manifold can 'override' this value on it's own, eg when pressure reaches max, so this cannot simply live in the config values bittset.
// It is better to think of this as a 'request on' and 'request off' instead of 'setting status' directly.
struct CompressorStatusPacket : BooleanPacket
{
    CompressorStatusPacket(bool enable);
};
struct RebootPacket : BTOasPacket
{
    RebootPacket();
};
struct TurnOffPacket : BTOasPacket
{
    TurnOffPacket();
};
struct ResetAIPacket : BTOasPacket
{
    ResetAIPacket();
};
#define WIFI_SSID_MAX_LEN 32     // 802.11 SSID limit
#define WIFI_PASSWORD_MAX_LEN 64 // WPA passphrase is 8-63 chars; 64 = raw hex PSK
// StartwebPacket args: SSID + NUL, password + NUL, then the insecure flag; was a 50/50 split
#define STARTWEB_PASSWORD_INDEX (WIFI_SSID_MAX_LEN + 1)                                    // 33
#define STARTWEB_INSECURE_FLAG_INDEX (STARTWEB_PASSWORD_INDEX + WIFI_PASSWORD_MAX_LEN + 1) // 98; 1 = allow a one-time insecure HTTP update (was 49)
struct StartwebPacket : BTOasPacket
{
    StartwebPacket(String ssid, String password);
    String getSSID();
    String getPassword();
    void setAllowInsecure(bool allow);
    bool getAllowInsecure();
};
struct ConfigValuesPacket : BTOasPacket
{
    ConfigValuesPacket(bool setValues, uint8_t bagMaxPressure, uint32_t systemShutoffTimeM, uint8_t compressorOnPSI, uint8_t compressorOffPSI, uint16_t pressureSensorMax, uint8_t rfButtonA, uint8_t rfButtonB, uint8_t rfButtonC, uint8_t rfButtonD, uint8_t AirUpBagStretchTriggerBelowPressure, uint8_t AirUpBagStretchPressure, uint8_t compressorCrankOffset, uint32_t configFlagsBits, AuxillaryOutputModePayload auxillaryOutputConfig);
    bool *_setValues();
    uint8_t *_bagMaxPressure();
    uint32_t *_systemShutoffTimeM();
    uint8_t *_compressorOnPSI();
    uint8_t *_compressorOffPSI();
    uint16_t *_pressureSensorMax();
    uint8_t *_rfButtonA(); // these rf buttons are special because we only send them with this packet (send from manifold to controller), we do not save them upon receiving them. We use RfCommandPacket to set them. It made more sense to me to just have them here instead of creating another packet for sending them from the manifold to the controller on connect. And I decided to not move the other values here because they are commands not necessarily config data being set. So essentially the other function is how we send/set the commands, and this function is how we grab the values
    uint8_t *_rfButtonB();
    uint8_t *_rfButtonC();
    uint8_t *_rfButtonD();
    uint8_t *_AirUpBagStretchTriggerBelowPressure();
    uint8_t *_AirUpBagStretchPressure();
    uint8_t *_compressorCrankOffset(); // seconds to hold the compressor off after power up / accessory power
    uint32_t *_configFlagsBits();
    AuxillaryOutputModePayload *_auxillaryOutputConfig();
};

struct AuthPacket : BTOasPacket
{
    AuthPacket(uint32_t blePasskey, AuthResult authResult);
    uint32_t getBlePasskey();
    AuthResult getBleAuthResult();
    void setBleAuthResult(AuthResult ar);
};

struct BP32Packet : BTOasPacket
{
    BP32Packet(BP32CMD bp32Cmd, bool value);
};
struct BroadcastNamePacket : BTOasPacket
{
    BroadcastNamePacket(String bleBroadcast);
    String getBroadcastName();
};

struct UpdateStatusRequestPacket : BTOasPacket
{
    bool _setStatus;
    UpdateStatusRequestPacket();
    UpdateStatusRequestPacket(String status);
    String getStatus();
    void setStatus(String status);
};

struct RfCommandPacket : BTOasPacket
{
    RfCommandPacket(RfCommandType commandType, int commandValueOne, int commandValueTwo);
    RfCommandType getCommandType();
    RfCommandChipNumber getChipCommandNumber();
    RfCommandButtonNumber getButtonNumber();
    int getPresetNumber();
};

struct AuxillaryOutputControlPacket : BooleanPacket
{
    AuxillaryOutputControlPacket(bool on);
};

struct CalibrateHeightSensorsPacket : BTOasPacket
{
    CalibrateHeightSensorsPacket(uint8_t calibrationType);
    uint8_t getCalibrationType();
};

#endif