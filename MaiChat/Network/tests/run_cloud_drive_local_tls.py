#!/usr/bin/env python3
"""Exercise the shared resumable cloud client against disposable TLS auth/OSS."""

import base64
import hashlib
import http.server
import json
import os
import re
import shutil
import socket
import ssl
import subprocess
import sys
import tempfile
import threading
import time
import uuid
import unicodedata
from pathlib import Path
from urllib.parse import parse_qs, urlsplit


VIDEO_ID = "123e4567-e89b-42d3-a456-426614174000"
PART_SIZE = 8 * 1024 * 1024


class Fixture(http.server.ThreadingHTTPServer):
    def __init__(self, address):
        super().__init__(address, Handler)
        self.lock = threading.Lock()
        self.part_bytes = {}
        self.signs = {}
        self.sessions = 0
        self.complete_calls = 0
        self.slow_complete = True
        self.oss_authorization = 0
        self.range_requests = 0
        self.full_downloads = 0
        self.redirect_followed = 0
        self.status = "none"
        self.name = ""
        self.content_type = ""
        self.size = 0
        self.room_key = ""
        self.folders = {}
        self.folder_id = None
        self.folder_response_case = ""
        self.search_case = ""
        self.search_requests = 0
        self.temporary_binding = {}
        self.temporary_case = ""
        self.read_requests = 0
        self.temporary_lifetime_ms = 86400000
        self.require_temporary = False
        self.temporary_read_delay = 0
        self.thumbnail_mode = False
        self.thumbnail_case = ""
        self.thumbnail_size = 0
        self.thumbnail_status = "none"
        self.thumbnail_parts = {}
        self.thumbnail_signs = {}
        self.thumbnail_puts = 0
        self.thumbnail_complete_calls = 0
        self.thumbnail_failure_used = False
        self.thumbnail_events = []

    def temporary_receipt(self):
        return dict(self.temporary_binding)

    def media_type(self):
        if self.content_type.startswith("image/"):
            return "image"
        if self.content_type.startswith("audio/"):
            return "audio"
        if self.content_type.startswith("video/"):
            return "video"
        return "file"

    def handle_error(self, *_args):
        # Cancel tests intentionally close sockets during an OSS PUT.
        pass


