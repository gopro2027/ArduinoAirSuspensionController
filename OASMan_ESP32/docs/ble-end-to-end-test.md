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
- **Serial log:** keep a laptop on the serial monitor (115200) for every stage if you can. Save the log.
- **Safety:** for the valve tests, park on level ground with the parking brake on. Keep hands and feet out from under the car and wheel wells while bags move.

## STOP conditions (flash back immediately)

- Any reboot you didn't ask for. Signs:
  - `Reset reason:` is not `1` (power-on) or `3` (software/REBOOT command). `9` (brownout) during engine crank is a power issue, not BLE; note it but don't stop.
  - A new `Saved core dump: ...` line appears at boot.
  - Serial shows `Guru Meditation` or `assert`.
- A valve stays open after its button is released or after a client disconnects.
- `BTstack thread stack headroom (bytes): N` drops below **400**.
- The controller or app stops getting pressure updates while connected.

If the manifold crashes, save the full boot log. The `Core dump backtrace:` line can be decoded against the ELF from that exact build: keep `.pio/build/manifold_v3_dev/firmware.elf` and don't rebuild before decoding.

---

## Stage 1: bench or garage, engine off (about 20 min)

| # | Test | Pass |
|---|------|------|
| 1.1 | Power on and watch the boot log. | `Reset reason: 1` and `No saved core dump`, or an old dump you already know about. `Bluetooth Rest Service Beginning`, `BLE TX power set ...`, `Broadcast started, name:...`. No asserts. |
| 1.2 | Connect the **ws2p8 controller**. | Serial shows `connectedCount: 1`. The controller passes auth (no "Invalid passkey" or "Auth timed out"). Pressures and tank update about 4 times a second. |
| 1.3 | Connect the **app** while the controller stays connected. | `connectedCount: 2`. Both show live pressures and neither stutters. |
| 1.4 | REST replies, with both connected: open presets on the controller, open config on both, read the update status/version. | Preset values match what's saved. Config loads on both. The version string shows. |
| 1.5 | Change a config value in the **app** and save. | The controller's config screen shows the new value without reconnecting. |
| 1.6 | Note the headroom lines. | `BTstack thread stack headroom (bytes): N`. Write down the lowest N seen in this stage. |

## Stage 2: valves and disconnect safety, parked (about 30 min)

| # | Test | Pass |
|---|------|------|
| 2.1 | On the controller, hold and release **each corner** up and down, in the order FP, RP, FD, RD. | The correct valve moves. Serial shows `Value received for valve: N` then `Opening i` on press and `Closing i` on release. Nothing stays open. |
| 2.2 | Same with the **front axle and rear axle** buttons, and again from the **app**. | Same as 2.1. |
| 2.3 | **Original crash repro:** with the app also connected, hammer the rear-axle down button (quick taps and holds) for **5+ minutes**, topping up air as needed. | No disconnect and no reboot (check `Reset reason` if the board restarts). Headroom stays at or above 400. |
| 2.4 | **Controller drop mid-hold:** hold rear down on the controller, then power the controller off (or pull its battery) while still holding. | The valves close within about 1–2 s. Serial: `Client disconnected with valve bitset N still open, closing all`. |
| 2.5 | **App drop mid-hold:** hold rear down in the app, then force-close the app. | Same as 2.4. |
| 2.6 | **Out-of-range drop:** hold a valve on the controller and walk away until it disconnects (or shield it). | The valves close once the link drops. |

## Stage 3: connection handling (about 20 min)

| # | Test | Pass |
|---|------|------|
| 3.1 | **Reconnect cycles:** with the app connected, power-cycle the controller **8 times**. Wait for it to reconnect each time. | Every cycle: auth OK and pressures resume on the controller **and** the app. After the 8th cycle both still update. This proves send slots are freed; there are only 5. |
| 3.2 | Do 3.1 while saving a config change in the app right as the controller reconnects. | The controller still authenticates, and it shows the new config after reconnecting. This exercises auth-first priority. |
| 3.3 | **Stranger device:** connect with nRF Connect (or any BLE scanner) to the manifold and don't authenticate. | It's dropped after about 5 s. Serial: `Client auth timed out... disconnecting`. The controller and app keep updating the whole time. Note that this disconnect also closes any BLE-held valve (fail-safe by design), so don't hold a valve during this test. |
| 3.4 | **Wrong passkey:** set a wrong passkey on the controller or app and connect. | Shows "Invalid passkey!". Other clients are unaffected. Put the passkey back afterwards. |
| 3.5 | Connect the app, controller and nRF Connect together, then disconnect them in different orders. | No reboot, and the remaining clients keep updating. |

## Stage 4: other commands (about 15 min)

| # | Test | Pass |
|---|------|------|
| 4.1 | Air up to a preset from the controller, then from the app. | The car reaches the preset. The "adjustment in progress" state shows, then clears. |
| 4.2 | Save the current pressures to a preset, then reopen presets. | The new values show on both clients. |
| 4.3 | Rename the broadcast name, then send REBOOT. | Reboots with `Reset reason: 3`. Advertises the new name, and both clients reconnect. Rename it back. |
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
| 6.1 | Leave the car idling (or ACC on) for 30+ min with the controller and app both connected. | No reboot. Headroom unchanged from earlier stages. |
| 6.2 | Use it normally for **a few days** before cutting a release. At every boot you catch on serial, check `Reset reason` and the saved core dump line. | Nothing new. |

---

## Results

| Stage | Date | Pass/Fail | Lowest stack headroom | Notes |
|-------|------|-----------|-----------------------|-------|
| 1 | | | | |
| 2 | | | | |
| 3 | | | | |
| 4 | | | | |
| 5 | | | | |
| 6 | | | | |

Release only after every stage passes, the multi-day use is clean, and one release build succeeds:
`version_num=test release_tag_name=build-local pio run -e manifold_v3_release`.
Every manifold variant ships in the release, so also build `manifold_v2_release`, `manifold_v4_release` and `manifold_v5_release`.
