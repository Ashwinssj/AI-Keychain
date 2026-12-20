"""Zero-config discovery.

When the keychain can't reach its saved server it broadcasts ``AIKC?`` on UDP
port 8766. This responder answers with a unicast ``AIKC! ws=<port>``, so the
keychain learns the phone's IP automatically — even when the hotspot hands
out a different address. (Query/response works on Android hotspots, where a
server-side broadcast beacon would often leave through mobile data instead.)
"""

from __future__ import annotations

import asyncio
import socket

from .config import CONFIG
from .hub import HUB


class _Responder(asyncio.DatagramProtocol):
    def connection_made(self, transport):
        self.transport = transport

    def datagram_received(self, data, addr):
        if not data.startswith(b"AIKC?"):
            return
        reply = f"AIKC! ws={CONFIG.ws_port} http={CONFIG.http_port} name={socket.gethostname()}"
        self.transport.sendto(reply.encode(), addr)
        if HUB.device is None:
            HUB.log("discovery", f"answered keychain at {addr[0]}")


async def start_discovery() -> asyncio.DatagramTransport | None:
    loop = asyncio.get_running_loop()
    try:
        transport, _ = await loop.create_datagram_endpoint(
            _Responder, local_addr=("0.0.0.0", CONFIG.discovery_port),
            allow_broadcast=True, reuse_port=hasattr(socket, "SO_REUSEPORT"))
        return transport
    except OSError as exc:
        HUB.log("discovery", f"UDP {CONFIG.discovery_port} unavailable: {exc}", "warn")
        return None


def lan_addresses() -> list[str]:
    """Best-effort list of this machine's IPv4 addresses (for the banner/app)."""
    ips: list[str] = []
    try:
        s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        s.connect(("10.255.255.255", 1))  # no packet is sent
        ips.append(s.getsockname()[0])
        s.close()
    except OSError:
        pass
    try:
        for info in socket.getaddrinfo(socket.gethostname(), None, socket.AF_INET):
            ip = info[4][0]
            if ip not in ips and not ip.startswith("127."):
                ips.append(ip)
    except OSError:
        pass
    return ips or ["127.0.0.1"]
