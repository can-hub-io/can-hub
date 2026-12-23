"""LiveView: the WebSocket a browser opens to watch one bus.

A read-only WebSocket client over a plain socket: the handshake with the session
cookie, and the unmasked text messages the daemon pushes. The bench needs
nothing else from the protocol.
"""

from __future__ import annotations

import base64
import json
import os
import socket
import struct
import time
from urllib.parse import urlencode, urlsplit

from .rest import RestClient

TEXT_OPCODE = 0x1
SWITCHING_PROTOCOLS = b"HTTP/1.1 101"
CONNECT_TIMEOUT = 5.0


class LiveView:
    def __init__(self, stream: socket.socket):
        self._stream = stream

    @classmethod
    def open(cls, rest: RestClient, agent_name: str, interface_name: str, filters: str = "") -> "LiveView":
        address = urlsplit(rest.base_url)
        stream = socket.create_connection((address.hostname, address.port), CONNECT_TIMEOUT)
        view = cls(stream)
        query = urlencode({"agentName": agent_name, "interfaceName": interface_name, "filters": filters})
        view._handshake(address.netloc, f"/api/frames/ws?{query}", rest.session.cookies.get_dict())
        return view

    def batches(self, timeout: float):
        """Yield every batch until `timeout` runs out."""
        deadline = time.monotonic() + timeout
        while (left := deadline - time.monotonic()) > 0:
            self._stream.settimeout(left)
            try:
                yield self._read_batch()
            except TimeoutError:
                return

    def close(self) -> None:
        self._stream.close()

    def _handshake(self, host: str, path: str, cookies: dict[str, str]) -> None:
        cookie = "; ".join(f"{name}={value}" for name, value in cookies.items())
        key = base64.b64encode(os.urandom(16)).decode()
        self._stream.sendall(
            (
                f"GET {path} HTTP/1.1\r\nHost: {host}\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                f"Sec-WebSocket-Key: {key}\r\nSec-WebSocket-Version: 13\r\nCookie: {cookie}\r\n\r\n"
            ).encode()
        )
        response = b""
        while not response.endswith(b"\r\n\r\n"):
            response += self._read_exactly(1)
        if not response.startswith(SWITCHING_PROTOCOLS):
            raise RuntimeError(f"live view refused: {response.decode(errors='replace')}")

    def _read_batch(self) -> dict:
        first, length = self._read_exactly(2)
        if length == 126:
            length = struct.unpack(">H", self._read_exactly(2))[0]
        elif length == 127:
            length = struct.unpack(">Q", self._read_exactly(8))[0]
        payload = self._read_exactly(length)
        if first & 0x0F != TEXT_OPCODE:
            raise RuntimeError(f"live view closed: {payload[2:].decode(errors='replace')}")
        return json.loads(payload)

    def _read_exactly(self, size: int) -> bytes:
        data = b""
        while len(data) < size:
            chunk = self._stream.recv(size - len(data))
            if not chunk:
                raise ConnectionError("live view connection closed")
            data += chunk
        return data
