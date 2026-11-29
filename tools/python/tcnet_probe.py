"""TCNet probe: opts in to PRO DJ LINK Bridge on this laptop as a node, asks it for each loaded
layer's data, and logs everything both ways (docs/PLAN_FOLLOW_MODE.md "Bridge capture").

    python tools/python/tcnet_probe.py --bridge 169.254.192.157 [--seconds 120] [--out data/djlink]

The owner's decision (2026-11-29): Psyight may send to the Bridge on this laptop, and only there.
--bridge must be one of this laptop's own addresses (the one the Bridge's TCNet interface uses);
the probe refuses any other, so nothing it sends reaches the booth network.

Sends, from one socket on a free port (the probe's listener port):
- an opt-in (type 2) to <bridge>:60000 once a second, as a slave node named PSYIGHT;
- once registered, requests (type 20) to the Bridge's listener port (from its own opt-in) for
  each layer with a track loaded (status packet), every 2 s per (layer, data type) until an
  answer for it arrives: metrics 2, metadata 4, beat grid 8, cues 12, small waveform 16, big
  waveform 32 (TCNet V3.5.1B data types [Verify]).
Listens on 60000 to 60002 (SO_REUSEADDR, beside the Bridge) and on its listener port. Writes
<out>/tcnet-probe-<time>.jsonl, one packet a line: {"t_ns", "dir": "in"|"out", "port", "src" or
"dst", "hex"}. Every 5 s prints the counts by direction and message type.

Layout, from the Bridge's own opt-ins in the first capture and the TCNet specification V3.5.1B
(Event Imagineering Group, "open and free to be used"; our own code): a 24-byte header (node ID at
0, version 3.5 at 2, "TCN" at 4, type at 7, name at 8 (8 bytes), sequence at 16, node type at 17,
options at 18, timestamp in microseconds at 20, little-endian); an opt-in then holds the node
count at 24, the listener port at 26, the uptime in s at 28, vendor at 32 and device at 48 (16
bytes each) and the version at 64 to 66 (68 bytes); a request holds the data type at 24 and the
layer (1 to 8) at 25 [Verify].
"""

import argparse
import collections
import json
import os
import random
import select
import socket
import struct
import sys
import time
from datetime import datetime

TYPE_NAMES = {2: "opt-in", 3: "opt-out", 5: "status", 10: "time sync", 13: "error",
              20: "request", 128: "notification", 200: "data", 204: "file", 254: "time"}
DATA_TYPES = {2: "metrics", 4: "metadata", 8: "beat grid", 12: "cues", 16: "small waveform",
              32: "big waveform"}


def local(addr):
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        s.bind((addr, 0))
        return True
    except OSError:
        return False
    finally:
        s.close()


class Node:
    def __init__(self, listener_port):
        self.node_id = random.randrange(1, 0xFFFF)
        self.seq = 0
        self.listener_port = listener_port
        self.started = time.perf_counter()

    def header(self, msg_type):
        self.seq = (self.seq + 1) & 0xFF
        us = int((time.perf_counter() - self.started) * 1e6) & 0xFFFFFFFF
        return (struct.pack("<HBB", self.node_id, 3, 5) + b"TCN" + bytes([msg_type]) +
                b"PSYIGHT\0" + bytes([self.seq, 4]) + struct.pack("<HI", 0, us))

    def opt_in(self):
        uptime = int(time.perf_counter() - self.started) & 0xFFFF
        body = struct.pack("<HHHH", 1, self.listener_port, uptime, 0)
        body += b"PSYIGHT".ljust(16, b"\0") + b"PSYIGHT".ljust(16, b"\0") + bytes([0, 1, 0, 0])
        return self.header(2) + body

    def request(self, data_type, layer):
        return self.header(20) + bytes([data_type, layer])


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--bridge", required=True, help="this laptop's address the Bridge uses")
    ap.add_argument("--seconds", type=float, default=120.0)
    ap.add_argument("--out", default=os.path.join("data", "djlink"))
    a = ap.parse_args()
    sys.stdout.reconfigure(encoding="utf-8", line_buffering=True)
    if not local(a.bridge):
        sys.exit(f"{a.bridge} is not an address of this laptop: refusing to send anywhere else")

    me = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    me.bind((a.bridge, 0))
    node = Node(me.getsockname()[1])
    socks = {me: "listener"}
    for port in (60000, 60001, 60002):
        s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        s.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        s.setsockopt(socket.SOL_SOCKET, socket.SO_BROADCAST, 1)
        s.bind(("", port))
        socks[s] = port

    os.makedirs(a.out, exist_ok=True)
    path = os.path.join(a.out, datetime.now().strftime("tcnet-probe-%Y%m%d-%H%M%S.jsonl"))
    log = open(path, "w", encoding="utf-8")
    print(f"node {node.node_id:04x} listening on {a.bridge}:{node.listener_port} and 60000 to "
          f"60002; writing {path}")

    def send(data, port):
        me.sendto(data, (a.bridge, port))
        log.write(json.dumps({"t_ns": time.perf_counter_ns(), "dir": "out", "port": port,
                              "dst": a.bridge, "hex": data.hex()}) + "\n")
        counts[("out", TYPE_NAMES.get(data[7], data[7]))] += 1

    counts = collections.Counter()
    bridge_port = None
    layers = {}          # layer (1 to 8) -> track id
    answered = set()     # (layer, data type, track id)
    asked_at = {}
    next_opt_in = next_summary = time.time()
    end = time.time() + a.seconds
    first_seen = set()
    while time.time() < end:
        now = time.time()
        if now >= next_opt_in:
            send(node.opt_in(), 60000)
            next_opt_in = now + 1.0
        if bridge_port and node.seq > 3:
            for layer, track in layers.items():
                for dt in DATA_TYPES:
                    key = (layer, dt, track)
                    if key not in answered and now - asked_at.get(key, 0) >= 2.0:
                        send(node.request(dt, layer), bridge_port)
                        asked_at[key] = now
        r, _, _ = select.select(list(socks), [], [], 0.05)
        for s in r:
            data, src = s.recvfrom(65535)
            log.write(json.dumps({"t_ns": time.perf_counter_ns(), "dir": "in",
                                  "port": socks[s], "src": src[0], "hex": data.hex()}) + "\n")
            if len(data) < 24 or data[4:7] != b"TCN":
                counts[("in", "not TCNet")] += 1
                continue
            t = data[7]
            if data[8:15] == b"PSYIGHT":
                continue  # Our own opt-in, looped back.
            name = TYPE_NAMES.get(t, t)
            counts[("in", name)] += 1
            if (t, socks[s]) not in first_seen:
                first_seen.add((t, socks[s]))
                print(f"  first {name} ({t}) on {socks[s]} from {src[0]}, {len(data)} bytes")
            if t == 2 and len(data) >= 28:
                bridge_port = struct.unpack_from("<H", data, 26)[0]
            elif t == 5 and len(data) >= 82:
                layers = {i + 1: struct.unpack_from("<I", data, 50 + 4 * i)[0]
                          for i in range(8) if data[34 + i] and
                          struct.unpack_from("<I", data, 50 + 4 * i)[0]}
            elif t in (200, 13) and len(data) >= 26:
                answered.add((data[25], data[24], layers.get(data[25])))
        if now >= next_summary:
            print(f"--- {datetime.now():%H:%M:%S}: bridge listener {bridge_port}, layers {layers}, "
                  + ", ".join(f"{d} {n}: {c}" for (d, n), c in sorted(counts.items(), key=str)))
            next_summary = now + 5.0
    log.close()
    print(f"done: {path}")


if __name__ == "__main__":
    main()
