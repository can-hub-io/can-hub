"""Write a numbered sequence as fast as the hub takes it on a reliable channel.

Usage: reliable_write.py <hub url> <agent/iface> <can-id-hex> <count>
"""

import sys
import tempfile

import can
from canhub.bus import CanHubBus

SEND_TIMEOUT_S = 10.0


def main() -> None:
    url, channel, can_id, count = sys.argv[1], sys.argv[2], int(sys.argv[3], 16), int(sys.argv[4])

    bus = CanHubBus(channel, url=url, state_dir=tempfile.mkdtemp(), reliable=True)
    for sequence in range(count):
        data = sequence.to_bytes(8, "big")
        bus.send(can.Message(arbitration_id=can_id, is_extended_id=False, data=data), timeout=SEND_TIMEOUT_S)
    print(f"sent {count}", flush=True)
    while True:
        bus.recv(1.0)


if __name__ == "__main__":
    main()
