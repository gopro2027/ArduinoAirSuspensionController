# BLE rework: end-to-end test procedure

Covers the `bluetooth-disconnect-bugfix2` manifold changes:
- All BLE sending now runs on the BTstack thread (a 10 ms pump timer). `task_bluetooth` only does startup.
- Notifications go through BTstack's `att_server_request_to_send_notification` callback. The deprecated `att_server_can_send_packet_now` polling is gone.
- Each device has its own REST queue, and its auth reply always goes first. A busy client never blocks the others.
- A packet only counts as sent if `att_server_notify` succeeds.
- The BTstack thread's stack headroom is logged.

The wire protocol (`BTOas.h`, GATT) is **unchanged**. The ws2p8 controller and the app stay on their current firmware.

## Before you start

- **Rollback ready:** have the current official manifold release `.bin` for your board on hand (GitHub release, or oasman.dev/flash). If any **STOP** condition below happens, flash it back.
- **Build env:** the car board is v3, so use `manifold_v3_dev`. Flash it over USB from `OASMan_ESP32/`:
  ```
  pio run -e manifold_v3_dev -t upload
  pio device monitor
  ```
- **Safety:** for the valve tests, park on level ground with the parking brake on. Keep hands and feet out from under the car and wheel wells while bags move.

## No live serial in the car: how you still catch problems

Stages 1–6 are written so you can judge them **from the car**: what the controller and app show, and what you hear or see the valves do. Serial lines in the tables are marked *(serial)*. Only check those if a laptop happens to be connected.

**How to spot a manifold crash or reboot without serial:**
- The controller **and** the app both drop at the same moment, then both reconnect a few seconds later. If only one drops, that client lost the link; that's not a crash.
- If **rise on start** is enabled, a crash reboot airs the car up to ride height on its own. A crash reboot doesn't count as an internal reboot.
- The OLED (if fitted) shows the splash screen again.
- Air keeps hissing for a moment after the drop, until the board finishes booting. That's the known crash-reboot window in `valves-safe-after-crash.md`.

**The crash record survives without serial.** A crash saves a core dump to flash, and it stays there until the next crash. After the car session, connect a laptop and reboot the board (`pio device monitor`, then press EN or power-cycle). The boot log prints `Saved core dump: task ..., PC ..., app ELF sha XXXXXXXXXXXXXXXX`.
- The board still holds the **old 2026-11-29 dump** from v1.3.7. A dump is **new (from this test)** if its `app ELF sha` matches the first 16 hex characters of the firmware you flashed. Get them with:
  ```powershell
  (Get-FileHash .pio\build\manifold_v3_dev\firmware.elf -Algorithm SHA256).Hash.Substring(0,16).ToLower()
  ```
  This only works if you haven't rebuilt since flashing. Keep that `firmware.elf`; it's also what decodes the backtrace.
- Next time, to start clean: erase only the coredump partition (0x3F0000, 64 KB on v2/v3/v4). It doesn't touch settings or firmware:
  ```powershell
  & "$env:USERPROFILE\.platformio\penv\Scripts\python.exe" "$env:USERPROFILE\.platformio\packages\tool-esptoolpy\esptool.py" --chip esp32 erase_region 0x3F0000 0x10000
  ```
  After that, a clean boot prints `No saved core dump`.

## STOP conditions (flash back as soon as you can)

- An unexplained manifold reboot (see the signs above).
- A valve keeps moving air after its button is released, or after a client disconnects. You'll hear the solenoid or air keep going, and the other client's pressure display keeps moving.
- The controller or app stops getting pressure updates while it still shows connected.
- Later at the laptop: a new core dump. Or, from the after-test check, `BTstack thread stack headroom (bytes): N` below **400**.

`Reset reason` (*serial*): `1` = power-on, `3` = REBOOT command, `4` = panic, `6` = task watchdog, `9` = brownout. A `9` during engine crank is a power issue, not BLE.

---

## Stage 1: in the car, engine off (about 20 min)

| # | Test | Pass |
|---|------|------|
| 1.1 | Power on (ACC on). | The manifold advertises: the controller finds it and connects. *(serial: `Reset reason: 1`, `Broadcast started, name:...`, no asserts)* |
| 1.2 | Connect the **ws2p8 controller**. | No "Invalid passkey" or "Auth timed out". Pressures and tank update smoothly, about 4 times a second. *(serial: `connectedCount: 1`)* |
| 1.3 | Connect the **app** while the controller stays connected. | Both show live pressures and neither stutters or drops. *(serial: `connectedCount: 2`)* |
| 1.4 | REST replies, with both connected: open presets on the controller, open config on both, read the update status/version. | Preset values match what's saved. Config loads on both. The version string shows. |
| 1.5 | Change a config value in the **app** and save. | The controller's config screen shows the new value without reconnecting. |

## Stage 2: valves and disconnect safety, parked (about 30 min)

