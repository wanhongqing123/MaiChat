"""Exercise the installed CLI with a disposable home and a local Responses fixture."""

import argparse
import hashlib
import sys
from contextlib import contextmanager
import http.server
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import threading
import time


@contextmanager
def loopback_directory():
    root = Path(tempfile.mkdtemp(prefix="maichat-codex-")).resolve()
    try:
        yield root
    finally:
        # A Windows CLI helper can hold the disposable home open after QTest
        # exits. Retry only sharing violations, never rerun the test or hide
        # other cleanup failures. The normal path has no delay.
        deadline = time.monotonic() + 45
        while True:
            try:
                shutil.rmtree(root)
                break
            except OSError as error:
                remaining = deadline - time.monotonic()
                if getattr(error, "winerror", None) != 32 or remaining <= 0:
                    raise
                time.sleep(min(0.5, remaining))


def run(test, codex, attach, parallel):
    with loopback_directory() as root:
        home = root / "host"
        if sys.platform in ("darwin", "win32"):
            partition = hashlib.sha256(b"test").hexdigest()[:24]
            base = root / ("Library/Application Support" if sys.platform == "darwin" else "Local")
            home = base / "MaiChat/Connector" / partition / "home"
        home.mkdir(parents=True)

        class Handler(http.server.BaseHTTPRequestHandler):
            def log_message(self, *args):
                pass

            def do_POST(self):
                if self.path != "/v1/responses":
                    return self.send_error(404)
                body = self.rfile.read(int(self.headers.get("content-length", "0")))
                if not attach and not parallel:
                    if b"post-clear-marker" in body:
                        if b"input_image" in body or b"side-question" in body:
                            return self.send_error(400, "Leaked pre-clear conversation")
                    elif b"input_image" not in body or b"data:image/" not in body:
                        return self.send_error(400, "Missing image input")
                second = parallel and b"owned-concurrent-B" in body
                if parallel and ((b"owned-concurrent-A" in body) == second):
                    return self.send_error(400)  # Mixed or missing thread input
                self.send_response(200)
                self.send_header("Content-Type", "text/event-stream")
                self.end_headers()

                def emit(kind, **fields):
                    body = json.dumps(dict(type=kind, **fields))
                    self.wfile.write(f"event: {kind}\ndata: {body}\n\n".encode())
                    self.wfile.flush()

                emit("response.created", response={"id": "owned"})
                (home / "started").touch()
                if attach or (parallel and not second):
                    for _ in range(400):
                        if (home / "release").exists():
                            break
                        time.sleep(0.05)
                item = dict(id="reply", type="message", role="assistant", content=[])
                emit("response.output_item.added", item=item, output_index=0)
                answer = ("Answer B" if second else "Answer A") if parallel else "The loopback answer"
                emit("response.output_text.delta", item_id="reply", delta=answer, output_index=0, content_index=0)
                item["content"] = [dict(type="output_text", text=answer)]
                emit("response.output_item.done", item=item, output_index=0)
                usage = dict(input_tokens=10, output_tokens=4, total_tokens=14)
                emit("response.completed", response=dict(id="owned", usage=usage))

        with http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler) as server:
            threading.Thread(target=server.serve_forever, daemon=True).start()
            (home / "maichat-loopback-only").touch()
            (home / "config.toml").write_text(
                # Do not let the default plugin catalog fetch leave this local fixture.
                'model="gpt-5.4"\nmodel_provider="fixture"\n[features]\nplugins=false\n[model_providers.fixture]\n'
                f'name="fixture"\nbase_url="http://127.0.0.1:{server.server_port}/v1"\nwire_api="responses"\n',
                encoding="utf-8",
            )
            # Do not inherit model credentials, CLI identity or user configuration.
            env = {k: os.environ[k] for k in ("PATH", "SystemRoot", "WINDIR") if k in os.environ}
            env.update(HOME=str(root), USERPROFILE=str(root), USER="fixture", TMPDIR=str(root),
                       TEMP=str(root), TMP=str(root), CODEX_HOME=str(home), MAICHAT_ISOLATED_HOST_CLI=str(codex))
            if sys.platform == "darwin":
                env["CFFIXED_USER_HOME"] = str(root)
            elif sys.platform == "win32":
                # Keep helpers' TEMP outside the profile, and never use the actual user's AppData.
                temp = root / "Temp"
                temp.mkdir()
                env.update(LOCALAPPDATA=str(base), APPDATA=str(root), TMP=str(temp), TEMP=str(temp), TMPDIR=str(temp))
            if parallel:
                env["MAICHAT_ISOLATED_PARALLEL"] = "1"
            host = None
            try:
                if attach:
                    sock = root / "host.sock"
                    env["MAICHAT_ISOLATED_HOST_SOCKET"] = str(sock)
                    host = subprocess.Popen([codex, "app-server", "--listen", f"unix://{sock}"],
                                            cwd=root, env=env, stderr=subprocess.DEVNULL)
                    for _ in range(200):
                        if sock.exists():
                            break
                        time.sleep(0.05)
                    if not sock.exists():
                        raise RuntimeError("No local Codex control socket")
                subprocess.run([test, "isolatedInstalledCli"], cwd=root, env=env, timeout=60, check=True)
            finally:
                (home / "release").touch()
                if host is not None:
                    host.terminate()
                    host.wait(timeout=10)
                server.shutdown()


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("test", type=Path)
    parser.add_argument("codex", type=Path)
    modes = parser.add_mutually_exclusive_group()
    modes.add_argument("--attach", action="store_true")
    modes.add_argument("--parallel", action="store_true")
    args = parser.parse_args()
    run(args.test.absolute(), args.codex.absolute(), args.attach, args.parallel)
