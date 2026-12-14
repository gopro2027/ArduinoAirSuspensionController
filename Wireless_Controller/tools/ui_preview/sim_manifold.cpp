// Deterministic manifold model for the host UI preview. It builds real BTOas packets and decodes them
// exactly like bt/ble.cpp's notifyCallback, so the UI sees the same globals it would on hardware.
#include "sim_manifold.h"

#include <Arduino.h>
#include <BTOas.h>
#include <user_defines.h>

#include "utils/util.h"

enum SimState
{
    SIM_IDLE,
    SIM_SEARCHING,
    SIM_CONNECTED
};

static SimState state = SIM_IDLE;
static uint32_t connectAt = 0;
static uint32_t lastStatus = 0;
static uint32_t lastPhysics = 0;

static float pressure[4] = {62, 60, 63, 61}; // FP, RP, FD, RD
static float tank = 148;
static bool compressorOn = false;
static bool rampActive = false;
static float rampTarget[4];
static uint32_t bits = (1 << ACC_STATUS_ON) | (1 << EBRAKE_STATUS_ON) | (1 << VEHICLE_STABLE) | (1 << VEHICLE_PARKED);

static int presets[MAX_PROFILE_COUNT][4] = {
    {30, 30, 30, 30}, {55, 52, 55, 52}, {75, 70, 75, 70}, {95, 90, 95, 90}, {110, 105, 110, 105}};

static ConfigValuesPacket config(true, 150, 5, 110, 140, 200, 0, 0, 0, 0, 20, 30, 0,
                                 (1 << CONFIG_MAINTAIN_PRESSURE), {AUX_MODE_NONE, AUX_MODE_TIME_DECISECONDS, 1, 0});

// ------------------------------------------------- what bt/ble.cpp does with incoming notifies

static void deliverStatus(StatusPacket *status)
{
    currentPressures[WHEEL_FRONT_PASSENGER] = status->args16()[WHEEL_FRONT_PASSENGER].i;
    currentPressures[WHEEL_REAR_PASSENGER] = status->args16()[WHEEL_REAR_PASSENGER].i;
    currentPressures[WHEEL_FRONT_DRIVER] = status->args16()[WHEEL_FRONT_DRIVER].i;
    currentPressures[WHEEL_REAR_DRIVER] = status->args16()[WHEEL_REAR_DRIVER].i;
    currentPressures[_TANK_INDEX] = status->args16()[_TANK_INDEX].i;
    statusBittset = status->args32()[_STATUS_BITTSET_INDEX].i;
    if (isDriveLockActive())
        closeValves();
    AIPercentage = status->args8()[_STATUS_AI_PERCENTAGE_INDEX].i;
    manifoldBatteryMilliVolts = status->args16()[_STATUS_BATTERY_MV_INDEX].i;
}

static void deliverRest(BTOasPacket *pkt)
{
    switch (pkt->cmd)
    {
    case PRESETREPORT:
    {
        PresetPacket *profile = (PresetPacket *)pkt;
        profilePressures[profile->getProfile()][WHEEL_FRONT_PASSENGER] = profile->args16()[WHEEL_FRONT_PASSENGER].i;
        profilePressures[profile->getProfile()][WHEEL_REAR_PASSENGER] = profile->args16()[WHEEL_REAR_PASSENGER].i;
        profilePressures[profile->getProfile()][WHEEL_FRONT_DRIVER] = profile->args16()[WHEEL_FRONT_DRIVER].i;
        profilePressures[profile->getProfile()][WHEEL_REAR_DRIVER] = profile->args16()[WHEEL_REAR_DRIVER].i;
        profileUpdated = true;
        break;
    }
    case GETCONFIGVALUES:
        memcpy(util_configValues.args, pkt->args, sizeof(BTOasPacket::args));
        *util_configValues._setValues() = true;
        break;
    case UPDATESTATUSREQUEST:
        memcpy(util_statusRequestPacket.args, pkt->args, sizeof(BTOasPacket::args));
        util_statusRequestPacket._setStatus = true;
        break;
    }
}

static void reportPreset(int i)
{
    PresetPacket p(i, presets[i][0], presets[i][1], presets[i][2], presets[i][3]);
    deliverRest(&p);
}

// ------------------------------------------------- what the manifold does with outgoing packets

