#!/usr/bin/env python3
"""Exercise the iOS player's network sources on loopback, without user media."""
import argparse
from contextlib import contextmanager, suppress
import os
from pathlib import Path
import plistlib
import runpy
import socket
import socketserver
import struct
import subprocess
import tempfile
import threading
import time

hls = runpy.run_path(str(Path(__file__).with_name("test-ffplay-hls.py")))
sim = hls["sim"]
HOST = "127.0.0.1"


@contextmanager
def source(scheme, media):
    if scheme in ("rtmp", "udp"):
        with socket.socket(type=socket.SOCK_STREAM if scheme == "rtmp" else socket.SOCK_DGRAM) as sock:
            sock.bind((HOST, 0))
            port = sock.getsockname()[1]
        url = f"rtmp://{HOST}:{port}/live/video"
        if scheme == "rtmp":
            args = ["-f", "flv", "-listen", "1", url]
        else:
            url = f"udp://@:{port}"
            args = ["-f", "mpegts", f"udp://{HOST}:{port}?pkt_size=1316"]
        with subprocess.Popen(["ffmpeg", "-nostdin", "-loglevel", "error", "-re",
                               "-stream_loop", "-1", "-i", str(media / "video.mp4"),
                               "-c", "copy", *args], stderr=subprocess.DEVNULL) as sender:
            try:
                time.sleep(0.4)
                assert sender.poll() is None, "media source exited"
                yield url
            finally:
                sender.terminate()
        return

    handler = Ftp if scheme == "ftp" else Rtsp
    with socketserver.ThreadingTCPServer((HOST, 0), handler) as server:
        server.daemon_threads = True
        server.media = media
        server.udp_only = scheme == "rtsp-udp"
        scheme = scheme.split("-")[0]
        threading.Thread(target=server.serve_forever, daemon=True).start()
        try:
            path = "video.mp4" if scheme == "ftp" else "camera"
            yield f"{scheme}://{HOST}:{server.server_address[1]}/{path}"
        finally:
            server.shutdown()


def exercise(device, bundle, output, name, url, idle=False):
    work = Path(sim("get_app_container", device, bundle, "data")) / "tmp/ffplay-agent-dock-test"
    work.mkdir(parents=True, exist_ok=True)
    signal = work / "close"
    signal.unlink(missing_ok=True)
    log = output / (name + ".log")

    def wait(marker, timeout):
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            if log.exists() and marker in log.read_bytes():
                return
            time.sleep(0.1)
        raise AssertionError(f"{name}: missing {marker}")

    subprocess.run(["xcrun", "simctl", "launch", "--stderr=" + str(log), device, bundle,
                    "--ai-ui-test", "--ffplay-agent-dock-ui-test", "--ffplay-test-close"],
                   env=dict(os.environ, SIMCTL_CHILD_MAICHAT_FFPLAY_TEST_INPUT=url), check=True)
    try:
        if idle:
            time.sleep(2)
        else:
            wait(b"[FFplayFrame] 320x180", 15)
            wait(b"[FFplayFrame] presented=100", 15)
            # Verify that the synthetic color bars reached the display, even
            # when simulator startup delays the first Metal presentation.
            shot = output / (name + ".png")
            sim("io", device, "screenshot", str(shot))
            pixels = subprocess.check_output([
                "ffmpeg", "-nostdin", "-loglevel", "error", "-i", str(shot),
                "-vf", "crop=iw:ih/6:0:ih/5,scale=32:8", "-pix_fmt", "rgb24",
                "-f", "rawvideo", "-"])
            if not any(max(pixels[i:i+3]) - min(pixels[i:i+3]) > 100
                       for i in range(0, len(pixels), 3)):
                raise AssertionError(f"{name}: no test pattern visible")
        signal.touch()
        wait(b"[FFplayTest] closed", 5)
        print(name, "PASS", flush=True)
    finally:
        sim("terminate", device, bundle)
        signal.unlink(missing_ok=True)


class Ftp(socketserver.StreamRequestHandler):
    """Anonymous passive FTP for a single fixed fixture. Never resolve client paths."""

    def handle(self):
        # Closing the player can also reset the passive control connection.
        with suppress(ConnectionError):
            self.serve_video()

    def serve_video(self):
        def reply(line):
            self.wfile.write((line + "\r\n").encode())

        data = (self.server.media / "video.mp4").read_bytes()
        with socket.create_server((HOST, 0)) as listener:
            listener.settimeout(5)
            offset = 0
            reply("220 Ready")
            for line in self.rfile:
                command, _, arg = line.decode().strip().partition(" ")
                if command == "EPSV":
                    reply(f"229 Entering Extended Passive Mode (|||{listener.getsockname()[1]}|)")
                elif command == "REST":
                    offset = int(arg)
                    reply("350 Restart")
                elif command == "RETR":
                    reply("150 Opening")
                    with listener.accept()[0] as conn:
                        conn.sendall(data[offset:])
                    reply("226 Complete")
                elif command == "QUIT":
                    reply("221 Bye")
                    return
                else:
                    reply({"USER": "331 Password", "PASS": "230 Logged in", "TYPE": "200 OK",
                           "SIZE": f"213 {len(data)}", "PWD": '257 "/"', "FEAT": "211 No features",
                           "ABOR": "226 Aborted"}.get(command, "502 Unsupported"))


