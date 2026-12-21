#!/usr/bin/env python3
"""Minimal Wi-Fi transport client for bench-testing a manifold (or mock_manifold.py) from a laptop joined to its AP.

Examples:
  python oas_wifi_client.py status --seconds 5
  python oas_wifi_client.py valve 0x01 --hold-ms 500      # FP_IN for half a second, then closed
  python oas_wifi_client.py airup 2
  python oas_wifi_client.py silent                         # auth, then go quiet: the manifold must drop us after 3 s
  python oas_wifi_client.py silent --holding               # same while holding FP_IN: must drop after 1 s and close the valve
"""
import argparse
import socket
import struct
import sys
import time

FRAME_SIZE = 105
CH_REST, CH_STATUS, CH_VALVECONTROL, CH_PING = 0, 1, 2, 3
CMD_STATUSREPORT, CMD_AIRUPQUICK, CMD_PRESETREPORT, CMD_AUTHPACKET = 1, 7, 18, 22
AUTH_WAITING, AUTH_SUCCESS = 0, 1


def frame(channel, cmd=0, args=b""):
    return bytes([channel]) + struct.pack("<HBB", cmd, 0, 0) + args.ljust(100, b"\0")


class Link:
    def __init__(self, host, port):
        self.sock = socket.create_connection((host, port), timeout=3)
        self.sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        self.sock.settimeout(0.05)
        self.buf = b""
        self.last_ping = time.monotonic()
        self.ping_interval = 1.0  # 0.25 while holding a valve: the manifold drops a silent valve-holder after 1 s

    def send(self, data):
        self.sock.sendall(data)

    def poll(self, ping=True):
        """Returns the next complete frame or None; pings every second so the manifold keeps us."""
        if ping and time.monotonic() - self.last_ping >= self.ping_interval:
            self.send(frame(CH_PING))
            self.last_ping = time.monotonic()
        try:
            data = self.sock.recv(4096)
            if not data:
                raise ConnectionError("closed by manifold")
            self.buf += data
        except socket.timeout:
            pass
        if len(self.buf) >= FRAME_SIZE:
            f, self.buf = self.buf[:FRAME_SIZE], self.buf[FRAME_SIZE:]
            return f
        return None

    def auth(self, passkey):
        self.send(frame(CH_REST, CMD_AUTHPACKET, struct.pack("<II", passkey, AUTH_WAITING)))
        deadline = time.monotonic() + 4
        while time.monotonic() < deadline:
            f = self.poll()
            if f and f[0] == CH_REST and struct.unpack_from("<H", f, 1)[0] == CMD_AUTHPACKET:
                result = struct.unpack_from("<I", f, 1 + 4 + 4)[0]
                return result == AUTH_SUCCESS
        raise TimeoutError("no auth reply")


def describe_status(f):
    p = struct.unpack_from("<5H", f, 5)
    flags = struct.unpack_from("<I", f, 5 + 12)[0]
    mv = struct.unpack_from("<H", f, 5 + 16)[0]
    return "FP %3d  RP %3d  FD %3d  RD %3d  tank %3d  flags 0x%03X  batt %d mV" % (p + (flags, mv))


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--host", default="192.168.4.1")
    parser.add_argument("--port", type=int, default=7272)
    parser.add_argument("--passkey", type=int, default=202777)
    sub = parser.add_subparsers(dest="action", required=True)
    s = sub.add_parser("status")
    s.add_argument("--seconds", type=float, default=5)
    v = sub.add_parser("valve")
    v.add_argument("bits", type=lambda x: int(x, 0))
    v.add_argument("--hold-ms", type=int, default=500)
    a = sub.add_parser("airup")
    a.add_argument("preset", type=int)
    sub.add_parser("presets")
    q = sub.add_parser("silent")
    q.add_argument("--holding", action="store_true")
    args = parser.parse_args()

    link = Link(args.host, args.port)
    if not link.auth(args.passkey):
        print("auth FAILED (wrong passkey)")
        return 1
    print("auth OK")

    if args.action == "status":
        end = time.monotonic() + args.seconds
        while time.monotonic() < end:
            f = link.poll()
            if f and f[0] == CH_STATUS:
                print(describe_status(f))
    elif args.action == "valve":
        link.send(bytes([CH_VALVECONTROL]) + struct.pack("<I", args.bits) + b"\0" * 100)
        link.ping_interval = 0.25
        print("valves 0x%02X open for %d ms" % (args.bits, args.hold_ms))
        end = time.monotonic() + args.hold_ms / 1000
        while time.monotonic() < end:
            link.poll()
        link.send(bytes([CH_VALVECONTROL]) + b"\0" * 104)
        print("valves closed")
    elif args.action == "airup":
        link.send(frame(CH_REST, CMD_AIRUPQUICK, struct.pack("<I", args.preset)))
        print("air up to preset index %d sent" % args.preset)
        time.sleep(0.3)
    elif args.action == "presets":
        for i in range(5):
            link.send(frame(CH_REST, CMD_PRESETREPORT, b"\0" * 8 + struct.pack("<H", i)))
        got = 0
        end = time.monotonic() + 3
        while got < 5 and time.monotonic() < end:
            f = link.poll()
            if f and f[0] == CH_REST and struct.unpack_from("<H", f, 1)[0] == CMD_PRESETREPORT:
                p = struct.unpack_from("<5H", f, 5)
                print("preset %d: FP %d RP %d FD %d RD %d" % (p[4], p[0], p[1], p[2], p[3]))
                got += 1
    elif args.action == "silent":
        if args.holding:
            link.send(bytes([CH_VALVECONTROL]) + struct.pack("<I", 0x01) + b"\0" * 100)
        start = time.monotonic()
        try:
            while time.monotonic() - start < 10:
                link.poll(ping=False)
            print("FAIL: still connected after 10 s of silence")
            return 1
        except (ConnectionError, OSError) as e:
            print("dropped after %.1f s of silence (%s)" % (time.monotonic() - start, e))
    return 0


if __name__ == "__main__":
    sys.exit(main())
