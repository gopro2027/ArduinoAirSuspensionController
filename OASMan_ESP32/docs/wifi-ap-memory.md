# Wi-Fi access point: memory use

What the Wi-Fi access point (AP) costs in RAM, and the small leaks we know about and have chosen to leave alone.
The AP code is [`wifi_server.cpp`](../src/wifi/wifi_server.cpp). It is off by default (`CONFIG_WIFI_AP_ENABLED`).

Measured 2026-12-28 on an ESP32-WROOM dev kit running `manifold_v4_dev`, with BLE and Bluepad32 running.

## Free heap

| State | Free heap | Largest free block |
|---|---|---|
| AP never turned on since boot | ~77 KB | ~65 KB |
| AP on, nobody joined | ~30 KB | ~21 KB |
| AP on, 1 Wi-Fi client and 1 BLE client | ~24 KB typical (20-29 KB) | 8-11 KB |
| Lowest dip during connects and malformed traffic | ~10.5 KB | |
| Lowest dip during deliberate floods | ~8 KB | |
| AP turned off again, before a reboot | ~62 KB | |

- Turning the AP on costs about 46 KB. Anything new that needs RAM has to fit in the ~24 KB left while the AP is in use.
- If free heap stays under `WIFI_HEAP_FLOOR` (12 KB) for 0.5 s, the manifold drops every Wi-Fi client and station so BLE keeps its headroom. Shorter dips are normal.
- With the AP off, the idle `WiFi AP` task costs only its stack. 20 minutes of BLE traffic and reconnects leaked nothing.
- With the AP on, free heap stayed flat for 45 minutes and about 2,500 connections.

## Known leaks (not ours, left alone)

- **50-100 bytes each time the AP is turned off and on.** Espressif's precompiled Wi-Fi library (ESP-IDF 4.4) creates two `esp_timer`s in `pm_attach` on every start, and `esp_wifi_deinit` never frees them. 100 toggles cost at most about 10 KB.
- **About 14 KB once, the first time the AP is turned on.** It stays allocated after the AP is turned off.

A reboot clears both. Neither grows while the AP is simply left on or left off.

## Checking it yourself

While the AP is on, the serial log (115200 baud) prints a line like this every 10 s:

```
Wi-Fi AP: 1 station(s), free heap 24396, min 10536, largest block 10740
```

It also prints the free heap each time the AP starts (`free heap 76900 -> 30328`) and stops (`Wi-Fi AP off, free heap 62164`). To check for a leak, compare the `Wi-Fi AP off` values across several toggles.