| # | Test | Pass |
|---|------|------|
| 2.1 | On the controller, hold and release **each corner** up and down, in the order FP, RP, FD, RD. | The correct corner moves while held and stops the moment you let go (the solenoid clicks off, and the app's reading for that corner stops changing). *(serial: `Opening i` / `Closing i`)* |
| 2.2 | Same with the **front axle and rear axle** buttons, and again from the **app**. Watch the readings on the other client. | Same as 2.1. |
| 2.3 | **Original crash repro:** with the app also connected, hammer the rear-axle down button (quick taps and holds) for **5+ minutes**, topping up air as needed. | Neither client drops, and there are none of the crash signs above. |
| 2.4 | **Controller drop mid-hold:** with the app open and showing pressures, hold rear down on the controller, then power the controller off (or pull its battery) while still holding. | Within about 1–2 s the rear stops dropping: the air stops and the app's rear readings settle. The app stays connected. *(serial: `Client disconnected with valve bitset N still open, closing all`)* |
| 2.5 | **App drop mid-hold:** with the controller showing pressures, hold rear down in the app, then force-close the app. | Same as 2.4, watching the controller's readings. |
| 2.6 | **Out-of-range drop:** hold a valve on the controller and walk away until it disconnects (or shield it). | Once it disconnects, the air stops. Check the app or the car's height when you walk back. |

## Stage 3: connection handling (about 20 min)

| # | Test | Pass |
|---|------|------|
| 3.1 | **Reconnect cycles:** with the app connected, power-cycle the controller **8 times**. Wait for it to reconnect each time. | Every cycle: auth OK and pressures resume on the controller **and** the app. After the 8th cycle both still update. This proves send slots are freed; there are only 5. |
| 3.2 | Do 3.1 while saving a config change in the app right as the controller reconnects. | The controller still authenticates, and it shows the new config after reconnecting. This exercises auth-first priority. |
| 3.3 | **Stranger device:** connect with nRF Connect (or any BLE scanner) to the manifold and don't authenticate. | nRF Connect shows it was disconnected after about 5 s. The controller and app keep updating the whole time. *(serial: `Client auth timed out... disconnecting`)* Note that this disconnect also closes any BLE-held valve (fail-safe by design), so don't hold a valve during this test. |
| 3.4 | **Wrong passkey:** set a wrong passkey on the controller or app and connect. | Shows "Invalid passkey!". Other clients are unaffected. Put the passkey back afterwards. |
| 3.5 | Connect the app, controller and nRF Connect together, then disconnect them in different orders. | No reboot, and the remaining clients keep updating. |

## Stage 4: other commands (about 15 min)

| # | Test | Pass |
|---|------|------|
| 4.1 | Air up to a preset from the controller, then from the app. | The car reaches the preset. The "adjustment in progress" state shows, then clears. |
| 4.2 | Save the current pressures to a preset, then reopen presets. | The new values show on both clients. |
| 4.3 | Rename the broadcast name, then send REBOOT. | Both clients drop and reconnect (expected here). The new name shows in the scan. Rename it back. *(serial: `Reset reason: 3`)* |
| 4.4 | Gamepad (if used): drive the valves, then forget and re-pair. | Works as before. The valves close on release. |
| 4.5 | RF remote (if used): trigger a preset. | Works as before. |
| 4.6 | Turn the compressor override and aux output on and off from a client. | Works as before. |

## Stage 5: driving (one normal drive, 20+ min)

| # | Test | Pass |
|---|------|------|
| 5.1 | Start the car with the controller (and app, if you use it in the car) connected. Drive normally, using presets and manual adjustment at stops. | No drops, no reboots, valves behave. |
| 5.2 | Turn the car off and walk away. | The usual shutoff behaviour (keep-alive timer, ACC off) is unchanged. |

## Stage 6: soak (30+ min, plus a few days of normal use)

| # | Test | Pass |
|---|------|------|
| 6.1 | Leave the car idling (or ACC on) for 30+ min with the controller and app both connected. | Neither client drops, and none of the crash signs. |
| 6.2 | Use it normally for **a few days** before cutting a release. | No unexplained drops or crash signs. |

## Stage 7: after the car session, at a laptop (about 15 min)

These are the checks that need serial. Do them with a laptop in the car, or with the manifold on the bench. On the bench USB power is enough and no air is needed.

| # | Test | Pass |
|---|------|------|
| 7.1 | Connect `pio device monitor` and reboot the board. Read the `Saved core dump` line. | `No saved core dump`, or the old 11-29 dump: its `app ELF sha` is **not** your build's 16 characters (see "The crash record survives without serial" above). A new dump means a crash happened in the car. Save the whole line; the backtrace decodes with your `firmware.elf`. |
| 7.2 | With the monitor still open, connect the controller and app. Load presets, save a config change, then hold and release a few valve buttons. | Lines appear for each step: `connectedCount: 2`, `Value received for valve`, `Opening`/`Closing`. |
| 7.3 | Read the lowest `BTstack thread stack headroom (bytes): N` from 7.2. Headroom resets on every power-up, so this bench run is how you measure it. | N ≥ **400**. |
| 7.4 | Power the controller off while holding a valve. | `Client disconnected with valve bitset N still open, closing all`. |

---

## Results

| Stage | Date | Pass/Fail | Notes |
|-------|------|-----------|-------|
| 1 | | | |
| 2 | | | |
| 3 | | | |
| 4 | | | |
| 5 | | | |
| 6 | | | |
| 7 | | | Core dump: none / old / NEW · Lowest headroom: |

Release only after every stage passes, the multi-day use is clean, and one release build succeeds:
`version_num=test release_tag_name=build-local pio run -e manifold_v3_release`.
Every manifold variant ships in the release, so also build `manifold_v2_release`, `manifold_v4_release` and `manifold_v5_release`.
