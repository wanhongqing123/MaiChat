"""Run with Python 3.11+ on Windows x64: script DLL_PATH udp|tcp.
Use only a synthetic fixed image and opaque bytes. No screen capture or input
injection. This minimal TURN fixture only routes in memory between allocations
from this host. It does not forward to external destinations.
"""
import struct, socket, select, threading, hashlib, hmac, secrets

def pack(pattern, *args):
    return struct.pack('!' + pattern, *args)

def attr(kind, data):
    return pack('HH', kind, len(data)) + data + bytes(-len(data) % 4)
cookie = 554869826

def addr(ip, port):
    return pack('HHI', 1, port ^ cookie >> 16, int.from_bytes(socket.inet_aton(ip), 'big') ^ cookie)

def msg(kind, tid, attrs, key=None):
    head = pack('HHI', kind, len(attrs) + (24 if key else 0), cookie) + tid
    return head + attrs + (attr(8, hmac.digest(key, head + attrs, 'sha1')) if key else b'')

class Relay:

    def __init__(self, ip, tcp):
        self.ip, self.tcp = (ip, tcp)
        self.s = socket.socket(socket.AF_INET, socket.SOCK_STREAM if tcp else socket.SOCK_DGRAM)
        self.s.bind((ip, 0))
        if tcp:
            self.s.listen()
        self.url = ('turn:%s:%d?transport=%s' % (ip, self.s.getsockname()[1], 'tcp' if tcp else 'udp')).encode()
        self.peers = {}
        self.routes = {}
        self.buffers = {}
        self.channels = {}
        self.count = 0
        self.pwd = secrets.token_hex(8).encode()
        self.key = hashlib.md5(b'isolate:fixture:' + self.pwd).digest()
        self.stopping = False
        self.thread = threading.Thread(target=self.run, daemon=True)
        self.thread.start()

    def stop(self):
        self.stopping = True
        self.thread.join()
        self.s.close()
        for s in self.buffers:
            s.close()

    def send(self, p, data):
        if self.tcp:
            p.sendall(data + bytes(-len(data) % 4))
        else:
            self.s.sendto(data, p)

    def forward(self, p, target, data):
        if p not in self.peers or target not in self.routes:
            return
        self.count += 1
        dest = self.routes[target]
        for (client, ch), peer in self.channels.items():
            if client == dest and peer == self.peers[p]:
                self.send(dest, pack('HH', ch, len(data)) + data)
                return
        self.send(dest, msg(23, secrets.token_bytes(12), attr(18, self.peers[p]) + attr(19, data)))

    def handle(self, p, buf):
        kind, n = struct.unpack_from('!HH', buf)
        if kind >= 16384:
            return self.forward(p, self.channels.get((p, kind)), buf[4:4 + n])
        tid = buf[8:20]
        attrs = {}
        pos = 20
        while pos < len(buf):
            k, size = struct.unpack_from('!HH', buf, pos)
            attrs[k] = buf[pos + 4:pos + 4 + size]
            if k == 8:
                if msg(kind, tid, buf[20:pos], self.key)[-20:] != attrs[8]:
                    return
                break
            pos += 4 + size + -size % 4
        if kind == 22:
            return self.forward(p, attrs[18], attrs[19])
        if 8 not in attrs:
            return self.send(p, msg(kind | 272, tid, attr(9, b'\x00\x00\x04\x01Unauthorized') + attr(20, b'fixture') + attr(21, b'local-only')))
        result = b''
        if kind == 3:
            a = addr(self.ip, 48000 + len(self.peers))
            self.peers[p] = a
            self.routes[a] = p
            result = attr(22, a) + attr(32, addr(*(p.getpeername() if self.tcp else p))) + attr(13, pack('I', 600))
        elif kind == 4:
            result = attr(13, attrs[13])
        elif kind == 9:
            self.channels[p, int.from_bytes(attrs[12][:2], 'big')] = attrs[18]
        elif kind != 8:
            raise ValueError(kind)
        self.send(p, msg(kind | 256, tid, result, self.key))

    def run(self):
        while not self.stopping:
            for s in select.select([self.s, *self.buffers], [], [], 0.05)[0]:
                if self.stopping:
                    return
                if not self.tcp:
                    buf, p = s.recvfrom(65536)
                    if p[0] == self.ip:
                        self.handle(p, buf)
                elif s is self.s:
                    conn, p = s.accept()
                    if p[0] == self.ip:
                        self.buffers[conn] = b''
                    else:
                        conn.close()
                else:
                    chunk = s.recv(65536)
                    if not chunk:
                        del self.buffers[s]
                        s.close()
                        continue
                    buf = self.buffers[s] + chunk
                    while len(buf) >= 4:
                        kind, n = struct.unpack_from('!HH', buf)
                        size = (4 if kind >= 16384 else 20) + n
                        if len(buf) < size + -size % 4:
                            break
                        self.handle(s, buf[:size])
                        buf = buf[size + -size % 4:]
                    self.buffers[s] = buf
