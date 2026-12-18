"""Fixed-destination QUIC relay. The socket belongs to systemd, TLS to the writer."""
import ipaddress
import os
import selectors
import socket
import sys
import time
from collections import OrderedDict

MAX_PEERS = 512
MAX_PER_IP = 48
IDLE = 90
MAX_PACKET = 4096


def serve(public, target, stopping=lambda: False):
    # One connected upstream socket per client path. The kernel rejects
    # replies not originating from the configured primary and UDP port.
    peers = OrderedDict()
    counts = {}
    poll = selectors.DefaultSelector()
    public.setblocking(False)
    poll.register(public, selectors.EVENT_READ)
    window, created, probes = 0, 0, 0

    def retire(address):
        upstream, _ = peers.pop(address)
        poll.unregister(upstream)
        upstream.close()
        counts[address[0]] -= 1
        if counts[address[0]] == 0:
            del counts[address[0]]

    try:
        while not stopping():
            now = time.monotonic()
            while peers:
                first = next(iter(peers))
                if now - peers[first][1] < IDLE:
                    break
                retire(first)
            if now >= window:
                window, created, probes = now + 1, 0, 0
            for key, _ in poll.select(1):
                try:
                    if key.fileobj is public:
                        data, client = public.recvfrom(MAX_PACKET + 1)
                        if not data or len(data) > MAX_PACKET:
                            continue
                        # Same size and wire format as MaiSessionProbePacket.h.
                        # Sample this ingress without opening a path upstream.
                        if len(data) == 17 and data[:4] == b'\x19MP1' and data[-1] == 0:
                            if probes < 512 and client != target:
                                probes += 1
                                load = len(peers) * 100 // MAX_PEERS
                                public.sendto(b'\x19MR1' + data[4:16] + bytes([load]), client)
                            continue
                        if client not in peers:
                            # Only an Initial can allocate state. Ignore stray
                            # repair symbols, expired flows and spoofed replies.
                            if (len(data) < 1200 or data[0] & 0xf0 != 0xc0
                                    or data[1:5] != b'\0\0\0\1' or client == target
                                    or len(peers) >= MAX_PEERS or created >= 64
                                    or counts.get(client[0], 0) >= MAX_PER_IP):
                                continue
                            upstream = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
                            try:
                                upstream.setblocking(False)
                                upstream.connect(target)
                                poll.register(upstream, selectors.EVENT_READ, client)
                            except Exception:
                                upstream.close()
                                raise
                            counts[client[0]] = counts.get(client[0], 0) + 1
                            created += 1
                        else:
                            upstream = peers[client][0]
                        peers[client] = (upstream, now)
                        peers.move_to_end(client)
                        upstream.send(data)
                    else:
                        data = key.fileobj.recv(MAX_PACKET + 1)
                        if 0 < len(data) <= MAX_PACKET:
                            public.sendto(data, key.data)
                except OSError:
                    # Congestion or an unreachable peer affects only this
                    # datagram. The authenticated QUIC endpoints own recovery.
                    continue
    finally:
        for address in list(peers):
            retire(address)
        poll.close()


if __name__ == '__main__':
    if os.getenv('LISTEN_PID') != str(os.getpid()) or os.getenv('LISTEN_FDS') != '1':
        sys.exit('Expected a single systemd UDP socket')
    primary = str(ipaddress.IPv4Address(sys.argv[1]))
    with socket.socket(fileno=3) as listener:
        serve(listener, (primary, 443))
