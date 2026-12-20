#!/usr/bin/env python3
"""Fake OAS-Man manifold speaking the Wi-Fi transport (TCP 7272, 105-byte frames) for PSP/PPSSPP development."""
import argparse
import socket
import struct
import threading
import time

FRAME_SIZE = 105
CH_REST, CH_STATUS, CH_VALVECONTROL, CH_PING = 0, 1, 2, 3
CMD_STATUSREPORT, CMD_AIRUPQUICK, CMD_PRESETREPORT, CMD_AUTHPACKET = 1, 7, 18, 22
AUTH_WAITING, AUTH_SUCCESS, AUTH_FAIL = 0, 1, 2
AUTH_TIMEOUT_S = 5.0
SILENCE_TIMEOUT_S = 3.0
HELD_VALVE_TIMEOUT_S = 1.0  # clients ping every 250 ms while holding a valve
CORNERS = ["FP", "RP", "FD", "RD"]  # WHEEL_* order
STATUS_COMPRESSOR_ON, STATUS_ADJUSTING, STATUS_STABLE, STATUS_PARKED = 1, 6, 7, 8

PRESETS = [[60, 60, 60, 60], [80, 80, 80, 80], [100, 105, 100, 105], [120, 125, 120, 125], [140, 140, 140, 140]]


def packet(cmd, args=b""):
    return struct.pack("<HBB", cmd, 0, 0) + args.ljust(100, b"\0")


def frame(channel, pkt):
    return bytes([channel]) + pkt


def valve_names(bits):
    names = []
    for c, corner in enumerate(CORNERS):
        if bits & (1 << (c * 2)):
            names.append(corner + "_IN")
        if bits & (1 << (c * 2 + 1)):
            names.append(corner + "_OUT")
    return ",".join(names) or "closed"


class Car:
    """Shared fake suspension state, stepped every 250 ms."""

    def __init__(self):
        self.lock = threading.Lock()
        self.pressure = [100.0, 102.0, 100.0, 102.0]
        self.tank = 150.0
        self.valves = 0
        self.targets = None

    def step(self):
        with self.lock:
            adjusting = False
            for c in range(4):
                if self.valves & (1 << (c * 2)):
                    self.pressure[c] = min(200.0, self.pressure[c] + 2.0)
                    self.tank -= 0.5
                elif self.valves & (1 << (c * 2 + 1)):
                    self.pressure[c] = max(0.0, self.pressure[c] - 2.0)
                elif self.targets is not None:
                    delta = self.targets[c] - self.pressure[c]
                    if abs(delta) > 0.5:
                        self.pressure[c] += max(-3.0, min(3.0, delta))
                        adjusting = True
            if self.targets is not None and not adjusting:
                self.targets = None
            compressor = self.tank < 160
            if compressor:
                self.tank += 1.0
            flags = (1 << STATUS_PARKED) | (1 << STATUS_STABLE)
            if compressor:
                flags |= 1 << STATUS_COMPRESSOR_ON
            if adjusting:
                flags |= 1 << STATUS_ADJUSTING
            values = [int(round(p)) for p in self.pressure] + [int(round(self.tank))]
        args = struct.pack("<5H", *values) + bytes([64, 0]) + struct.pack("<I", flags) + struct.pack("<H", 12700)
        return frame(CH_STATUS, packet(CMD_STATUSREPORT, args))


def serve_client(conn, addr, car, passkey):
    name = "%s:%d" % addr
    print("[%s] connected" % name)
    conn.settimeout(0.05)
    connected_at = last_rx = time.monotonic()
    next_status = time.monotonic()
    authed = False
    valves_held = False
    buf = b""
    pings = 0
    try:
        while True:
            now = time.monotonic()
            if not authed and now - connected_at > AUTH_TIMEOUT_S:
                print("[%s] auth timeout, closing" % name)
                break
            if now - last_rx > (HELD_VALVE_TIMEOUT_S if valves_held else SILENCE_TIMEOUT_S):
                print("[%s] %s, dropping" % (name, "silent while holding a valve" if valves_held else "silent for 3 s"))
                break
            if authed and now >= next_status:
                conn.sendall(car.step())
                next_status = now + 0.25
            try:
                data = conn.recv(4096)
                if not data:
                    print("[%s] closed by client" % name)
                    break
                buf += data
            except socket.timeout:
                pass
            while len(buf) >= FRAME_SIZE:
                f, buf = buf[:FRAME_SIZE], buf[FRAME_SIZE:]
                last_rx = time.monotonic()
                channel, payload = f[0], f[1:]
                cmd = struct.unpack_from("<H", payload)[0]
                if channel == CH_PING:
                    pings += 1
                    if pings % 10 == 0:
                        print("[%s] %d pings" % (name, pings))
                elif channel == CH_VALVECONTROL:
                    bits = struct.unpack_from("<I", payload)[0]
                    valves_held = bits != 0
                    if authed:
                        with car.lock:
                            car.valves = bits
                    print("[%s] VALVECONTROL 0x%02X %s%s" % (name, bits, valve_names(bits), "" if authed else " (ignored, not authed)"))
                elif channel == CH_REST and cmd == CMD_AUTHPACKET:
                    key, result = struct.unpack_from("<II", payload, 4)
                    if result == AUTH_WAITING:
                        authed = key == passkey
                        print("[%s] AUTH passkey %06d -> %s" % (name, key, "SUCCESS" if authed else "FAIL"))
                        conn.sendall(frame(CH_REST, packet(CMD_AUTHPACKET, struct.pack("<II", key, AUTH_SUCCESS if authed else AUTH_FAIL))))
                        if not authed:
                            print("[%s] kicked after failed auth" % name)
                            return
                elif not authed:
                    print("[%s] cmd %d ignored before auth" % (name, cmd))
                elif channel == CH_REST and cmd == CMD_PRESETREPORT:
                    index = struct.unpack_from("<H", payload, 4 + 8)[0]
                    if 0 <= index < len(PRESETS):
                        args = struct.pack("<5H", *(PRESETS[index] + [index]))
                        conn.sendall(frame(CH_REST, packet(CMD_PRESETREPORT, args)))
                        print("[%s] PRESETREPORT %d -> %s" % (name, index, PRESETS[index]))
                elif channel == CH_REST and cmd == CMD_AIRUPQUICK:
                    index = struct.unpack_from("<I", payload, 4)[0]
                    if 0 <= index < len(PRESETS):
                        with car.lock:
                            car.targets = list(PRESETS[index])
                    print("[%s] AIRUPQUICK preset %d" % (name, index))
                else:
                    print("[%s] channel %d cmd %d (not simulated)" % (name, channel, cmd))
    except OSError as e:
        print("[%s] socket error: %s" % (name, e))
    finally:
        with car.lock:
            if car.valves:
                print("[%s] releasing held valves (%s)" % (name, valve_names(car.valves)))
            car.valves = 0
        conn.close()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--host", default="0.0.0.0")
    parser.add_argument("--port", type=int, default=7272)
    parser.add_argument("--passkey", type=int, default=202777)
    args = parser.parse_args()

    car = Car()
    server = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    server.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    server.bind((args.host, args.port))
    server.listen(2)
    print("mock manifold on %s:%d, passkey %06d" % (args.host, args.port, args.passkey))
    while True:
        conn, addr = server.accept()
        conn.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        threading.Thread(target=serve_client, args=(conn, addr, car, args.passkey), daemon=True).start()


if __name__ == "__main__":
    main()
