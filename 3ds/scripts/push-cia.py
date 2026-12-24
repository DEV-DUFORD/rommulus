#!/usr/bin/env python3
"""Push a .cia file directly to FBI's 'Remote Install -> Receive URLs over the network' on a 3DS."""
import http.server
import os
import socket
import struct
import sys
import threading
import urllib.parse


def detect_lan_ip(target_ip: str) -> str:
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        s.connect((target_ip, 5000))
        return s.getsockname()[0]
    finally:
        s.close()


def main() -> int:
    if len(sys.argv) < 2:
        print(f"Usage: {sys.argv[0]} <3ds-ip> [path/to/RomMulus.cia]", file=sys.stderr)
        return 1

    target_ip = sys.argv[1]
    cia_path = os.path.abspath(sys.argv[2] if len(sys.argv) > 2 else "3ds/dist/RomMulus.cia")
    if not os.path.isfile(cia_path):
        print(f"File not found: {cia_path}", file=sys.stderr)
        return 1

    directory = os.path.dirname(cia_path)
    filename = os.path.basename(cia_path)
    local_ip = detect_lan_ip(target_ip)

    class QuietHandler(http.server.SimpleHTTPRequestHandler):
        def __init__(self, *args, **kwargs):
            super().__init__(*args, directory=directory, **kwargs)

        def log_message(self, fmt, *args):
            print(f"[HTTP] {self.address_string()} - {fmt % args}", flush=True)

    server = http.server.ThreadingHTTPServer(("0.0.0.0", 0), QuietHandler)
    port = server.server_address[1]
    t = threading.Thread(target=server.serve_forever, daemon=True)
    t.start()

    url = f"http://{local_ip}:{port}/{urllib.parse.quote(filename)}"
    payload = url.encode("utf-8")
    print(f"Sending {url} to FBI at {target_ip}:5000 ...", flush=True)

    try:
        with socket.create_connection((target_ip, 5000), timeout=15) as sock:
            sock.sendall(struct.pack("!I", len(payload)) + payload)
            print("Sent! Accept the install prompt on your 3DS (waiting for FBI to finish)...", flush=True)
            sock.settimeout(300)
            ack = sock.recv(1)
            print(f"FBI finished (ack={ack!r}).", flush=True)
    finally:
        server.shutdown()
        server.server_close()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
