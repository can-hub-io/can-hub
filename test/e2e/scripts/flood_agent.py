"""Register as an agent over plain TCP, then write frames as fast as the hub reads them.

A real agent is paced by its CAN bus; this one never pauses, so its socket on
the hub always has more to read. Runs until it is killed.

Usage: flood_agent.py <host> <port> <agent-name>
"""

import socket
import struct
import sys

HELLO, REGISTER, FRAME = 0x01, 0x02, 0x40
ROLE_AGENT = 1
CAN_ID = 0x100
FRAMES_PER_WRITE = 2000


def main() -> None:
    host, port, name = sys.argv[1], int(sys.argv[2]), sys.argv[3]
    hub = socket.create_connection((host, port))
    hub.sendall(message(HELLO, struct.pack("<BBxxI64s", 0, ROLE_AGENT, 0, b"")))
    hub.sendall(message(REGISTER, struct.pack("<128sBBH256s", name.encode(), 1, 0, 0, b"flood")))
    hub.recv(4096)
    print("flooding", flush=True)
    burst = message(FRAME, struct.pack("<IQBBBB8s", CAN_ID, 0, 0, 8, 0, 0, b"")) * FRAMES_PER_WRITE
    while True:
        hub.sendall(burst)


def message(message_type: int, body: bytes) -> bytes:
    return struct.pack("<BBH", message_type, 0, len(body)) + body


if __name__ == "__main__":
    main()
