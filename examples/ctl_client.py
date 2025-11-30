#!/usr/bin/env python3
"""Minimal Python 3 client for iusb-serial's --ctl JSON socket and --unix data socket.

Start the L1 daemon on iOS first:
  iusb-serial --reconnect --dtr keep --rts keep \
      --unix /tmp/iuh-data.sock --ctl /tmp/iuh-ctl.sock

Then run:
  python3 examples/ctl_client.py /tmp/iuh-ctl.sock /tmp/iuh-data.sock
"""

import json
import socket
import sys


def ctl_rpc(ctl_path: str, payload: dict) -> dict:
    with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as s:
        s.settimeout(3.0)
        s.connect(ctl_path)
        s.sendall((json.dumps(payload) + "\n").encode("utf-8"))
        line = s.makefile("r", encoding="utf-8").readline()
        return json.loads(line)


def main() -> int:
    if len(sys.argv) < 2:
        print(f"Usage: {sys.argv[0]} <ctl_sock> [data_sock]", file=sys.stderr)
        return 2

    ctl_path = sys.argv[1]
    data_path = sys.argv[2] if len(sys.argv) > 2 else None

    print("Status:", json.dumps(ctl_rpc(ctl_path, {"cmd": "status"}), indent=2))

    if data_path:
        with socket.socket(socket.AF_UNIX, socket.SOCK_STREAM) as ds:
            ds.settimeout(2.0)
            ds.connect(data_path)
            ds.sendall(b"\r\n")
            try:
                chunk = ds.recv(4096)
                print(f"RX ({len(chunk)} bytes):", chunk)
            except socket.timeout:
                print("RX: (timeout, no bytes received)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
