#!/usr/bin/env python3
"""Run the Debug iOS player through maichat_play_video on a disposable simulator.

The test only adds its local TLS root to a simulator created here. No public
media, accounts, service credentials or production app data are required.
"""
import argparse
import functools
import http.server
import os
from pathlib import Path
import plistlib
import ssl
import subprocess
import tempfile
import threading
import time


def sim(*args):
    return subprocess.check_output(["xcrun", "simctl", *args], text=True).strip()


def prepare_samples(folder):
    # Generate a known-duration video with independent two-second segments.
    def encode(*args):
        subprocess.run(["ffmpeg", "-loglevel", "error", "-nostdin", *args],
                       cwd=folder, check=True)

    encode("-f", "lavfi", "-i", "testsrc2=size=320x180:rate=25:duration=12",
           "-f", "lavfi", "-i", "sine=frequency=440:duration=12",
           "-c:v", "libx264", "-g", "50", "-sc_threshold", "0", "-c:a", "aac",
           "-movflags", "+faststart", "video.mp4")
    encode("-i", "video.mp4", "-c", "copy", "-hls_time", "2", "-hls_list_size", "0",
           "-hls_segment_filename", "part%d.ts", "index.m3u8")
    encode("-i", "video.mp4", "-c", "copy", "video.flv")
    (folder / "master.m3u8").write_text(
        "#EXTM3U\n#EXT-X-STREAM-INF:BANDWIDTH=600000\nindex.m3u8\n")


def tls_context(folder, device):
    def openssl(*args):
        subprocess.run(["openssl", *args], cwd=folder, check=True, stderr=subprocess.DEVNULL)

    openssl("req", "-new", "-x509", "-nodes", "-newkey", "rsa:2048", "-days", "1",
            "-subj", "/CN=MaiChat HLS fixture CA", "-addext", "basicConstraints=critical,CA:TRUE",
            "-out", "ca.pem", "-keyout", "ca.key")
    openssl("req", "-new", "-nodes", "-newkey", "rsa:2048", "-subj", "/CN=localhost",
            "-keyout", "server.key", "-out", "server.csr")
    (folder / "extensions").write_text(
        "subjectAltName=IP:127.0.0.1,DNS:localhost\nextendedKeyUsage=serverAuth\n")
    openssl("x509", "-req", "-in", "server.csr", "-CA", "ca.pem", "-CAkey", "ca.key",
            "-CAcreateserial", "-out", "server.pem", "-days", "1", "-extfile", "extensions")
    sim("keychain", device, "add-root-cert", str(folder / "ca.pem"))
    context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    context.load_cert_chain(folder / "server.pem", folder / "server.key")
    return context


def exercise(device, app, root, output, scheme):
    release = threading.Event()
    served = set()

    class Media(http.server.SimpleHTTPRequestHandler):
        def do_GET(self):
            name = self.path.split("?")[0]
            if name == "/part4.ts" or name == "/part5.ts":
                if not release.wait(35):
                    return self.send_error(503)
            served.add(name)
            super().do_GET()

        def log_message(self, *_):
            pass

    directory = root / "media"
    handler = functools.partial(Media, directory=str(directory))
    with http.server.ThreadingHTTPServer(("127.0.0.1", 0), handler) as server:
        if scheme == "https":
            context = tls_context(root, device)
            server.socket = context.wrap_socket(server.socket, server_side=True)
        base = f"{scheme}://127.0.0.1:{server.server_port}/"
        threading.Thread(target=server.serve_forever, daemon=True).start()
        data = Path(sim("get_app_container", device, app, "data"))
        work = data / "tmp/ffplay-agent-dock-test"
        work.mkdir(parents=True, exist_ok=True)
        playlist = (directory / "index.m3u8").read_text()
        (work / "segments.m3u8").write_text(playlist.replace("\npart", "\n" + base + "part"))
        (work / "wrapper.m3u8").write_text(
            "#EXTM3U\n#EXT-X-STREAM-INF:BANDWIDTH=600000\n" + base + "master.m3u8?test=1\n")

        def play(label, path, gated=False):
            name = f"{scheme}-{label}"
            err = output / (name + ".log")
            served.clear()
            release.clear()
            env = dict(os.environ, SIMCTL_CHILD_MAICHAT_FFPLAY_TEST_INPUT=path)
            subprocess.run(["xcrun", "simctl", "launch", "--stderr=" + str(err),
                            device, app, "--ai-ui-test", "--ffplay-agent-dock-ui-test"],
                           env=env, check=True, stdout=subprocess.DEVNULL)

            def wait_for(marker):
                deadline = time.monotonic() + 25
                while time.monotonic() < deadline:
                    if err.exists() and marker in err.read_bytes():
                        return
                    time.sleep(0.1)
                raise AssertionError(f"{name}: missing {marker}, requests {sorted(served)}")

            try:
                wait_for(b"[FFplayFrame] 320x180")
                if gated:
                    wait_for(b"[FFplayFrame] presented=100")
                    if "/part0.ts" not in served or any(p in served for p in ("/part4.ts", "/part5.ts")):
                        raise AssertionError(f"{name}: invalid pre-release requests {served}")
                    print(name, "100 frames before tail", sorted(served), flush=True)
                sim("io", device, "screenshot", str(output / (name + ".png")))
                release.set()
                if gated:
                    wait_for(b"[FFplayFrame] presented=200")
                    if "/part4.ts" not in served:
                        raise AssertionError(f"{name}: playback did not resume segment requests")
                print(name, "PASS", flush=True)
            finally:
                release.set()
                sim("terminate", device, app)

        try:
            play("segments", "segments.m3u8", True)
            play("direct", base + "master.m3u8?test=1", True)
            play("wrapper", "wrapper.m3u8", True)
            play("mp4", base + "video.mp4")
            play("flv", base + "video.flv")
        finally:
            release.set()
            server.shutdown()


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("app", type=Path, help="Debug simulator MaiChat.app")
    parser.add_argument("output", type=Path, help="New evidence directory")
    parser.add_argument("--runtime", default="com.apple.CoreSimulator.SimRuntime.iOS-26-5")
    args = parser.parse_args()
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=False)
    bundle = plistlib.loads((args.app / "Info.plist").read_bytes())["CFBundleIdentifier"]
    device = sim("create", "MaiChat-HLS-test", "com.apple.CoreSimulator.SimDeviceType.iPhone-16-Pro", args.runtime)
    try:
        sim("bootstatus", device, "-b")
        sim("install", device, str(args.app.resolve()))
        with tempfile.TemporaryDirectory(prefix="mai-hls-") as temp:
            root = Path(temp)
            (root / "media").mkdir()
            prepare_samples(root / "media")
            for scheme in ("http", "https"):
                exercise(device, bundle, root, output, scheme)
    finally:
        subprocess.run(["xcrun", "simctl", "shutdown", device], check=False)
        sim("delete", device)


if __name__ == "__main__":
    main()