class Rtsp(socketserver.StreamRequestHandler):
    """Camera with interleaved RTP or UDP-only transport negotiation."""

    def handle(self):
        base = f"rtsp://{HOST}:{self.server.server_address[1]}/camera/"
        udp_port = None
        for request in self.rfile:
            method = request.split()[0]
            headers = {}
            for line in self.rfile:
                if not line.strip():
                    break
                key, value = line.decode().strip().split(":", 1)
                headers[key.lower()] = value.strip()
            body = ""
            response = f"RTSP/1.0 200 OK\r\nCSeq: {headers['cseq']}\r\n"
            if method == b"OPTIONS":
                response += "Public: OPTIONS, DESCRIBE, SETUP, PLAY, TEARDOWN\r\n"
            elif method == b"DESCRIBE":
                response += f"Content-Type: application/sdp\r\nContent-Base: {base}\r\n"
                body = ("v=0\r\no=- 1 1 IN IP4 127.0.0.1\r\ns=Camera\r\nc=IN IP4 127.0.0.1\r\n"
                        "t=0 0\r\na=control:*\r\nm=video 0 RTP/AVP 96\r\na=rtpmap:96 H264/90000\r\n"
                        "a=fmtp:96 packetization-mode=1\r\na=control:trackID=0\r\n")
            else:
                response += "Session: 123456\r\n"
                if method == b"SETUP":
                    transport = headers["transport"]
                    if self.server.udp_only:
                        if "RTP/AVP/TCP" in transport:
                            self.wfile.write(("RTSP/1.0 461 Unsupported Transport\r\n"
                                              f"CSeq: {headers['cseq']}\r\n\r\n").encode())
                            continue
                        udp_port = int(transport.split("client_port=")[1].split("-")[0])
                    else:
                        assert "RTP/AVP/TCP" in transport
                    response += f"Transport: {transport}\r\n"
            self.wfile.write((response + f"Content-Length: {len(body)}\r\n\r\n" + body).encode())
            if method == b"PLAY":
                self.stream(udp_port)
                return

    def stream(self, udp_port):
        with socket.socket(type=socket.SOCK_DGRAM) as rtp:
            rtp.bind((HOST, 0))
            rtp.settimeout(3)
            target = f"rtp://{HOST}:{rtp.getsockname()[1]}"
            with subprocess.Popen(["ffmpeg", "-nostdin", "-loglevel", "error", "-re",
                                   "-i", str(self.server.media / "video.mp4"), "-an",
                                   "-c:v", "copy", "-bsf:v", "h264_mp4toannexb",
                                   "-f", "rtp", target], stdout=subprocess.DEVNULL) as sender:
                try:
                    while True:
                        packet = rtp.recv(65535)
                        if udp_port:
                            rtp.sendto(packet, (HOST, udp_port))
                        else:
                            self.wfile.write(struct.pack("!BBH", 36, 0, len(packet)) + packet)
                except (ConnectionError, socket.timeout):
                    pass
                finally:
                    sender.terminate()


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("app", type=Path, help="Debug simulator MaiChat.app")
    parser.add_argument("output", type=Path, help="New evidence directory")
    parser.add_argument("--runtime", default="com.apple.CoreSimulator.SimRuntime.iOS-26-5")
    args = parser.parse_args()
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    bundle = plistlib.loads((args.app / "Info.plist").read_bytes())["CFBundleIdentifier"]
    device = sim("create", "MaiChat-streams-test", "com.apple.CoreSimulator.SimDeviceType.iPhone-16-Pro",
                 args.runtime)
    try:
        sim("bootstatus", device, "-b")
        sim("install", device, str(args.app.resolve()))
        with tempfile.TemporaryDirectory(prefix="mai-streams-") as temp:
            media = Path(temp)
            hls["prepare_samples"](media)
            for scheme in ("rtsp", "rtsp-udp", "rtmp", "udp", "ftp"):
                with source(scheme, media) as url:
                    exercise(device, bundle, output, scheme, url)
            # Closing an empty UDP receive socket must interrupt probing.
            with socket.socket(type=socket.SOCK_DGRAM) as sock:
                sock.bind((HOST, 0))
                port = sock.getsockname()[1]
            exercise(device, bundle, output, "idle", f"udp://{HOST}:{port}", idle=True)
            work = Path(sim("get_app_container", device, bundle, "data")) / "tmp/ffplay-agent-dock-test"
            (work / "local.mp4").write_bytes((media / "video.mp4").read_bytes())
            exercise(device, bundle, output, "local", "local.mp4")
    finally:
        subprocess.run(["xcrun", "simctl", "shutdown", device], check=False)
        sim("delete", device)


if __name__ == "__main__":
    main()
