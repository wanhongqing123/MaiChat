import base64, os, socket, ssl, sys, time

key = open(os.path.expanduser("~/.mai_openai_key")).read().strip()
ws_key = base64.b64encode(os.urandom(16)).decode()
req = (
    "GET /v1/responses HTTP/1.1\r\n"
    "Host: api.openai.com\r\n"
    "Upgrade: websocket\r\n"
    "Connection: Upgrade\r\n"
    f"Sec-WebSocket-Key: {ws_key}\r\n"
    "Sec-WebSocket-Version: 13\r\n"
    f"Authorization: Bearer {key}\r\n"
    "\r\n"
)
ctx = ssl.create_default_context()
start = time.time()
with socket.create_connection(("api.openai.com", 443), timeout=15) as raw:
    with ctx.wrap_socket(raw, server_hostname="api.openai.com") as s:
        s.sendall(req.encode())
        buf = s.recv(2048).decode(errors="replace")
head = buf.split("\r\n\r\n", 1)[0]
print("耗时 %.2fs" % (time.time() - start))
print(head[:500])
