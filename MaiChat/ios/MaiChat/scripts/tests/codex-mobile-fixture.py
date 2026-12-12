#!/usr/bin/env python3
"""Owned loopback Responses supplier for CodexMobileUITests; no external API."""
import http.server
import json
import os
from pathlib import Path
import threading
import time
import urllib.request

STATE = {"case": "text", "requests": 0, "tools": [], "outputs": []}
LOCK = threading.Lock()
QUERIES = [
    ("maichat_get_current_account", {}), ("maichat_list_contacts", {}),
    ("maichat_list_conversations", {}), ("maichat_get_unread_summary", {}),
    ("maichat_get_messages", {"peer_id": "sim-friend-a", "limit": 5}),
    ("maichat_search_messages", {"peer_id": "sim-friend-a", "query": "owned", "limit": 5}),
]
CASES = {
    "text": [], "queries": QUERIES, "contacts": [QUERIES[1]],
    "send": [("maichat_send_text", {"peer_id": "sim-friend-a", "text": "owned Codex approved send"})],
    "file": [("maichat_send_media", {"peer_id": "sim-friend-a", "type": "file", "file_path": "owned-codex-file.txt"})],
    "reply": [("maichat_reply_message", {"peer_id": "sim-friend-a",
        "message_id": "D6224110-0000-4000-8000-000000000009", "text": "owned Codex quoted reply"})],
    "cloud": [
        ("maichat_cloud_drive_upload_media", {"file_path": "owned-codex.png"}),
        ("maichat_cloud_drive_list_media", {}),
        ("maichat_cloud_drive_search_media", {"query": "owned-codex"}),
        ("maichat_cloud_drive_list_folders", {}),
        ("maichat_cloud_drive_download_media", {"media_id": "123e4567-e89b-42d3-a456-426614174000", "output_path": "owned-downloaded.png"}),
    ],
}
CASES["file-cancel"] = CASES["file"]


class Handler(http.server.BaseHTTPRequestHandler):
    def log_message(self, *_):
        pass  # Never log model authorization headers.

    def do_GET(self):
        with LOCK:
            data = json.dumps(STATE).encode()
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def do_POST(self):
        length = int(self.headers.get("Content-Length", "0"))
        if not 0 <= length <= 16 * 1024 * 1024:
            self.send_error(413)
            return
        body = json.loads(self.rfile.read(length) or b"{}")
        if self.path == "/test/reset":
            scenario = body.get("case", "text")
            if scenario not in CASES:
                self.send_error(400)
                return
            with LOCK:
                directory = os.environ.get("MAICHAT_CODEX_TEST_EVIDENCE_DIR")
                if directory:
                    root = Path(directory)
                    root.mkdir(parents=True, exist_ok=True)
                    (root / ("last-" + STATE["case"] + "-status.json")).write_text(json.dumps(STATE, indent=2))
                STATE.update(case=scenario, requests=0, tools=[], outputs=[])
            self.send_response(204)
            self.end_headers()
            return
        with LOCK:
            STATE["requests"] += 1
            scenario, count = STATE["case"], STATE["requests"]
            STATE["tools"] = sorted(t.get("name", "") for t in body.get("tools", [])
                if t.get("name", "").startswith("maichat_"))
            outputs = [x for x in body.get("input", []) if x.get("type") == "function_call_output"]
            STATE["outputs"] += outputs
        index = len({x.get("call_id") for x in outputs})
        if scenario == "cloud" and index == 1:
            # An accepted ordinary upload is not completion. Observe the owned
            # OSS fixture before asking the original next read, never resend it.
            deadline = time.monotonic() + 30
            while time.monotonic() < deadline:
                with urllib.request.urlopen("http://127.0.0.1:18449/test/state", timeout=5) as response:
                    if json.load(response)["status"] == "ready":
                        break
                time.sleep(0.1)
        calls = CASES[scenario]
        if index < len(calls):
            tool, arguments = calls[index]
            item = {"type": "function_call", "id": f"owned-mobile-item-{index}",
                "call_id": f"owned-mobile-call-{index}", "name": tool, "arguments": json.dumps(arguments)}
        else:
            text = "OWNED CODEX MOBILE " + ("TOOL RESULT" if outputs else "RESPONSE")
            item = {"id": "owned-mobile-answer", "type": "message", "role": "assistant",
                "content": [{"type": "output_text", "text": text}]}
        response = "owned-mobile-response-" + str(count)
        events = [{"type": "response.created", "response": {"id": response}},
            {"type": "response.output_item.done", "item": item},
            {"type": "response.completed", "response": {"id": response}}]
        data = "".join("data: " + json.dumps(e) + "\n\n" for e in events).encode()
        self.send_response(200)
        self.send_header("Content-Type", "text/event-stream")
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        try:
            self.wfile.write(data)
        except (BrokenPipeError, ConnectionResetError):
            pass


if __name__ == "__main__":
    http.server.ThreadingHTTPServer(("127.0.0.1", 18467), Handler).serve_forever()
