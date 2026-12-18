"""Two viewers share the ingress without sharing their UDP reply path."""
import socket
import threading
import unittest
from udp import serve


class RelayTest(unittest.TestCase):
    def test_isolation(self):
        def endpoint():
            sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
            self.addCleanup(sock.close)
            sock.bind(('127.0.0.1', 0))
            sock.settimeout(1)
            return sock
        a, b, viewer1, viewer2 = [endpoint() for _ in range(4)]
        stop = threading.Event()
        worker = threading.Thread(target=serve, args=(b, a.getsockname(), stop.is_set))
        worker.start()
        try:
            dest = b.getsockname()
            # A path probe must not allocate or forward upstream. The next
            # upstream packet must still be the Initial checked below.
            probe = b'\x19MP1' + bytes(range(12)) + b'\0'
            viewer1.sendto(probe, dest)
            self.assertEqual(viewer1.recvfrom(4096), (b'\x19MR1' + probe[4:], dest))
            viewer1.sendto(b'not a QUIC initial', dest)
            hello = b'\xc0\0\0\0\1' + bytes(1195)
            paths = []
            for viewer in (viewer1, viewer2):
                viewer.sendto(hello, dest)
                packet, source = a.recvfrom(4096)
                self.assertEqual(packet, hello)
                paths.append(source)
            self.assertNotEqual(*paths)
            for viewer, source in zip((viewer1, viewer2), paths):
                repair = b'\x19MF1' + bytes(100)
                viewer.sendto(repair, dest)
                self.assertEqual(a.recvfrom(4096), (repair, source))
            for index in (1, 0):
                a.sendto(bytes([index]), paths[index])
            for index, viewer in enumerate((viewer1, viewer2)):
                self.assertEqual(viewer.recvfrom(4096), (bytes([index]), dest))
        finally:
            stop.set()
            worker.join(2)
        self.assertFalse(worker.is_alive())


if __name__ == '__main__':
    unittest.main()
