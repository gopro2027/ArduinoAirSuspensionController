# OAS-Man PSP client

A homebrew Sony PSP app that controls an OAS-Man manifold. The PSP has no Bluetooth LE, so it uses the manifold's optional **Wi-Fi transport**: an open access point plus TCP port 7272, carrying the same `BTOasPacket` commands as BLE. The spec is "Wi-Fi Transport" in [`OASMan_ESP32/BLE_API_DOCUMENTATION.md`](../OASMan_ESP32/BLE_API_DOCUMENTATION.md).

What it does (v1):
- live corner and tank pressures, compressor / adjusting / stable / parked state
- the 5 presets, with air-up to the selected one
- manual raise/lower of one corner, an axle or all four while a button is held

## Build

From the repo root, using Docker's `pspdev/pspdev` image:

```bash
docker run --rm -v "${PWD}:/src" -w /src/PSP_Firmware pspdev/pspdev sh -c "psp-cmake -B build && cmake --build build"
```

The output is `PSP_Firmware/build/EBOOT.PBP`. On Git Bash for Windows, prefix the command with `MSYS_NO_PATHCONV=1` and use `$(pwd -W)` instead of `${PWD}`.

Host-side protocol tests (any C99 compiler):

```bash
cc -std=c99 -Wall -Wextra -I src -o test_protocol tests/test_protocol.c src/core/oas_protocol.c src/core/oas_client.c && ./test_protocol
```

## Install

Needs a PSP running custom firmware (or PPSSPP). Copy `EBOOT.PBP` to `PSP/GAME/OASMan/EBOOT.PBP` on the memory stick.

## Setup

1. Turn on **WiFi AP (PSP)** on the manifold: controller **Settings > Basic settings**, or the mobile app's setup page. It is off by default and the setting survives reboots.
2. On the PSP, go to **Settings > Network Settings > Infrastructure Mode**, create a connection to the open network named after the manifold (its BLE name), and leave the address settings on **Easy / automatic**. The manifold is always `192.168.4.1`.
3. Flip the PSP's WLAN switch on and start the app. Pick that network profile, then enter the manifold's 6-digit passkey (`BLE_PASSKEY`, the same one the controller and app use). Both are saved to `config.bin` next to the EBOOT.

The passkey is the only protection: the network itself is open, so anyone nearby can join it while it's on. Turn the AP off when you aren't using the PSP.

## Controls

| Button | Action |
| --- | --- |
| L / R | select preset 1–5 |
| ○ | air up to the selected preset |
| D-pad ← / → | select target: FP, RP, FD, RD, front, rear, all |
| hold △ | raise the target |
| hold ✕ | lower the target |
| SELECT | back to setup (change network or passkey) |
| HOME | quit |

△/✕ only act after they've been released once on the dashboard, so a ✕ still held from a menu can't start a dump. Valves close as soon as you let go, when the signal is lost and when the app exits. If the PSP stops talking altogether (sleep, WLAN switch off, out of range), the manifold drops it and closes its valves: within 1 second while a valve is held, 3 seconds otherwise.

If the manifold crashes or hits a watchdog reset, the AP stays off after the reboot. Toggle **WiFi AP (PSP)** off and on to bring it back.

## Developing without a manifold

`tools/mock_manifold.py` is a fake manifold on TCP 7272. It answers auth (passkey `202777` by default), sends status 4 times a second, replies to preset requests, simulates air-up and held valves, and logs every frame. Like the real one, it closes the connection after a wrong passkey and drops a silent client after 3 s (1 s while it holds a valve).

```bash
python tools/mock_manifold.py                # listens on 0.0.0.0:7272
python tools/mock_manifold.py --passkey 123456
```

PPSSPP's networking goes through the host, so point it at a machine running the mock. Note that the app connects to `192.168.4.1`, so the mock host needs that address (or a test build with `OAS_MANIFOLD_IP` changed in `src/core/oas_protocol.h`).

`tools/oas_wifi_client.py` is a small client for checking a real manifold from a laptop joined to its AP (or the mock with `--host 127.0.0.1`):

```bash
python tools/oas_wifi_client.py status --seconds 5
python tools/oas_wifi_client.py presets
python tools/oas_wifi_client.py valve 0x01 --hold-ms 500   # FP in-valve for half a second
python tools/oas_wifi_client.py airup 2
python tools/oas_wifi_client.py silent                     # the manifold must drop us after 3 s
python tools/oas_wifi_client.py silent --holding           # holding FP_IN: must drop after 1 s and close it
```

## Layout

- `src/core/`: plain C, host-testable. `oas_protocol.*` mirrors `ESP32_SHARED_LIBS/src/BTOas.h` byte for byte; `oas_client.*` holds link state, the last status and the preset cache.
- `src/psp/`: PSP-only code. Network bring-up and TCP (`net_tcp.*`), onboarding and `config.bin` (`wifi_onboard.*`), GU drawing and the on-screen keyboard (`ui.*`), the app state machine (`main.c`).
- `tests/`: host tests for the protocol mirror.
- `tools/`: the mock manifold and the bench client.

A change to `BTOas.h` packets or the Wi-Fi framing must update `src/core/oas_protocol.h` in the same change.

## Credits

The app structure, network bring-up, onboarding and GU setup are derived from [PSP-Flock](https://github.com/gregsqueeb/PSP-Flock), MIT License, Copyright (c) 2026 Flock Manufacturing. Its notice is kept at the top of the derived files. Text uses the PSPSDK's built-in 8×8 debug font.