class Handler(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, *_args):
        pass

    def reply(self, status, body):
        payload = json.dumps(body, separators=(",", ":")).encode()
        self.send_response(status)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(payload)))
        self.end_headers()
        try:
            self.wfile.write(payload)
        except (BrokenPipeError, ConnectionResetError, ssl.SSLError):
            pass

    def account(self):
        return {"Bearer author-token": "author", "Bearer viewer-token": "viewer"}.get(
            self.headers.get("Authorization"))

    def json_body(self):
        length = int(self.headers.get("Content-Length", "0"))
        if length < 0 or length > 4096:
            return None
        try:
            return json.loads(self.rfile.read(length) or b"{}")
        except (json.JSONDecodeError, UnicodeDecodeError):
            return None

    def path_only(self):
        return urlsplit(self.path).path.replace(
            "/auth/v1/session-attachments", "/auth/v1/cloud-drive/videos")

    def origin(self):
        return f"https://localhost:{self.server.server_port}"

    def folder_request(self, method, body=None):
        path = self.path_only()
        root = "/auth/v1/cloud-drive/folders"
        if path != root and not path.startswith(root + "/"):
            return False
        account = self.account()
        if not account:
            self.reply(401, {"error": "auth_required"})
            return True
        folder_id = path[len(root) + 1:] if path != root else None
        body = body or {}
        with self.server.lock:
            folders = self.server.folders
            current = folders.get(folder_id)
            def public(folder):
                value = {key: value for key, value in folder.items() if key != "owner"}
                case = self.server.folder_response_case
                if case == "missing_created":
                    value.pop("created_at", None)
                elif case == "string_created":
                    value["created_at"] = "1793181600000"
                elif case == "negative_updated":
                    value["updated_at"] = -1
                return value
            def parent_valid(parent):
                return parent is None or (parent in folders and folders[parent]["owner"] == account)
            if method == "GET" and folder_id is None:
                self.reply(200, {"folders": [public(folder) for folder in folders.values()
                                            if folder["owner"] == account]})
            elif method == "POST" and folder_id is None:
                name, parent = body.get("name"), body.get("parent_id") or None
                if not isinstance(name, str) or not name or "/" in name or "\\" in name:
                    self.reply(400, {"error": "invalid_name"})
                elif not parent_valid(parent):
                    self.reply(404, {"error": "parent_not_found"})
                elif any(f["owner"] == account and f["name"] == name and
                         f["parent_id"] == parent for f in folders.values()):
                    self.reply(409, {"error": "duplicate_name"})
                else:
                    folder_id = str(uuid.uuid4())
                    folder = {"id": folder_id, "name": name, "parent_id": parent,
                              "created_at": 1793181600000, "updated_at": 1793181600000,
                              "owner": account}
                    folders[folder_id] = folder
                    self.reply(201, public(folder))
            elif not current or current["owner"] != account:
                self.reply(404, {"error": "not_found"})
            elif method == "PATCH":
                parent = (body.get("parent_id") or None) if "parent_id" in body else current["parent_id"]
                name = body.get("name", current["name"])
                ancestor = parent
                cycle = False
                while ancestor in folders:
                    if ancestor == folder_id:
                        cycle = True
                        break
                    ancestor = folders[ancestor]["parent_id"]
                if not parent_valid(parent):
                    self.reply(404, {"error": "parent_not_found"})
                elif cycle or any(f["owner"] == account and f["id"] != folder_id and
                                  f["parent_id"] == parent and f["name"] == name
                                  for f in folders.values()):
                    self.reply(409, {"error": "invalid_move_or_duplicate"})
                else:
                    current.update(name=name, parent_id=parent)
                    self.reply(200, public(current))
            elif method == "DELETE":
                nonempty = any(f["parent_id"] == folder_id for f in folders.values()) or (
                    account == "author" and self.server.folder_id == folder_id and
                    self.server.status in ("ready", "uploading", "completing"))
                if nonempty:
                    self.reply(409, {"error": "Folder is not empty"})
                else:
                    del folders[folder_id]
                    self.reply(200, {"folder_id": folder_id, "status": "deleted"})
            else:
                self.reply(404, {"error": "not_found"})
        return True

    def do_GET(self):
        path = self.path_only()
        if path == "/test/search":
            case = parse_qs(urlsplit(self.path).query).get("case", [""])[0]
            with self.server.lock:
                self.server.search_case = case
                self.server.search_requests = 0
            self.reply(200, {"case": case})
            return
        if path == "/test/folder-response":
            case = parse_qs(urlsplit(self.path).query).get("case", [""])[0]
            with self.server.lock:
                self.server.folder_response_case = case
            self.reply(200, {"case": case})
            return
        if path == "/test/temporary-case":
            self.server.temporary_case = parse_qs(urlsplit(self.path).query).get("case", [""])[0]
            self.reply(200, {"ok": True})
            return
        if path == "/test/thumbnail-case":
            self.server.thumbnail_case = parse_qs(urlsplit(self.path).query).get("case", [""])[0]
            self.server.thumbnail_failure_used = False
            self.reply(200, {"case": self.server.thumbnail_case})
            return
        if path == "/test/state":
            with self.server.lock:
                self.reply(200, {"sessions": self.server.sessions,
                    "parts": sorted(self.server.part_bytes),
                    "oss_authorization": self.server.oss_authorization,
                    "redirect_followed": self.server.redirect_followed,
                    "status": self.server.status, "read_requests": self.server.read_requests,
                    "thumbnail_size": self.server.thumbnail_size,
                    "thumbnail_status": self.server.thumbnail_status,
                    "thumbnail_puts": self.server.thumbnail_puts,
                    "thumbnail_complete_calls": self.server.thumbnail_complete_calls,
                    "thumbnail_events": self.server.thumbnail_events,
                    "original_bytes_match": all(data == b"i" * len(data)
                                                for data in self.server.part_bytes.values())})
            return
        if path == "/test/complete-calls":
            with self.server.lock:
                calls = self.server.complete_calls
            self.reply(200, {"complete_calls": calls})
            return
        if path == "/oss/thumbnail" and self.server.thumbnail_mode:
            content = b"".join(data for _, data in sorted(self.server.thumbnail_parts.items()))
            self.send_response(200)
            self.send_header("Content-Length", str(len(content)))
            self.send_header("Content-Type", "image/jpeg")
            self.end_headers()
            self.wfile.write(content)
            return
        if path == "/oss/play":
            with self.server.lock:
                content = b"".join(self.server.part_bytes.values())
            if self.server.temporary_case == "short_bytes":
                content = content[:-1]
            range_header = self.headers.get("Range")
            if range_header:
                with self.server.lock:
                    self.server.range_requests += 1
                match = re.fullmatch(r"bytes=(\d+)-(\d+)", range_header)
                if not match:
                    self.send_error(416)
                    return
                first, last = int(match.group(1)), int(match.group(2))
                if first >= len(content) or first > last:
                    self.send_error(416)
                    return
                if last >= len(content):
                    # Match production OSS: an overlong final Range can be
                    # ignored and return 200. The VOD client must retry with
                    # the exact EOF instead of accepting a whole-file body.
                    self.send_response(200)
                else:
                    self.send_response(206)
                    self.send_header("Content-Range", f"bytes {first}-{last}/{len(content)}")
                    content = content[first:last + 1]
            else:
                with self.server.lock:
                    self.server.full_downloads += 1
                self.send_response(200)
            self.send_header("Accept-Ranges", "bytes")
            self.send_header("ETag", '"fixture-play-object"')
            self.send_header("Content-Length", str(len(content)))
            self.send_header("Content-Type", self.server.content_type)
            self.end_headers()
            self.wfile.write(content)
            return
        account = self.account()
        if not account:
            self.reply(401, {"error": "auth_required"})
            return
        if self.folder_request("GET"):
            return
        if path == f"/auth/v1/cloud-drive/videos/uploads/{VIDEO_ID}/thumbnail/parts":
            if account != "author" or not self.server.thumbnail_size or self.server.status == "deleted":
                self.reply(404, {"error": "not_found"})
                return
            with self.server.lock:
                parts = [{"part_number": number, "size_bytes": len(data),
                          "etag": hashlib.md5(data).hexdigest()}
                         for number, data in sorted(self.server.thumbnail_parts.items())]
                status = self.server.thumbnail_status
            self.reply(200, {"video_id": VIDEO_ID, "status": status,
                "part_size": PART_SIZE, "parts_total": 1,
                "parts": [] if status == "ready" else parts,
                "upload_expires_at": "2026-10-31T00:00:00Z"})
            return
        if path == "/auth/v1/cloud-drive/videos":
            with self.server.lock:
                videos = [{"id": VIDEO_ID, "name": self.server.name,
                    "size_bytes": self.server.size,
                    "content_type": self.server.content_type,
                    "media_type": self.server.media_type(),
                    "folder_id": self.server.folder_id,
                    "created_at": 1792800000000}]
                if account != "author" or self.server.status != "ready":
                    videos = []
                used = self.server.size if account == "author" and self.server.status == "ready" else 0
                query = parse_qs(urlsplit(self.path).query, keep_blank_values=True)
                next_cursor = None
                case = self.server.search_case
                if case:
                    self.server.search_requests += 1
                    def item(index, name, folder=None):
                        return {"id": str(uuid.UUID(int=100000 + index)), "name": name,
                            "size_bytes": 1000 + index, "media_type": "video",
                            "content_type": "video/quicktime", "created_at": 1792800000000 - index,
                            "folder_id": folder}
                    if case == "duplicates":
                        videos = [item(i, f"clip-{i}.mov") for i in range(50)]
                        videos += [{**videos[0], "id": VIDEO_ID, "name": "草棚.MOV",
                            "size_bytes": self.server.size, "folder_id": self.server.folder_id},
                            item(52, "草棚.MOV")]
                    elif case == "many":
                        videos = [item(i, f"candidate-{i}.mov" if i else "other.mov") for i in range(105)]
                    elif case == "nohit":
                        videos = [item(i, "last-page-match.mov" if i == 1000 else f"clip-{i}.mov")
                                  for i in range(1001)]
                    elif case == "cycle":
                        videos = [item(1, "cycle.mov")]
                    elif case == "malformed":
                        videos = [{**item(1, "invalid.mov"), "created_at": "not-a-timestamp"}]
                    elif case == "leak":
                        videos = [{**item(1, "safe.mov"), "read_url": "https://private.invalid/?signature=secret",
                                   "object_key": "private-object-key"}]
                    if account != "author":
                        videos = []
                if "folder_id" in query and (query["folder_id"][0] or None) != self.server.folder_id:
                    if not case:
                        videos = []
                if case:
                    if "folder_id" in query:
                        videos = [v for v in videos if v["folder_id"] == (query["folder_id"][0] or None)]
                    before = query.get("before", [""])[0]
                    offset = int(before[7:]) if re.fullmatch(r"search_\d+", before) else 0
                    page = videos[offset:offset + 50]
                    next_cursor = f"search_{offset+50}" if offset + 50 < len(videos) else None
                    if case == "cycle":
                        next_cursor = "search_cycle"
                    videos = page
            self.reply(200, {"videos": videos, "next_cursor": next_cursor,
                "quota": {"used_bytes": used,
                          "reserved_bytes": 0, "limit_bytes": 10_000_000_000}})
            return
        if path == f"/auth/v1/cloud-drive/videos/uploads/{VIDEO_ID}/parts":
            if self.server.temporary_case == "expired":
                self.reply(410, {"error_code": "image_expired"})
                return
            if account != "author":
                self.reply(404, {"error": "not_found"})
                return
            with self.server.lock:
                parts = [{"part_number": number, "size_bytes": len(data),
                    "etag": hashlib.md5(data).hexdigest()}
                    for number, data in sorted(self.server.part_bytes.items())]
                status = self.server.status
                size = self.server.size
            self.reply(200, {"video_id": VIDEO_ID, "status": status,
                "part_size": PART_SIZE, "parts_total": (size + PART_SIZE - 1) // PART_SIZE,
                "parts": parts if status == "uploading" else [],
                "upload_expires_at": "2026-10-31T00:00:00Z"})
            return
        if path == f"/auth/v1/cloud-drive/videos/{VIDEO_ID}/play-link":
            self.server.read_requests += 1
            if self.server.temporary_binding:
                query = parse_qs(urlsplit(self.path).query)
                expected = {"owner_slot": "mac", "owner_login_session_id": "login_a",
                            "session_id": "session_a", "message_id": "message_a", "part_id": "part_a"}
                if any(query.get(key) != [value] for key, value in expected.items()):
                    self.reply(404, {"error": "binding_mismatch"})
                    return
            with self.server.lock:
                ready = self.server.status == "ready"
                size = self.server.size
                content_type = self.server.content_type
            if account != "author" or not ready:
                self.reply(404, {"error": "not_found"})
                return
            receipt = self.server.temporary_receipt()
            if self.server.temporary_case == "wrong_part":
                receipt["part_id"] = "other_part"
            elif self.server.temporary_case == "wrong_login":
                receipt["owner_login_session_id"] = "other_login"
            elif self.server.temporary_case == "wrong_room":
                receipt["room_key"] = "windows:other_session"
            elif self.server.temporary_case == "wrong_expiry":
                receipt["expires_at"] += 1
            elif self.server.temporary_case == "wrong_size":
                receipt["size_bytes"] = size + 1
            read_lifetime = min(60, max(1, (receipt.get("expires_at", int(time.time() * 1000) + 60000)
                                           - int(time.time() * 1000)) // 1000))
            if self.server.temporary_read_delay:
                time.sleep(self.server.temporary_read_delay)
            self.reply(200, {"read_url": self.origin() + "/oss/play?signature=fixture",
                "read_expires_in": read_lifetime, "size_bytes": size,
                "content_type": content_type,
                "media_type": self.server.media_type(),
                "name": self.server.name, "room_key": self.server.room_key, **receipt})
            return
        if path == f"/auth/v1/cloud-drive/videos/{VIDEO_ID}/thumbnail-link":
            with self.server.lock:
                ready = self.server.status == "ready"
            if account != "author" or not ready:
                self.reply(404, {"error": "not_found"})
                return
            suffix = ("/oss/thumbnail?signature=fixture" if self.server.thumbnail_size else
                      "/oss/thumbnail?signature=fixture&x-oss-process=image/resize,m_lfit,w_320,h_320")
            self.reply(200, {"thumbnail_url": self.origin() + suffix,
                "thumbnail_expires_in": 60, "content_type": "image/jpeg"})
            return
        self.reply(404, {"error": "not_found"})

    def do_POST(self):
        path = self.path_only()
        session_mode = urlsplit(self.path).path.startswith(
            "/auth/v1/session-attachments")
        account = self.account()
        if not account:
            self.reply(401, {"error": "auth_required"})
            return
        body = self.json_body()
        if not isinstance(body, dict):
            self.reply(400, {"error": "invalid_json"})
            return
        if self.folder_request("POST", body):
            return
        if session_mode and path == "/auth/v1/cloud-drive/videos/cleanup-room":
            room = ":".join(str(body.get(key, "")) for key in (
                "owner_slot", "session_id"))
            if account != "author" or room != self.server.room_key:
                self.reply(404, {"error": "not_found"})
                return
            self.server.status = "deleted"
            self.reply(202, {"room_key": room, "deleted": 1})
            return
        if path == "/auth/v1/cloud-drive/videos/uploads":
            if self.server.require_temporary and body.get("purpose") != "temporary_session_image":
                self.reply(400, {"error": "missing_temporary_purpose"})
                return
            if body.get("purpose") == "temporary_session_image":
                if not session_mode or body.get("message_id") != "message_a" or body.get("part_id") != "part_a":
                    self.reply(400, {"error": "missing_publication_identity"})
                    return
                self.server.temporary_binding = {"retention": "temporary", "attachment_id": VIDEO_ID,
                    "owner_login_session_id": "login_a", "message_id": "message_a", "part_id": "part_a",
                    "expires_at": int(time.time() * 1000) + self.server.temporary_lifetime_ms}
            content_type = body.get("content_type")
            has_thumbnail = "thumbnail_size_bytes" in body
            if has_thumbnail and self.server.thumbnail_case == "original_fits":
                self.reply(413, {"error": "Cloud drive quota exceeded", "quota": {
                    "limit_bytes": body["size_bytes"] + 15, "used_bytes": 10, "reserved_bytes": 5}})
                return
            thumbnail_size = body.get("thumbnail_size_bytes", 0)
            image = isinstance(content_type, str) and content_type.startswith("image/")
            size_limit = ((20_000_000 if image else 2_000_000_000) if session_mode else
                          (10_000 * (5 << 30)))
            if (account != "author" or content_type not in (
                    "video/mp4", "video/x-m4v", "video/quicktime", "image/jpeg", "image/png",
                    "image/webp", "image/heic") and not session_mode or
                    session_mode and content_type not in (
                        "video/mp4", "video/quicktime", "image/jpeg", "image/png",
                        "image/webp", "image/heic", "audio/mp4",
                        "application/octet-stream") or
                    not isinstance(body.get("size_bytes"), int) or
                    not 0 < body["size_bytes"] <= size_limit or
                    has_thumbnail and (session_mode or not image or type(thumbnail_size) is not int or
                                       not 0 < thumbnail_size <= 2_000_000)):
                self.reply(400, {"error": "invalid_media"})
                return
            with self.server.lock:
                self.server.sessions += 1
                self.server.status = "uploading"
                self.server.size = body["size_bytes"]
                self.server.name = body["name"]
                self.server.content_type = body["content_type"]
                self.server.folder_id = None
                self.server.room_key = ":".join(str(body.get(key, "")) for key in (
                    "owner_slot", "session_id")) if session_mode else ""
                self.server.part_bytes.clear()
                self.server.signs.clear()
                self.server.thumbnail_size = thumbnail_size
                self.server.thumbnail_status = "uploading" if thumbnail_size else "none"
                self.server.thumbnail_parts.clear()
                self.server.thumbnail_signs.clear()
                self.server.thumbnail_puts = 0
                self.server.thumbnail_complete_calls = 0
                self.server.thumbnail_events = []
            receipt = {"video_id": VIDEO_ID, "upload_id": "oss-upload-1",
                "media_type": self.server.media_type(),
                "room_key": self.server.room_key,
                "part_size": PART_SIZE,
                "parts_total": (body["size_bytes"] + PART_SIZE - 1) // PART_SIZE,
                "upload_expires_at": "2026-10-31T00:00:00Z", **self.server.temporary_receipt()}
            if thumbnail_size:
                receipt["thumbnail"] = {"upload_id": "oss-thumbnail-1", "size_bytes": thumbnail_size,
                                        "part_size": PART_SIZE, "parts_total": 1}
                if self.server.thumbnail_case == "bad_geometry":
                    receipt["thumbnail"]["part_size"] //= 2
                elif self.server.thumbnail_case == "bad_size":
                    receipt["thumbnail"]["size_bytes"] += 1
            elif self.server.thumbnail_case == "unexpected_thumbnail":
                # The main receipt is otherwise valid, so a rejecting client
                # must release that identified new reservation, not orphan it.
                receipt["thumbnail"] = {"upload_id": "unexpected-thumbnail",
                    "size_bytes": 123, "part_size": PART_SIZE, "parts_total": 1}
            self.reply(201, receipt)
            return
        signed_thumbnail = re.fullmatch(
            rf"/auth/v1/cloud-drive/videos/uploads/{VIDEO_ID}/thumbnail/parts/(\d+)/sign", path)
        if signed_thumbnail:
            if (account != "author" or not self.server.thumbnail_size or
                    self.server.status == "deleted"):
                self.reply(404, {"error": "not_found"})
                return
            number = int(signed_thumbnail[1])
            md5 = body.get("content_md5_base64")
            if number != 1 or not isinstance(md5, str):
                self.reply(400, {"error": "invalid_part"})
                return
            self.server.thumbnail_signs[number] = md5
            self.reply(200, {"part_number": 1, "part_size_bytes": self.server.thumbnail_size,
                "upload_url": self.origin() +
                    f"/oss/cloud-drive/author/{VIDEO_ID}-thumbnail.jpg?partNumber=1&uploadId=oss-thumbnail-1&signature=fixture",
                "upload_headers": {"Content-Length": str(self.server.thumbnail_size), "Content-MD5": md5},
                "expires_in": 300})
            return
        if path == f"/auth/v1/cloud-drive/videos/uploads/{VIDEO_ID}/thumbnail/complete":
            if account != "author" or not self.server.thumbnail_size or self.server.status == "deleted":
                self.reply(404, {"error": "not_found"})
                return
            if len(self.server.thumbnail_parts.get(1, b"")) != self.server.thumbnail_size:
                self.reply(409, {"error": "incomplete"})
                return
            self.server.thumbnail_complete_calls += 1
            case = self.server.thumbnail_case
            if not self.server.thumbnail_failure_used and case == "fail_complete_before":
                self.server.thumbnail_failure_used = True
                self.reply(503, {"error": "owned_thumbnail_retry"})
                return
            self.server.thumbnail_status = "ready"
            self.server.thumbnail_events.append("thumbnail_complete")
            if not self.server.thumbnail_failure_used and case == "lose_complete_reply":
                self.server.thumbnail_failure_used = True
                # A truncated, declared 200 response makes the committed-but-lost
                # reply deterministic even if libcurl retries a stale socket.
                payload = json.dumps({"video_id": VIDEO_ID, "status": "ready",
                    "size_bytes": self.server.thumbnail_size,
                    "content_type": "image/jpeg", "media_type": "image"}).encode()
                self.send_response(200)
                self.send_header("Content-Type", "application/json")
                self.send_header("Content-Length", str(len(payload)))
                self.end_headers()
                try:
                    self.wfile.write(payload[:len(payload) // 2])
                    self.wfile.flush()
                except (BrokenPipeError, ConnectionResetError, ssl.SSLError):
                    pass
                self.close_connection = True
                try:
                    self.connection.shutdown(socket.SHUT_RDWR)
                except OSError:
                    pass
                self.connection.close()
                return
            self.reply(200, {"video_id": VIDEO_ID, "status": "ready",
                "name": f"{VIDEO_ID}-thumbnail.jpg", "size_bytes": self.server.thumbnail_size,
                "content_type": "image/jpeg", "media_type": "image",
                "folder_id": None, "created_at": 1792800000000})
            return
        signed = re.fullmatch(
            rf"/auth/v1/cloud-drive/videos/uploads/{VIDEO_ID}/parts/(\d+)/sign", path)
        if signed:
            if account != "author":
                self.reply(404, {"error": "not_found"})
                return
            number = int(signed[1])
            expected = min(PART_SIZE, self.server.size - (number - 1) * PART_SIZE)
            md5 = body.get("content_md5_base64")
            if not 1 <= number <= (self.server.size + PART_SIZE - 1) // PART_SIZE or \
                    not isinstance(md5, str):
                self.reply(400, {"error": "invalid_part"})
                return
            self.server.signs[number] = md5
            self.reply(200, {"part_number": number, "part_size_bytes": expected,
                "upload_url": self.origin() +
                    f"/oss/cloud-drive/author/{VIDEO_ID}.mov?partNumber={number}&uploadId=oss-upload-1&signature=fixture",
                "upload_headers": {"Content-Length": str(expected),
                                   "Content-MD5": md5}, "expires_in": 300})
            return
        if path == f"/auth/v1/cloud-drive/videos/uploads/{VIDEO_ID}/complete":
            if account != "author":
                self.reply(404, {"error": "not_found"})
                return
            if self.server.thumbnail_size and self.server.thumbnail_status != "ready":
                self.reply(409, {"error": "associated_thumbnail_incomplete"})
                return
            with self.server.lock:
                expected = (self.server.size + PART_SIZE - 1) // PART_SIZE
                complete = all(number in self.server.part_bytes for number in range(1, expected + 1))
                if complete:
                    self.server.status = "ready"
                    self.server.complete_calls += 1
                    complete_calls = self.server.complete_calls
                name = self.server.name
                size = self.server.size
                content_type = self.server.content_type
            if not complete:
                self.reply(409, {"error": "incomplete"})
                return
            # The first call exercises the default beyond both prior 30-second
            # curl timers. The second checks that an explicit caller timeout wins.
            if self.server.slow_complete and not self.server.temporary_binding and complete_calls == 1:
                time.sleep(31.5)
            elif self.server.slow_complete and complete_calls == 2:
                time.sleep(1.5)
            elif self.server.slow_complete and complete_calls == 5:
                time.sleep(2.0)
            self.reply(200, {"video_id": VIDEO_ID, "status": "ready",
                "name": name, "size_bytes": size,
                "content_type": content_type,
                "media_type": self.server.media_type(),
                "room_key": self.server.room_key,
                "created_at": "2026-10-24T00:00:00Z", **self.server.temporary_receipt()})
            return
        self.reply(404, {"error": "not_found"})

    def do_PUT(self):
        path = self.path_only()
        query = parse_qs(urlsplit(self.path).query)
        if path == "/redirect-followed":
            self.server.redirect_followed += 1
            self.reply(500, {"error": "redirect_followed"})
            return
        thumbnail = query.get("uploadId") == ["oss-thumbnail-1"]
        if not path.startswith("/oss/cloud-drive/") or \
                query.get("uploadId") not in (["oss-upload-1"], ["oss-thumbnail-1"]):
            self.reply(404, {"error": "invalid_oss_path"})
            return
        if self.headers.get("Authorization") or self.headers.get("Cookie"):
            self.server.oss_authorization += 1
            self.reply(400, {"error": "credential_leak"})
            return
        number = int(query["partNumber"][0])
        length = int(self.headers.get("Content-Length", "0"))
        if number == 2:
            # Leave a large second part in flight long enough for cancellation.
            first = self.rfile.read(min(length, 64 * 1024))
            time.sleep(0.15)
            content = first + self.rfile.read(length - len(first))
        else:
            content = self.rfile.read(length)
        actual_md5 = base64.b64encode(hashlib.md5(content).digest()).decode()
        signs = self.server.thumbnail_signs if thumbnail else self.server.signs
        expected = (self.server.thumbnail_size if thumbnail else
                    min(PART_SIZE, self.server.size - (number - 1) * PART_SIZE))
        if length != len(content) or length != expected or actual_md5 != self.headers.get("Content-MD5") or \
                actual_md5 != signs.get(number):
            self.reply(400, {"error": "bad_part"})
            return
        with self.server.lock:
            if thumbnail:
                self.server.thumbnail_parts[number] = content
                self.server.thumbnail_puts += 1
                self.server.thumbnail_events.append("thumbnail_put")
            else:
                if self.server.thumbnail_size and self.server.thumbnail_status != "ready":
                    self.reply(409, {"error": "original_was_sent_before_thumbnail_complete"})
                    return
                self.server.part_bytes[number] = content
                self.server.thumbnail_events.append("original_put")
        self.send_response(200)
        self.send_header("ETag", f'"{hashlib.md5(content).hexdigest()}"')
        self.send_header("Content-Length", "0")
        self.end_headers()

    def do_PATCH(self):
        body = self.json_body()
        if not isinstance(body, dict):
            self.reply(400, {"error": "invalid_json"})
            return
        if self.folder_request("PATCH", body):
            return
        account = self.account()
        if self.path_only() == f"/auth/v1/cloud-drive/videos/{VIDEO_ID}":
            with self.server.lock:
                if not body or any(key not in ("name", "folder_id") for key in body):
                    self.reply(400, {"error": "invalid_update"})
                    return
                folder_id = (body.get("folder_id") or None) if "folder_id" in body else self.server.folder_id
                target = self.server.folders.get(folder_id)
                if account != "author" or self.server.status != "ready" or (
                        folder_id and (not target or target["owner"] != account)):
                    self.reply(404, {"error": "not_found"})
                    return
                name = body.get("name", self.server.name)
                try:
                    safe = isinstance(name, str) and bool(name) and name == name.strip() and \
                        name not in (".", "..") and not re.search(r'[<>:"|?*/\\\x00-\x1f\x7f-\x9f\u2028\u2029]', name) and \
                        not re.match(r'^(con|prn|aux|nul|com[1-9]|lpt[1-9])(?:\.|$)', name, re.I) and \
                        not name.endswith((".", " ")) and \
                        0 < len(unicodedata.normalize("NFC", name).encode("utf-8")) <= 240
                    same_extension = name.rsplit(".", 1)[0] and "." in name and \
                        name.rsplit(".", 1)[-1].lower() == self.server.name.rsplit(".", 1)[-1].lower()
                except (UnicodeError, AttributeError):
                    safe = same_extension = False
                if "name" in body and (not safe or not same_extension):
                    self.reply(400, {"error": "invalid_name_or_extension"})
                    return
                self.server.folder_id = folder_id
                self.server.name = unicodedata.normalize("NFC", name)
                response = {"video_id": VIDEO_ID, "folder_id": folder_id,
                    "status": "ready", "name": self.server.name, "size_bytes": self.server.size,
                    "content_type": self.server.content_type, "media_type": self.server.media_type(),
                    "created_at": 1793181600000}
                case = self.server.folder_response_case
                if case == "missing_status":
                    response.pop("status")
                elif case == "wrong_status":
                    response["status"] = "uploading"
                elif case == "missing_name":
                    response.pop("name")
                elif case == "negative_size":
                    response["size_bytes"] = -1
                elif case == "wrong_content_type":
                    response["content_type"] = "application/octet-stream"
                elif case == "wrong_media_type":
                    response["media_type"] = "image"
                elif case == "missing_created":
                    response.pop("created_at")
                self.reply(200, response)
            return
        self.reply(404, {"error": "not_found"})

    def do_DELETE(self):
        account = self.account()
        path = self.path_only()
        if self.folder_request("DELETE"):
            return
        if account != "author":
            self.reply(404, {"error": "not_found"})
            return
        if path == f"/auth/v1/cloud-drive/videos/{VIDEO_ID}":
            with self.server.lock:
                self.server.status = "deleted"
            self.reply(200, {"video_id": VIDEO_ID, "status": "deleted",
                             "cleanup_pending": False})
            return
        if path == f"/auth/v1/cloud-drive/videos/uploads/{VIDEO_ID}":
            with self.server.lock:
                self.server.status = "deleted"
            self.reply(200, {"video_id": VIDEO_ID, "status": "deleted",
                             "cleanup_pending": False})
            return
        self.reply(404, {"error": "not_found"})


def main():
    if len(sys.argv) not in (2, 3):
        raise SystemExit("expected cloud-drive C++ test executable")
    if sys.argv[2:] and sys.argv[2:] not in (["--temporary"], ["--temporary-latency"], ["--thumbnail"]):
        raise SystemExit("unsupported cloud-drive fixture mode")
    with tempfile.TemporaryDirectory(prefix="maichat-cloud-test-") as directory:
        cert = os.path.join(directory, "server.pem")
        key = os.path.join(directory, "server.key")
        unrelated_cert = os.path.join(directory, "unrelated.pem")
        unrelated_key = os.path.join(directory, "unrelated.key")
        for crt, private in ((cert, key), (unrelated_cert, unrelated_key)):
            subprocess.run(["openssl", "req", "-x509", "-newkey", "rsa:2048",
                "-sha256", "-nodes", "-days", "1", "-subj", "/CN=localhost",
                "-addext", "subjectAltName=DNS:localhost,IP:127.0.0.1",
                "-keyout", private, "-out", crt], stdout=subprocess.DEVNULL,
                stderr=subprocess.DEVNULL, check=True)
        server = Fixture(("127.0.0.1", 0))
        server.require_temporary = sys.argv[2:] in (["--temporary"], ["--temporary-latency"])
        server.thumbnail_mode = sys.argv[2:] == ["--thumbnail"]
        if server.thumbnail_mode:
            server.slow_complete = False
            jpeg = Path(__file__).resolve().parents[2] / "android/MaiChat/app/src/androidTest/assets/cloud-drive-thumbnail.jpg"
            shutil.copyfile(jpeg, os.path.join(directory, "cloud-drive-thumbnail.jpg"))
        if sys.argv[2:] == ["--temporary-latency"]:
            server.temporary_lifetime_ms = 4000
            server.temporary_read_delay = 1.2
        tls = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
        tls.load_cert_chain(cert, key)
        server.socket = tls.wrap_socket(server.socket, server_side=True)
        worker = threading.Thread(target=server.serve_forever, daemon=True)
        worker.start()
        try:
            return subprocess.run([sys.argv[1],
                f"https://localhost:{server.server_port}", cert,
                unrelated_cert, directory] + sys.argv[2:], timeout=90, check=False).returncode
        finally:
            server.shutdown()
            server.server_close()
            worker.join(timeout=2)


if __name__ == "__main__":
    raise SystemExit(main())
