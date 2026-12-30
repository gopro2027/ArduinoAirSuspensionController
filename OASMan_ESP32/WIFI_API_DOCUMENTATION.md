# OAS-Man Wi-Fi API: building a client that connects through the manifold's access point

This guide is for anyone (person or AI agent) writing a new client for an OAS-Man manifold over Wi-Fi, such as the PSP app in `PSP_Firmware/`. It is self-contained: everything needed to connect, authenticate, read live status, run presets, hold valves and change settings is here, with byte offsets.

> Written with AI help from the firmware source. If anything here disagrees with the code, the code wins: `ESP32_SHARED_LIBS/src/BTOas.h` (packets), `OASMan_ESP32/src/wifi/wifi_server.cpp` (Wi-Fi transport), `OASMan_ESP32/src/bluetooth/ble.cpp` (`handleRestWrite`, `handleValveWrite`, `runReceivedPacket`).

**This controls the suspension of a real, possibly moving, occupied vehicle.** Read [Manual valve control](#8-manual-valve-control) and [Client checklist](#12-client-checklist) before you send anything that moves air.

---

## 1. Quick facts

| Item | Value |
|---|---|
| Network | open 2.4 GHz access point, no Wi-Fi password, channel 1, 802.11b/g only |
| SSID | the manifold's BLE name (default `OASMan`, max 8 characters) |
| Manifold address | `192.168.4.1`, netmask `255.255.255.0`; clients get an address by DHCP |
| Internet | none; no DNS, mDNS, HTTP or UDP services |
| Wi-Fi stations | at most 2 at once |
| TCP port | `7272` |
| TCP clients | at most 2 at once; a 3rd connection is reset immediately |
| Data unit | one 104-byte `BTOasPacket`, in both directions, with nothing around it |
| Byte order | little-endian everywhere |
| Authentication | `AuthPacket` with the manifold's 6-digit passkey within 5 s of connecting; one try per connection |
| Heartbeat | send a packet at least every 1 s, and every 250 ms while holding a valve |
| Server drops you after | 3 s without a complete packet, or 1 s while holding a valve |
| Live status | pushed every 250 ms once authenticated |

The Wi-Fi API carries exactly the same packets as the manifold's Bluetooth LE API (`BLE_API_DOCUMENTATION.md`). Only the transport differs, plus one command: manual valve control has its own `cmd` here because TCP has no separate characteristic for it ([section 8](#8-manual-valve-control)).

---

## 2. Before connecting: turning the AP on

The access point is **off by default**. A client cannot switch it on over Wi-Fi. The owner turns it on once and the setting persists across reboots:

- Wireless controller: **Settings > Basic settings > WiFi Access Point**
- Mobile app: setup page, **WiFi Access Point** switch
- Any BLE client: set config flag bit 8 (`CONFIG_WIFI_AP_ENABLED`, see [section 9](#9-reading-and-changing-settings))

The AP starts within about 250 ms of the setting being turned on.

After a crash or watchdog reset the manifold does **not** restart the AP on its own. The owner has to toggle the setting off and on. A normal power cycle starts it as usual.

Your client needs two things from the user: the **SSID** (the manifold's name) and the **passkey**. The passkey is the same 6-digit number the controller and mobile app use (`BLE_PASSKEY` in `user_defines.h` at build time, default `202777`, which builders are told to change). Store both; ask again only if authentication fails.

### Security model

- The network is open and the traffic is **not encrypted**. Anyone in radio range can join and can read the passkey when a client authenticates.
- The passkey `AuthPacket` is the only gate. A connection that fails it is closed, so each TCP connection gets one guess.
- Tell users to leave the AP off when they aren't using it.

---

## 3. Connecting

1. Join the open network named after the manifold and get an address by DHCP.
2. Open a TCP connection to `192.168.4.1:7272`. Use a connect timeout of about 3 s.
3. Turn on `TCP_NODELAY` so packets go out immediately.
4. Send the `AuthPacket` straight away (see [section 5](#5-session-lifecycle)).

Network notes:

- The DHCP lease names `192.168.4.1` as the default gateway, but there is no internet behind it. A device that also needs internet (a phone, a laptop) may stall its other traffic while joined. On Android, binding the socket to the Wi-Fi `Network` (`Network.bindSocket()` or `ConnectivityManager.bindProcessToNetwork()`) keeps the manifold traffic on Wi-Fi. This is general platform behaviour, not something tested against OAS-Man.
- There is no discovery. The address is always `192.168.4.1`.
- Both Wi-Fi and Bluetooth share one radio on the manifold. Round trips of 10-15 ms are typical, with occasional spikes of tens of milliseconds.

---

## 4. Packet format

The TCP stream is a sequence of `BTOasPacket`s, back to back, in both directions. Each one is exactly **104 bytes**:

| Packet offset | Size | Field | Notes |
|---|---|---|---|
| 0 | 2 | `cmd` | `uint16` command id (`BTOasIdentifier`); says what the packet is |
| 2 | 1 | `sender` | unused, send 0 |
| 3 | 1 | `recipient` | unused, send 0 |
| 4 | 100 | `args` | command arguments, zero-padded |

```c
struct BTOasPacket {      // 104 bytes, little-endian, no padding
    uint16_t cmd;
    uint8_t  sender;      // 0
    uint8_t  recipient;   // 0
    uint8_t  args[100];
};
```

**Args offset N is packet offset 4 + N.** The firmware reads `args` three ways, and this guide uses the same names:

- `args8[i]` = byte `i`
- `args16[i]` = `uint16` at bytes `2i`..`2i+1`
- `args32[i]` = `uint32` at bytes `4i`..`4i+3`

### Telling packets apart

`cmd` is the only thing that says what a packet is:

| `cmd` | Direction | Meaning |
|---|---|---|
| 0 (`IDLE`) | client to manifold | heartbeat ("ping"): 104 zero bytes. The manifold never replies |
| 1 (`STATUSREPORT`) | manifold to client | live status, every 250 ms ([section 6](#6-live-status-cmd-1)) |
| 40 (`WIFIVALVECONTROL`) | client to manifold | manual valve control, **Wi-Fi only** ([section 8](#8-manual-valve-control)) |
| anything else | both | commands, and the replies to them ([section 7](#7-commands)) |

### Rules

- Always send whole 104-byte packets with unused bytes zeroed.
- TCP is a byte stream. One `recv()` can return part of a packet or several packets. Append to a buffer and cut it every 104 bytes.
- There is no sync marker. If you ever lose the packet boundary (for example after a partial write), close the socket and reconnect.
- Unknown `cmd` values are ignored without a reply.

---

## 5. Session lifecycle

```
DISCONNECTED -> JOIN WI-FI -> TCP CONNECT -> AUTHENTICATING -> READY
      ^                                           |              |
      +---------- wait 1-3 s, retry --------------+--------------+  (socket closed / no status for 2 s)
```

### Authenticate (`AUTHPACKET`, cmd 22)

Send within 5 s of connecting:

| Args offset | Type | Value |
|---|---|---|
| 0 | `uint32` | passkey, e.g. `202777` |
| 4 | `uint32` | `0` (`AUTHRESULT_WAITING`) |

Example packet for passkey 202777 (`0x00031819`):

```
16 00  00  00  19 18 03 00  00 00 00 00  ...92 zero bytes
cmd=22 snd rcp passkey      WAITING
```

The reply also has `cmd` 22. It echoes the passkey, and `args32[1]` (packet offset 8) holds the result:

| Value | Name | Meaning |
|---|---|---|
| 1 | `AUTHRESULT_SUCCESS` | authenticated; status starts within 250 ms |
| 2 | `AUTHRESULT_FAIL` | wrong passkey; the manifold resets the connection within about 1 s |

Rules:

- Wait for `SUCCESS` before sending anything else. Commands and valve packets from an unauthenticated connection are ignored.
- On `FAIL`, don't retry automatically with the same passkey. Ask the user for it again.
- If no reply arrives within about 4 s, close and reconnect. A connection that hasn't authenticated after 5 s is reset by the manifold.
- Send the `AuthPacket` **once** per connection. Sending it again with a wrong passkey gets an authenticated connection kicked.
- Never send `cmd` 22 with result `3` (`AUTHRESULT_UPDATEKEY`) unless you mean to **change the manifold's passkey** to the value in `args32[0]`. That changes it for the controller and the app too.

### Heartbeat

- Send a packet at least every **1 s**. A ping (`IDLE`, 104 zero bytes) is enough; any complete packet counts.
- While the last `WIFIVALVECONTROL` packet you sent was non-zero, send one at least every **250 ms**.
- The manifold drops a connection after **3 s** without a complete packet, or **1 s** while it is holding a valve. Dropping closes every valve opened through the bitset.
- Status is only pushed to a connection that has sent something in the last 1.5 s. If you stop pinging, status stops too.
- `IDLE` does **not** count as user activity. Every other command from an authenticated connection does, including `WIFIVALVECONTROL`: it resets the manifold's system-shutoff timer, the same as pressing a button on the controller. Don't send other commands on a timer. Use `IDLE` for the heartbeat.

### Detecting a lost link

- Treat the link as lost when the socket closes, or when no status packet has arrived for about **2 s** (the PSP app uses 2 s; BLE clients use 5 s).
- On loss: forget any valve state, show the user, and reconnect.
- Only 2 TCP slots exist, and an old connection keeps its slot until the manifold's 3 s silence timeout. A reconnect right after a Wi-Fi blip can therefore be reset. Retry after 1-3 s.
- If the manifold reboots, the AP disappears and comes back once the manifold has finished booting (when the setting is on). Rejoin the network before reconnecting.

---

## 6. Live status (cmd 1)

Pushed every 250 ms to every authenticated connection, newest wins (a client that falls behind gets the latest one, not a backlog). `cmd` is 1 (`STATUSREPORT`).

| Args offset | Packet offset | Type | Field |
|---|---|---|---|
| 0 | 4 | `uint16` | front passenger (FP) |
| 2 | 6 | `uint16` | rear passenger (RP) |
| 4 | 8 | `uint16` | front driver (FD) |
| 6 | 10 | `uint16` | rear driver (RD) |
| 8 | 12 | `uint16` | tank pressure, PSI |
| 10 | 14 | `uint8` | AI learning progress, 0-100 % |
| 11 | 15 | `uint8` | reserved, always 0 |
| 12 | 16 | `uint32` | status flags (table below) |
| 16 | 20 | `uint16` | manifold supply voltage in mV; 0 = no reading |

Corner values are whole PSI. When the manifold is in height-sensor mode (config flag bit 3), the four corner values are height readings (roughly 0-100) instead; the tank stays in PSI. Corner order is always **FP, RP, FD, RD**.

### Status flags (`args32[3]`)

| Bit | Name | Meaning |
|---|---|---|
| 0 | `COMPRESSOR_FROZEN` | compressor locked out |
| 1 | `COMPRESSOR_STATUS_ON` | compressor running |
| 2 | `ACC_STATUS_ON` | vehicle accessory power on |
| 3 | `TIMER_STATUS_EXPIRED` | system-shutoff timer expired |
| 4 | `CLOCK` | flips on every status packet |
| 5 | `EBRAKE_STATUS_ON` | e-brake on (only when an e-brake wire is configured) |
| 6 | `ADJUSTMENT_IN_PROGRESS` | a corner is filling or dumping toward a target (preset running) |
| 7 | `VEHICLE_STABLE` | stable enough to adjust |
| 8 | `VEHICLE_PARKED` | car off or e-brake on for a few seconds |
| 9 | `BASELINE_MISSING` | a corner has no maintain-pressure target yet |

Ignore bits you don't know. New firmware may add more.

### Example

```
01 00  00 00  50 00 52 00 4F 00 51 00 96 00  64  00  84 01 00 00  38 31  ...82 zero bytes
cmd=1  s  r   FP=80 RP=82 FD=79 RD=81 T=150  AI  rs  flags=0x184  12600 mV
```

Flags `0x184` = bits 2, 7, 8: accessory on, stable, parked.

---

## 7. Commands

General rules:

- Fill `cmd` and the args listed; leave everything else zero.
- Only some commands reply. Replies arrive in between status packets. There are no request ids: match a reply by its `cmd` (and the profile index for presets).
- A `GETCONFIGVALUES` packet can arrive **unprompted** at any time: when any client changes a setting, or when the manifold changes one itself. Always handle it.
- Each connection has a reply queue of 10. Keep fewer than 10 requests waiting for replies, or later replies are dropped.
- **Profiles** (presets) are indices **0-4**. The controller shows them as presets 1-5. Commands with any other index are ignored without a reply. Older firmware didn't check, so never send one.

### `PRESETREPORT` (cmd 18): read a preset

Request:

| Args offset | Type | Value |
|---|---|---|
| 8 | `uint16` | profile index 0-4 (this is `args16[4]`, **not** offset 0); any other index gets no reply |

Reply, `cmd` 18:

| Args offset | Type | Field |
|---|---|---|
| 0, 2, 4, 6 | `uint16` | FP, RP, FD, RD targets (same units as status corners) |
| 8 | `uint16` | profile index |

Example request for profile 2: `12 00 00 00` + 8 zero bytes + `02 00` + 90 zero bytes.

### `AIRUPQUICK` (cmd 7): go to a preset

| Args offset | Type | Value |
|---|---|---|
| 0 | `uint32` | profile index 0-4 |

No reply. The manifold fills or dumps each corner to the preset's targets. Watch status bit 6 (`ADJUSTMENT_IN_PROGRESS`) and the corner values to show progress. A corner whose target is above the configured `bagMaxPressure` is skipped. This is the main way to move the car: prefer it over manual valve control.

### `SAVECURRENTPRESSURESTOPROFILE` (cmd 17): save current values as a preset

| Args offset | Type | Value |
|---|---|---|
| 0 | `uint32` | profile index 0-4 |

No reply. Stores the four current corner values into that profile. Re-read it with `PRESETREPORT` to confirm.

### `GETCONFIGVALUES` (cmd 21): read or write settings

See [section 9](#9-reading-and-changing-settings).

### `UPDATESTATUSREQUEST` (cmd 36): firmware version

Request: no args. Reply `cmd` 36 with a NUL-terminated ASCII string in `args`: `v<version>` normally, or `[F] ...` describing the last failed firmware update (for example `[F] No WiFi`).

### `COMPRESSORSTATUS` (cmd 24): request the compressor on or off

| Args offset | Type | Value |
|---|---|---|
| 0 | `uint32` | 1 = request on, 0 = request off |

No reply. It is a request: the manifold can still override it (for example at its pressure limit). Read the real state from status bit 1.

### Other commands

Most remote apps don't need these. The ones marked ⚠ are disruptive: hide them behind a confirmation, or leave them out.

| cmd | Name | Args | Effect |
|---|---|---|---|
| 0 | `IDLE` | none | heartbeat; does nothing else |
| 8 | `BASEPROFILE` | `args32[0]` profile index | sets the base profile |
| 12 | ⚠ `REBOOT` | none | reboots the manifold; you lose the connection |
| 13 | `CALIBRATE` | none | unfinished, does nothing |
| 14 | ⚠ `STARTWEB` | SSID at args 0-32, password at args 33-97 (both NUL-terminated), `args8[98]` = 1 to allow insecure HTTP | reboots into firmware-update mode using that Wi-Fi network |
| 25 | ⚠ `TURNOFF` | none | shuts the system down |
| 27 | ⚠ `DETECTPRESSURESENSORS` | none | re-detects pressure sensors, then reboots |
| 29 | ⚠ `RESETAIPKT` | none | erases the learned valve-timing data |
| 30 | `BP32PKT` | `args16[0]` = 0 allow new gamepads / 1 forget all gamepads ⚠ / 2 disconnect gamepads; `args16[1]` = on/off for 0 | gamepad management |
| 35 | `BROADCASTNAME` | name, max 8 chars, NUL-terminated at args 0 | renames the manifold; the SSID changes the next time the AP starts |
| 37 | `RFCOMMAND` | `args32[0]` type, `args32[1]`, `args32[2]` (see BLE doc) | RF remote learning and button assignment |
| 38 | `AUXILLARYOUTPUTCONTROL` | `args32[0]` 1 = on, 0 = off | switches the auxiliary output |
| 39 | ⚠ `CALIBRATEHEIGHTSENSORS` | `args32[0]` 0 = min, 1 = max, 2 = min ride height | stores a height-sensor calibration point for all four corners |
| 40 | `WIFIVALVECONTROL` | `args32[0]` valve bitset | opens and closes valves directly; read [section 8](#8-manual-valve-control) first |

Any `cmd` not listed is ignored.

---

## 8. Manual valve control

Use `WIFIVALVECONTROL` (cmd 40).

> **Wi-Fi only.** This command exists because TCP has no equivalent of BLE's VALVECONTROL characteristic. The manifold ignores it over BLE. BLE clients must write the bitset to the VALVECONTROL characteristic instead (`BLE_API_DOCUMENTATION.md`).

The manifold has 8 solenoid valves, two per corner. Each bit of a 32-bit bitset is one valve; only bits 0-7 are used.

| Bit | Valve | | Bit | Valve |
|---|---|---|---|---|
| 0 | FP fill (in) | | 1 | FP dump (out) |
| 2 | RP fill | | 3 | RP dump |
| 4 | FD fill | | 5 | FD dump |
| 6 | RD fill | | 7 | RD dump |

With corners numbered FP=0, RP=1, FD=2, RD=3: fill bit = `2 * corner`, dump bit = `2 * corner + 1`.

| Args offset | Type | Value |
|---|---|---|
| 0 | `uint32` | valve bitset |

No reply. For example "FP fill open" is `28 00 00 00 01 00 00 00` + 96 zero bytes, and "all closed" is `28 00 00 00` + 100 zero bytes (`0x28` = 40).

### How the manifold applies it

- The bitset is a **level, not an edge**: bit set = valve open, bit clear = valve closed. The manifold opens and closes valves to match the newest packet.
- There is **one bitset shared by every client** (BLE and Wi-Fi). The last write from any client sets all 8 valves, so your `0` also closes valves another client opened.
- When **any** client disconnects or is dropped, every valve opened through the bitset closes.
- Manual valves are **raw**. The manifold does not stop a fill at `bagMaxPressure` and does not check the tank. Only presets (`AIRUPQUICK`) are limited.

### Rules for clients

1. **Hold-to-move only.** Open a valve only while the user is physically holding a control. Never latch one open, never open one on a timer, and never open one from a script without a person watching.
2. Send the closing packet (bitset `0`) on button release, when the screen changes, when the app goes to the background or exits, and before closing the socket. Use the equivalent of `try/finally`.
3. While anything is open, send a packet at least every 250 ms (`IDLE` is fine). If you go quiet for 1 s the manifold drops you and closes everything. That is the safety net, not the plan.
4. Never set the fill and dump bits of the same corner together. That blows tank air straight out of the exhaust.
5. Stop filling at the user's limit: read `bagMaxPressure` from `GETCONFIGVALUES` and stop holding the fill bit once the corner reaches it.
6. Send only when the bitset changes, plus the heartbeat. Don't stream identical valve packets.

Group controls work by setting several bits together, for example "front up" = bits 0 and 4 (`0x11`).

---

## 9. Reading and changing settings

`GETCONFIGVALUES` (cmd 21) reads and writes the manifold's settings in one packet.

**Read:** send `cmd` 21 with all args zero. The reply (`cmd` 21) comes only to you.

**Write:** send the full packet with `args8[15]` (`setValues`) = 1. The manifold applies **every** field, then sends the new values to **all** connected clients.

Always read, change the fields you need, set byte 15 to 1, and send it back. Never write a packet you built from zeros: that sets the bag limit, shutoff time and compressor thresholds to 0.

| Args offset | Type | Field |
|---|---|---|
| 0 | `uint32` | `systemShutoffTimeM`: minutes without user activity before the system turns itself off |
| 4 | `uint32` | `configFlagsBits` (table below) |
| 8 | `uint16` | `pressureSensorMax`: PSI rating of the pressure sensors |
| 10 | `uint16` | retired, leave as read |
| 12 | `uint8` | `bagMaxPressure`: highest PSI a preset may fill a bag to |
| 13 | `uint8` | `compressorOnPSI`: tank PSI that starts the compressor |
| 14 | `uint8` | `compressorOffPSI`: tank PSI that stops it |
| 15 | `uint8` | `setValues`: 0 = read, 1 = write. Replies always have 0 |
| 16-19 | `uint8` x4 | RF remote buttons A-D preset assignment (read-only here; set with `RFCOMMAND`) |
| 20 | `uint8` | `AirUpBagStretchTriggerBelowPressure` |
| 21 | `uint8` | `AirUpBagStretchPressure` |
| 22 | `uint8` | `compressorCrankOffset`: seconds the compressor waits after accessory power |
| 23 | `uint8` | unused |
| 24-27 | 4 bytes | auxiliary output config: mode, time unit, time, interval |

### Config flags (`configFlagsBits`)

| Bit | Name | |
|---|---|---|
| 0 | `CONFIG_MAINTAIN_PRESSURE` | hold the last set pressure; excludes bit 6 |
| 1 | `CONFIG_RISE_ON_START` | air up when the car starts |
| 2 | `CONFIG_AIR_OUT_ON_SHUTOFF` | ignored by official firmware |
| 3 | `CONFIG_HEIGHT_SENSOR_MODE` | corners are height readings instead of PSI |
| 4 | `CONFIG_SAFETY_MODE` | |
| 5 | retired | leave as read |
| 6 | `CONFIG_SENSORLESS_LEVELING` | excludes bit 0; forced off in height mode |
| 7 | `CONFIG_EBRAKE_CONNECTED` | e-brake input wired |
| 8 | `CONFIG_WIFI_AP_ENABLED` | the access point you are connected through |

The manifold may adjust what you write (for example bits 0 and 6 can't both be on). Use the values in its reply.

Clearing bit 8 turns the AP off within about 250 ms and drops your connection. You can't turn it back on over Wi-Fi.

---

## 10. What the manifold does to protect itself

Bluetooth (the owner's controller and phone) always takes priority over Wi-Fi. A client can run into these limits:

- **Slots:** 2 Wi-Fi stations, 2 TCP connections. A 3rd TCP connection is reset at once.
- **A client that stops reading:** once about 3 TCP segments are waiting unacknowledged for a connection, the manifold stops sending to it. Status is newest-wins, so nothing piles up; command replies wait in the 10-deep queue.
- **Low memory:** if the manifold's free heap stays under 12 KB for 0.5 s, it drops every Wi-Fi connection and disconnects every station. Rejoin and reconnect as usual. Measured numbers are in [docs/wifi-ap-memory.md](docs/wifi-ap-memory.md).
- **Dropped connections are reset (RST)**, not closed gracefully. Treat a reset like any other disconnect.
- **Bluetooth gamepads:** while the AP is on, the manifold puts Classic Bluetooth gamepads in sniff mode so they don't starve Wi-Fi. Nothing for a client to do.

The manifold's serial log (115200 baud) shows each connection, for example `Wi-Fi client f000 connected from 192.168.4.2` and `Wi-Fi client f000 dropped: no frames for 3 s`.

---

## 11. Reference code and testing

Reference implementations in this repo:

- `PSP_Firmware/src/core/oas_protocol.h` and `.c`: byte-exact C mirror of the packet, with a `_Static_assert` size check, packet builders and a status parser.
- `PSP_Firmware/src/core/oas_client.c`: client state (auth, status, presets, valve bits from held buttons).
- `PSP_Firmware/tools/oas_wifi_client.py`: a small Python client for a laptop joined to the AP. It covers status, presets, air-up, a timed valve hold and the silence-timeout tests.
- `PSP_Firmware/tools/mock_manifold.py`: a fake manifold on TCP 7272 for developing without hardware. It handles auth, status, presets, air-up and valves (no settings), with the same 5 s / 3 s / 1 s timeouts.

### Minimal Python client

```python
import socket, struct, time

SIZE = 104
IDLE, STATUSREPORT, PRESETREPORT, AUTHPACKET, WIFIVALVECONTROL = 0, 1, 18, 22, 40

def packet(cmd, args=b""):
    return struct.pack("<HBB", cmd, 0, 0) + args.ljust(100, b"\0")

def cmd_of(p):
    return struct.unpack_from("<H", p)[0]

class Manifold:
    def __init__(self, host="192.168.4.1", port=7272):
        self.sock = socket.create_connection((host, port), timeout=3)
        self.sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        self.sock.settimeout(0.05)
        self.buf, self.valves, self.last_tx = b"", 0, 0.0

    def send(self, data):
        self.sock.sendall(data)
        self.last_tx = time.monotonic()

    def poll(self):
        """Keeps the heartbeat going; returns the next whole packet or None."""
        if time.monotonic() - self.last_tx >= (0.25 if self.valves else 1.0):
            self.send(packet(IDLE))
        if len(self.buf) < SIZE:
            try:
                data = self.sock.recv(4096)
                if not data:
                    raise ConnectionError("closed by manifold")
                self.buf += data
            except socket.timeout:
                return None
        if len(self.buf) < SIZE:
            return None
        p, self.buf = self.buf[:SIZE], self.buf[SIZE:]
        return p

    def auth(self, passkey):
        self.send(packet(AUTHPACKET, struct.pack("<II", passkey, 0)))
        deadline = time.monotonic() + 4
        while time.monotonic() < deadline:
            p = self.poll()
            if p and cmd_of(p) == AUTHPACKET:
                return struct.unpack_from("<I", p, 8)[0] == 1
        raise TimeoutError("no auth reply")

    def set_valves(self, bits):
        self.valves = bits
        self.send(packet(WIFIVALVECONTROL, struct.pack("<I", bits)))

def decode_status(p):
    fp, rp, fd, rd, tank = struct.unpack_from("<5H", p, 4)
    return {"fp": fp, "rp": rp, "fd": fd, "rd": rd, "tank": tank, "ai": p[14],
            "flags": struct.unpack_from("<I", p, 16)[0], "battery_mv": struct.unpack_from("<H", p, 20)[0]}

m = Manifold()
if not m.auth(202777):
    raise SystemExit("wrong passkey")
m.send(packet(PRESETREPORT, bytes(8) + struct.pack("<H", 0)))  # read preset 0
end = time.monotonic() + 5
while time.monotonic() < end:
    p = m.poll()
    if p and cmd_of(p) == STATUSREPORT:
        print(decode_status(p))
    elif p and cmd_of(p) == PRESETREPORT:
        print("preset", struct.unpack_from("<5H", p, 4))
m.set_valves(0)  # always leave every valve closed
```

### Acceptance tests for a new client

Run these against a bench manifold (or the mock where noted) before using the client on a car:

1. Wrong passkey: the reply is `FAIL` and the socket is reset within about 1 s. (mock)
2. Right passkey: status packets arrive about every 250 ms. (mock)
3. Stop sending: the manifold drops the connection after about 3 s. (mock)
4. Hold a valve, then stop sending: dropped after about 1 s and the valve closes. (mock)
5. Release the control: a `WIFIVALVECONTROL` packet with bitset `0` goes out at once.
6. Turn the client's Wi-Fi off or kill the app while holding: the valve closes within about 1 s.
7. Reboot the manifold: the client notices within about 2 s and reconnects once the AP is back.
8. Change a setting from the controller while connected: your client handles the unprompted `GETCONFIGVALUES`.

---

## 12. Client checklist

MUST:

- Send whole 104-byte packets, little-endian, zero-padded; reassemble incoming packets from the stream.
- Authenticate within 5 s and wait for `SUCCESS`; one `AuthPacket` per connection; never send `AUTHRESULT_UPDATEKEY` by accident.
- Ping at least every 1 s, and every 250 ms while any valve bit is set.
- Treat a closed socket or 2 s without status as a lost link.
- Open valves only while the user holds a control, and send `0` on release, screen change, background, exit and disconnect.
- Never set fill and dump on the same corner; stop filling at `bagMaxPressure`.
- Use profile indices 0-4 only.
- Write settings only as read-modify-write.

SHOULD:

- Prefer presets (`AIRUPQUICK`) over manual valves.
- Put `REBOOT`, `TURNOFF`, `STARTWEB`, `DETECTPRESSURESENSORS`, `RESETAIPKT`, gamepad forget and height calibration behind a confirmation, or leave them out.
- Show the firmware version (`UPDATESTATUSREQUEST`) so users can report it.
- Ignore unknown status bits and unknown `cmd` values.
- Retry connections every 1-3 s, not faster.

---

## 13. Compatibility

- There is no version negotiation. The packets are the BLE protocol's, defined once in `ESP32_SHARED_LIBS/src/BTOas.h`.
- An earlier draft of this guide put a channel byte in front of every packet (105-byte frames). That format was never released and no longer works.
- In this repo any change to the packets updates the manifold, the wireless controller, the mobile app and the PSP app together. Third-party clients should pin to a firmware version and re-check this guide when the manifold updates.
- Manifolds on firmware from before the Wi-Fi transport have no AP at all.

Related: `BLE_API_DOCUMENTATION.md` (the same commands over Bluetooth LE, with more detail on each) and `PSP_Firmware/README.md` (the PSP app).
