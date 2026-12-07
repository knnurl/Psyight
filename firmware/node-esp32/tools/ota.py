"""Sends firmware to a Psyight ESP32 node over the network (the node's src/ota.h).

    python tools/ota.py <node address> <firmware.bin> [--password P] [--port 3232]

PlatformIO runs it for `pio run -e ota -t upload --upload-port <node address>`. The password is
the node's ota_password: --password, else the PSYIGHT_OTA_PASSWORD environment variable, else the
default "psyight-node". It never crosses the network: the node sends a nonce and this proves the
password with HMAC-SHA256(password, "nonce:size:sha256"). The node checks the image's SHA-256,
writes it into its other app slot and reboots into it; if the new firmware crashes or has no
network within 2 minutes, the node goes back to the previous one.

Standard library only.
"""

import argparse
import hashlib
import hmac
import os
import socket
import sys
import time

DEFAULT_PASSWORD = "psyight-node"


def read_line(sock, limit=200):
    data = b""
    while not data.endswith(b"\n"):
        chunk = sock.recv(1)
        if not chunk:
            raise ConnectionError("the node closed the connection")
        data += chunk
        if len(data) > limit:
            raise ConnectionError("the node sent too long a line")
    return data.decode("ascii", "replace").strip()


def send(host, image, password, port=3232, out=sys.stdout):
    digest = hashlib.sha256(image).hexdigest()
    with socket.create_connection((host, port), timeout=10) as sock:
        hello = read_line(sock).split()
        if len(hello) != 3 or hello[0] != "PSYIGHT-OTA" or hello[1] != "1":
            raise ConnectionError(f"not a Psyight node's update service: {' '.join(hello)!r}")
        nonce = hello[2]
        proof = hmac.new(password.encode(), f"{nonce}:{len(image)}:{digest}".encode(),
                         hashlib.sha256).hexdigest()
        sock.sendall(f"{len(image)} {digest} {proof}\n".encode())
        sock.settimeout(60)  # The node erases its slot first: a few seconds.
        answer = read_line(sock)
        if answer != "OK":
            raise RuntimeError(answer)
        start = time.monotonic()
        sent = 0
        step = max(1, len(image) // 20)
        while sent < len(image):
            n = sock.send(image[sent:sent + 4096])
            sent += n
            if sent // step != (sent - n) // step or sent == len(image):
                out.write(f"\r  {100 * sent // len(image):3d}% of {len(image)} bytes")
                out.flush()
        out.write(f" in {time.monotonic() - start:.1f} s\n")
        answer = read_line(sock)
        if answer != "DONE":
            raise RuntimeError(answer)


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("host")
    ap.add_argument("firmware")
    ap.add_argument("--password", default=os.environ.get("PSYIGHT_OTA_PASSWORD", DEFAULT_PASSWORD))
    ap.add_argument("--port", type=int, default=3232)
    a = ap.parse_args()
    with open(a.firmware, "rb") as f:
        image = f.read()
    print(f"Sending {a.firmware} ({len(image)} bytes) to {a.host}:{a.port}")
    try:
        send(a.host, image, a.password, a.port)
    except (OSError, ConnectionError, RuntimeError) as e:
        sys.exit(f"Update failed: {e}")
    print("Done: the node reboots into the new firmware and confirms it once its network is up.")


if __name__ == "__main__":
    main()