import ctypes as c, time, queue, sys
from pathlib import Path
if not __debug__ or len(sys.argv) != 3 or sys.argv[2] not in ('udp', 'tcp'):
    raise SystemExit('Expected DLL path and udp or tcp (without -O)')
dll = c.CDLL(str(Path(sys.argv[1]).resolve()))
P = c.c_void_p
I = c.c_int
S = c.c_char_p
cb = c.CFUNCTYPE(None, P, I, P, I, I)

class Turn(c.Structure):
    _fields_ = [('url', S), ('user', S), ('pwd', S)]
dll.mcStart.argtypes = [I, c.POINTER(Turn), I, cb, P]
dll.mcStart.restype = P
dll.mcStop.argtypes = [P]
dll.mcDescription.argtypes = [P, S]
dll.mcFrame.argtypes = [P, S, I, I]
dll.mcSend.argtypes = [P, I, S, I]
q = queue.Queue()

@cb
def receive(pid, t, data, a, b):
    q.put((pid, t, c.string_at(data, a * b * 4 if t == 4 else a) if data else None))
import socket
relay = Relay(socket.gethostbyname(socket.gethostname()), sys.argv[2] == 'tcp')
turn = Turn(relay.url, b'isolate', relay.pwd)
peers = {}
ready = set()
received = set()
sdps = set()
start = time.monotonic()
pixels = bytes([10, 100, 200, 255]) * (640 * 360)
next_frame = 0
try:
    invalid = Turn(b'stun:127.0.0.1:12345', b'isolate', relay.pwd)
    assert not dll.mcStart(0, c.byref(invalid), 1, receive, 1)
    for i in (1, 2):
        p = dll.mcStart(i == 2, c.byref(turn), 1, receive, i)
        assert p
        peers[i] = p
    while time.monotonic() - start < 12:
        if len(ready) == 2 and time.monotonic() >= next_frame:
            dll.mcFrame(peers[2], pixels, 640, 360)
            next_frame = time.monotonic() + 0.1
        try:
            pid, t, data = q.get(timeout=0.05)
        except queue.Empty:
            continue
        if t == 1:
            assert pid not in sdps and b'm=audio' not in data
            candidates = [s for s in data.splitlines() if s.startswith(b'a=candidate:')]
            assert candidates and all((b' typ relay' in s for s in candidates))
            if pid == 1:
                offer = data
            sdps.add(pid)
            print('relay only', pid, len(candidates))
            dll.mcDescription(peers[3 - pid], data)
        elif t == 5:
            ready.add(pid)
            if len(ready) == 2:
                for k in (2, 3):
                    assert dll.mcSend(peers[1], k, bytes([0, k, 255]), 3)
        elif t == 4:
            assert pid == 1
            assert all((abs(u - v) < 15 for u, v in zip(data[:3], pixels[:3])))
            received.add(4)
        elif t in (2, 3):
            assert pid == 2 and data == bytes([0, t, 255])
            received.add(t)
        else:
            raise RuntimeError((pid, t))
        if received == {2, 3, 4}:
            break
    assert received == {2, 3, 4} and sdps == {1, 2} and relay.count
    invalid_peer = dll.mcStart(1, c.byref(turn), 1, receive, 3)
    assert invalid_peer
    peers[3] = invalid_peer
    dll.mcDescription(invalid_peer, offer.replace(b' typ relay', b' typ host'))
    while True:
        pid, t, _ = q.get(timeout=3)
        if pid == 3:
            assert t == 6
            break
    print('PASS static frame + binary 2,3', sys.argv[2], relay.count, round(time.monotonic() - start, 3))
finally:
    print('allocations', len(relay.peers))
    relay.stop()
    for p in peers.values():
        dll.mcStop(p)
