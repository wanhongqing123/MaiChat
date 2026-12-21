"""Probe the shipped Codex CLI without an account, API key or model request."""

import argparse
import json
import os
import sys
from pathlib import Path
import subprocess
import threading

from run_host_codex_loopback import loopback_directory


def check(codex):
    platform = "macos" if sys.platform == "darwin" else "windows"
    pin = Path(__file__).resolve().parents[1] / f"scripts/{platform}-connector-release.json"
    version = json.loads(pin.read_text(encoding="utf-8"))["version"]
    with loopback_directory() as root:
        home = root / "codex"
        home.mkdir()
        # Codex rejects helper aliases when CODEX_HOME is inside TEMP.
        temp = root / "tmp"
        temp.mkdir()
        # Do not read any system keyring or accidentally initiate device login.
        # The default plugin catalog can start a Git fetch that outlives
        # stdio and keeps this disposable profile locked on Windows. Disable
        # it only for the probe, without touching the installed CLI's settings.
        (home / "config.toml").write_text(
            'cli_auth_credentials_store = "file"\n[features]\nplugins = false\n', encoding="utf-8")
        env = {k: os.environ[k] for k in ("PATH", "SystemRoot", "WINDIR") if k in os.environ}
        env.update(HOME=str(root), USERPROFILE=str(root), CODEX_HOME=str(home),
                   TMPDIR=str(temp), TEMP=str(temp), TMP=str(temp), USER="fixture")
        if os.name == "nt":
            env.update(APPDATA=str(root), LOCALAPPDATA=str(root),
                       PATH=str(Path(env["SystemRoot"]) / "System32"))
        settings = dict(cwd=root, env=env, text=True, encoding="utf-8")
        reported = subprocess.check_output([codex, "--version"], timeout=30, **settings).strip()
        if reported != f"codex-cli {version}":
            raise RuntimeError("Unexpected CLI version")
        if os.name == "nt" or sys.platform == "darwin":
            # Resolve ripgrep relative to the tested CLI, never from PATH.
            rg = codex.parent.parent / "codex-path" / ("rg.exe" if os.name == "nt" else "rg")
            search = subprocess.check_output([rg, "--version"], timeout=30, **settings)
            if not search.startswith("ripgrep "):
                raise RuntimeError("Missing packaged ripgrep")
        status = subprocess.run([codex, "login", "status"], capture_output=True, timeout=30, **settings)
        if status.returncode != 1 or "Not logged in" not in status.stdout + status.stderr:
            raise RuntimeError("Expected an unauthenticated Codex profile")

        with subprocess.Popen([codex, "app-server", "--stdio"], stdin=subprocess.PIPE,
                              stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, **settings) as proc:
            # Closing stdin before replies arrive can race server shutdown.
            # A timeout terminates only the process launched above.
            timer = threading.Timer(30, proc.kill)
            timer.start()
            try:
                def request(method, params, request_id=None):
                    frame = {"method": method, "params": params}
                    if request_id is not None:
                        frame["id"] = request_id
                    proc.stdin.write(json.dumps(frame) + "\n")
                    proc.stdin.flush()
                    if request_id is None:
                        return
                    for line in proc.stdout:
                        response = json.loads(line)
                        if response.get("id") == request_id:
                            if "error" in response:
                                raise RuntimeError(f"Codex rejected {method}")
                            return response["result"]
                    raise RuntimeError(f"Codex stopped before completing {method}")

                hello = request("initialize", {
                    "clientInfo": {"name": "maichat_connector", "version": "1.0.0"},
                    "capabilities": {"experimentalApi": True},
                }, "1")
                if not hello["userAgent"].startswith(f"maichat_connector/{version} "):
                    raise RuntimeError("Connector handshake does not advertise the release version")
                if not home.samefile(hello["codexHome"]):
                    raise RuntimeError("Connector did not use the isolated CODEX_HOME")
                request("initialized", {})
                account = request("account/read", {"refreshToken": False}, "2")
                if account["account"] is not None or account["requiresOpenaiAuth"] is not True:
                    raise RuntimeError("Unexpected account state in the isolated connector")
                threads = request("thread/list", {"limit": 50, "modelProviders": []}, "3")
                if threads["data"] != []:
                    raise RuntimeError("The test profile must have no threads")
                proc.stdin.close()
                if proc.wait() != 0:
                    raise RuntimeError("Codex did not shut down cleanly")
            finally:
                timer.cancel()
                if proc.poll() is None:
                    proc.kill()
        print(f"{reported}: login status, handshake, account/read and empty thread/list passed")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("codex", type=Path)
    check(parser.parse_args().codex.absolute())