static void handleFromController(BTOasPacket *pkt)
{
    switch (pkt->cmd)
    {
    case AIRUPQUICK:
    case BASEPROFILE:
    {
        int i = ((ProfilePacket *)pkt)->getProfileIndex();
        if (i < 0 || i >= MAX_PROFILE_COUNT)
            break;
        for (int c = 0; c < 4; c++)
            rampTarget[c] = presets[i][c];
        rampActive = true;
        printf("[SIM] recall preset %d\n", i + 1);
        break;
    }
    case SAVECURRENTPRESSURESTOPROFILE:
    {
        int i = ((ProfilePacket *)pkt)->getProfileIndex();
        if (i < 0 || i >= MAX_PROFILE_COUNT)
            break;
        for (int c = 0; c < 4; c++)
            presets[i][c] = (int)(pressure[c] + 0.5f);
        reportPreset(i);
        printf("[SIM] saved preset %d\n", i + 1);
        break;
    }
    case PRESETREPORT: // request: the manifold answers with every preset
        for (int i = 0; i < MAX_PROFILE_COUNT; i++)
            reportPreset(i);
        break;
    case GETCONFIGVALUES:
    {
        ConfigValuesPacket *c = (ConfigValuesPacket *)pkt;
        if (*c->_setValues())
            memcpy(config.args, c->args, sizeof(config.args));
        *config._setValues() = true;
        deliverRest(&config);
        break;
    }
    case UPDATESTATUSREQUEST:
    {
        UpdateStatusRequestPacket reply(String("vDEVELOPMENT")); // what a dev manifold reports (OASMan_ESP32 ble.cpp)
        deliverRest(&reply);
        break;
    }
    case COMPRESSORSTATUS:
        compressorOn = ((BooleanPacket *)pkt)->getBoolean();
        break;
    default:
        printf("[SIM] controller sent cmd %u (ignored)\n", pkt->cmd);
        break;
    }
}

// ------------------------------------------------- physics

static void physics(float dt)
{
    const unsigned int valves = getValveControlValue();
    bool adjusting = false;
    for (int c = 0; c < 4; c++)
    {
        const bool in = valves & (1u << (c * 2));      // SOLENOID_INDEX: corner c IN = 2c
        const bool out = valves & (1u << (c * 2 + 1)); //                  corner c OUT = 2c+1
        if (in && tank > pressure[c])
        {
            pressure[c] += 18 * dt;
            tank -= 4 * dt;
        }
        if (out)
            pressure[c] -= 22 * dt;
        if (rampActive)
        {
            float d = rampTarget[c] - pressure[c];
            float step = 20 * dt;
            if (fabsf(d) > 0.5f)
            {
                pressure[c] += d > 0 ? fminf(step, d) : fmaxf(-step, d);
                if (d > 0)
                    tank -= 3 * dt;
                adjusting = true;
            }
        }
        pressure[c] = fminf(fmaxf(pressure[c], 0), (float)MAX_PRESSURE_SAFETY);
    }
    if (rampActive && !adjusting)
        rampActive = false;

    const uint8_t onPsi = *config._compressorOnPSI(), offPsi = *config._compressorOffPSI();
    if (tank < onPsi)
        compressorOn = true;
    if (tank >= offPsi)
        compressorOn = false;
    if (compressorOn)
        tank += 2.5f * dt;
    tank = fminf(fmaxf(tank, 0), (float)MAX_PRESSURE_SAFETY);

    bits = adjusting ? bits | (1 << ADJUSTMENT_IN_PROGRESS) : bits & ~(1u << ADJUSTMENT_IN_PROGRESS);
    bits = compressorOn ? bits | (1 << COMPRESSOR_STATUS_ON) : bits & ~(1u << COMPRESSOR_STATUS_ON);
}

bool isConnectedToManifold() { return state == SIM_CONNECTED; } // bt/ble.cpp

void simSetStatusBit(int bit, bool on)
{
    bits = on ? bits | (1u << bit) : bits & ~(1u << bit);
}

void simSetSafetyMode()
{
    *config._configFlagsBits() |= (1 << CONFIG_SAFETY_MODE);
    deliverRest(&config);
}

void simSetup()
{
    state = SIM_SEARCHING;
    connectAt = millis() + 1000;
    showDialog("Searching for manifold...", lv_color_hex(0xFFFF00), 30000); // same as ble.cpp scan()
}

void simStep(uint32_t now)
{
    if (state == SIM_SEARCHING && now >= connectAt)
    {
        state = SIM_CONNECTED;
        lastStatus = lastPhysics = now;
        showDialog("Connected to manifold", lv_color_hex(0x22bb33));
        onBLEConnectionCompleted();
    }
    if (state != SIM_CONNECTED)
        return;

    BTOasPacket pkt; // one per step, like ble_loop()
    if (getBTRestPacketToSend(&pkt))
        handleFromController(&pkt);

    physics((now - lastPhysics) / 1000.0f);
    lastPhysics = now;

    if (now - lastStatus >= 100)
    {
        lastStatus = now;
        StatusPacket s(pressure[0], pressure[1], pressure[2], pressure[3], tank, bits, 64, 12650);
        deliverStatus(&s);
    }
}
