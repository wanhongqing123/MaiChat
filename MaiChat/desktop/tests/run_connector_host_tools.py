"""Real bundled app-server with a local synthetic supplier and isolated fake IM."""
import argparse
import datetime
import hashlib
import http.server
import json
import os
from pathlib import Path
import subprocess
import sys
import threading

from run_host_codex_loopback import loopback_directory


def future(seconds):
    return (datetime.datetime.now(datetime.timezone.utc) +
            datetime.timedelta(seconds=seconds)).isoformat(timespec="seconds")


def run(test, codex):
    with loopback_directory() as root:
        base = root / ("Library/Application Support" if sys.platform == "darwin" else "Local")
        home = base / "MaiChat/Connector" / hashlib.sha256(b"test").hexdigest()[:24] / "home"
        home.mkdir(parents=True)
        steps = [
            ("maichat_list_contacts", {}, "owned-peer"),
            ("maichat_list_groups", {}, "groups"),
            ("maichat_send_text", dict(peer_id="owned-peer", text="owned-approved"), "queued"),
            ("maichat_send_text", dict(peer_id="owned-peer", text="owned-denied"), "拒绝"),
            ("maichat_reply_message", dict(peer_id="owned-peer", message_id="example", text="reply"), "拒绝"),
            ("maichat_send_media", dict(peer_id="owned-peer", file_path="owned.txt", type="file"), "拒绝"),
            ("maichat_send_group_text", dict(group_id="example", text="group"), "拒绝"),
            ("maichat_broadcast_text", dict(peer_ids=["owned-peer"], text="all"), "拒绝"),
            ("session_list", {}, "current"),
            ("session_status", {}, "running"),
            ("session_history", {}, "phase-one-fixture"),
            ("session_rename", dict(title="Fixture renamed"), "Fixture renamed"),
            ("session_create", {}, "workspace_path"),
            ("session_send_input", dict(text="local target", request_id="stable"), "user_message_id"),
            ("session_send_input", dict(text="local target", request_id="stable"), "user_message_id"),
            ("session_send_input", dict(text="changed", request_id="stable"), "请求编号已用于不同的内容"),
            ("maichat_remote_session_list", {}, "hcx_fixture"),
            ("maichat_remote_session_create", dict(device_slot="windows"), "hcx_fixture"),
            ("maichat_remote_session_send_input", dict(device_slot="windows", session_id="hcx_fixture",
                                                       text="remote task", request_id="once"), "accepted-by-pc"),
            ("maichat_remote_session_send_input", dict(device_slot="windows", session_id="hcx_fixture",
                                                       text="remote task", request_id="once"), "accepted-by-pc"),
            ("session_status", dict(task_ref="remote"), "remote-complete"),
            ("session_status", dict(task_ref="local"), "finished"),
            ("maichat_session_task_create", dict(title="Deferred", instruction="future task"), "task_id"),
            ("maichat_session_task_list", {}, "Deferred"),
            ("maichat_session_task_update", dict(title="Updated", expected_revision=1), "Updated"),
            ("maichat_session_task_cancel", {}, "cancel"),
            ("maichat_session_task_create", dict(title="Soon", instruction="scheduled fixture"), "task_id"),
        ]
        names = {s[0] for s in steps}
        assert len(names) == 20
        state = dict(step=0, local=0, scheduled=0)
        errors = []

        class Handler(http.server.BaseHTTPRequestHandler):
            def log_message(self, *args):
                pass

            def do_POST(self):
                try:
                    self.respond()
                except Exception as exc:
                    errors.append(str(exc))
                    print("fixture failed", exc, flush=True)
                    self.send_error(400)

            def respond(self):
                assert self.path == "/v1/responses"
                req = json.loads(self.rfile.read(int(self.headers["content-length"])))
                actual = [item["name"] for item in req["tools"] if item.get("name") in names]
                assert set(actual) == names and len(actual) == 20, ("missing", names-set(actual))
                assert not any(t.get("name", "").startswith(("maichat_", "session_")) and
                               t["name"] not in names for t in req["tools"])
                inputs = req["input"]
                users = [str(item.get("content")) for item in inputs if item.get("role") == "user"]
                prompt = users[-1] if users else ""
                i = state["step"]
                call = None
                if "abort fixture" in prompt:
                    call = dict(type="function_call", id="fc_stop", call_id="call_stop",
                                name="maichat_send_text", arguments=json.dumps(dict(peer_id="owned-peer", text="never")))
                elif "local target" in prompt:
                    state["local"] += 1
                elif "scheduled fixture" in prompt:
                    state["scheduled"] += 1
                else:
                    assert "phase-one-fixture" in prompt
                    if i:
                        last, _, expected = steps[i-1]
                        output = next(item["output"] for item in inputs
                                      if item.get("type") == "function_call_output"
                                      and item["call_id"] == "owned-"+str(i-1))
                        if isinstance(output, list):
                            output = output[0]["text"]
                        print("reply", last, flush=True)
                        assert expected in output, (last, expected)
                        if last.endswith("send_input") and "task_ref" in output:
                            key = "remote" if last.startswith("maichat_") else "local"
                            ref = json.loads(output)["task_ref"]
                            assert state.setdefault(key+"_ref",ref) == ref
                        if last == "session_create":
                            state["target"] = json.loads(output)["session_id"]
                        if last == "maichat_session_task_create":
                            state["task"] = json.loads(output)["task_id"]
                    if i < len(steps):
                        name, args, _ = steps[i]
                        if name == "session_status" and "task_ref" in args:
                            args["task_ref"] = state[args["task_ref"]+"_ref"]
                        if name == "session_send_input":
                            args["session_id"] = state["target"]
                        if name.endswith(("task_update", "task_cancel")):
                            args["task_id"] = state["task"]
                        if name.endswith("task_create"):
                            args["execute_at"] = future(9 if args["title"] == "Soon" else 300)
                        call = dict(type="function_call", id="fc_"+str(i), call_id="owned-"+str(i),
                                    name=name, arguments=json.dumps(args))
                        state["step"] += 1
                    else:
                        state["done"] = True
                self.send_response(200)
                self.send_header("Content-Type", "text/event-stream")
                self.end_headers()

                def emit(kind, **data):
                    packet = json.dumps(dict(type=kind, **data))
                    self.wfile.write(f"event: {kind}\ndata: {packet}\n\n".encode())
                    self.wfile.flush()

                rid = f"resp_{i}_{state['local']}_{state['scheduled']}"
                emit("response.created", response=dict(id=rid))
                if not call:
                    call = dict(id="reply_"+rid, type="message", role="assistant",
                                content=[dict(type="output_text", text="finished")])
                emit("response.output_item.done", output_index=0, item=call)
                emit("response.completed", response=dict(id=rid, usage=dict(input_tokens=60, output_tokens=8, total_tokens=68)))

        with http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler) as server:
            threading.Thread(target=server.serve_forever,daemon=True).start()
            (home / "maichat-loopback-only").touch()
            (home / "config.toml").write_text(
                'model="gpt-5.4"\nmodel_provider="fixture"\n[features]\nplugins=false\n[model_providers.fixture]\n'
                f'name="fixture"\nbase_url="http://127.0.0.1:{server.server_port}/v1"\nwire_api="responses"\n',
                encoding="utf-8")
            env = {k:os.environ[k] for k in ("PATH","SystemRoot","WINDIR","QT_QPA_FONTDIR") if k in os.environ}
            env.update(HOME=str(root), CFFIXED_USER_HOME=str(root), USER="fixture", USERPROFILE=str(root),
                       LOCALAPPDATA=str(base), APPDATA=str(root), TMPDIR=str(root), TEMP=str(root), TMP=str(root),
                       QT_QPA_PLATFORM="offscreen", MAICHAT_ISOLATED_HOST_CLI=str(codex))
            try:
                subprocess.run([test, "connectorPhaseOne"], cwd=root, env=env, timeout=240, check=True)
                assert not errors and state.get("done") and state["local"] == state["scheduled"] == 1, state
            finally:
                server.shutdown()


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("test", type=Path)
    parser.add_argument("codex", type=Path)
    args = parser.parse_args()
    run(args.test.absolute(), args.codex.absolute())
