import json, sys, os
from http.server import BaseHTTPRequestHandler, HTTPServer

OUT = "/tmp/cap/requests"
os.makedirs(OUT, exist_ok=True)
n = 0

class H(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, *a):
        pass

    def do_POST(self):
        global n
        ln = int(self.headers.get("Content-Length") or 0)
        body = self.rfile.read(ln)
        n += 1
        p = os.path.join(OUT, "req_%02d.json" % n)
        with open(p, "wb") as f:
            f.write(body)
        with open(os.path.join(OUT, "req_%02d.headers.txt" % n), "w") as f:
            f.write(self.path + "\n")
            f.write(str(self.headers))

        try:
            req = json.loads(body)
        except Exception:
            req = {}
        model = req.get("model", "unknown")

        events = [
            {"type": "response.created", "response": {"id": "resp_cap", "status": "in_progress"}},
            {"type": "response.output_item.added", "output_index": 0,
             "item": {"type": "message", "id": "msg_cap", "role": "assistant",
                      "status": "in_progress", "content": []}},
            {"type": "response.output_item.done", "output_index": 0,
             "item": {"type": "message", "id": "msg_cap", "role": "assistant",
                      "status": "completed",
                      "content": [{"type": "output_text", "text": "OK"}]}},
            {"type": "response.completed",
             "response": {"id": "resp_cap", "status": "completed",
                          "output": [{"type": "message", "id": "msg_cap", "role": "assistant",
                                      "status": "completed",
                                      "content": [{"type": "output_text", "text": "OK"}]}],
                          "usage": {"input_tokens": 10, "output_tokens": 1,
                                    "input_tokens_details": {"cached_tokens": 0},
                                    "output_tokens_details": {"reasoning_tokens": 0}}}},
        ]
        payload = "".join(
            "event: %s\ndata: %s\n\n" % (e["type"], json.dumps(e)) for e in events
        ).encode()
        self.send_response(200)
        self.send_header("Content-Type", "text/event-stream")
        self.send_header("Content-Length", str(len(payload)))
        self.end_headers()
        self.wfile.write(payload)

    def do_GET(self):
        body = json.dumps({"object": "list", "data": []}).encode()
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

HTTPServer(("127.0.0.1", 8787), H).serve_forever()
