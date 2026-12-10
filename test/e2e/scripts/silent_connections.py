"""Hold connections open without ever speaking, and time when the peer closes them.

Run inside the client Server's namespace. Connects <count> sockets to
<address>, either <host>:<port> over TCP or the absolute path of a unix
socket, sends nothing, and waits up to <timeout> seconds for the remote side
to close each one. Prints a JSON summary with the seconds after which each
socket was closed by the peer (null when it was still open at the timeout).

Usage: silent_connections.py <address> <count> <timeout>
"""

import json
import select
import socket
import sys
import time


def main() -> None:
    address, count, timeout = sys.argv[1], int(sys.argv[2]), float(sys.argv[3])
    started = time.monotonic()
    sockets = [connect(address) for _ in range(count)]
    closed_after = [None] * count
    while None in closed_after and time.monotonic() - started < timeout:
        waiting = [sock for index, sock in enumerate(sockets) if closed_after[index] is None]
        readable, _, _ = select.select(waiting, [], [], 0.1)
        for sock in readable:
            if not peer_closed(sock):
                continue
            closed_after[sockets.index(sock)] = round(time.monotonic() - started, 2)
    print(json.dumps({"closed_after": closed_after}))


def connect(address: str) -> socket.socket:
    if address.startswith("/"):
        sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        sock.connect(address)
        return sock
    host, port = address.rsplit(":", 1)
    return socket.create_connection((host, int(port)))


def peer_closed(sock: socket.socket) -> bool:
    try:
        return sock.recv(4096) == b""
    except ConnectionError:
        return True


if __name__ == "__main__":
    main()
