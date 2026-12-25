#!/usr/bin/env python3
"""Probe api.openai.com for gpt-6.1-sol and which request shape it accepts.

Reads the key from ~/.mai_openai_key. Never prints the key.
Two minimal (non-streaming) calls, ~30 output tokens each.
"""
import json
import os
import sys
import urllib.error
import urllib.request

KEY_PATH = os.path.expanduser("~/.mai_openai_key")
URL = "https://api.openai.com/v1/responses"
MODEL = "gpt-6.1-sol"

BASE = {
    "model": MODEL,
    "store": False,
    "reasoning": {"effort": "low"},
    "input": [
        {
            "type": "message",
            "role": "user",
            "content": [{"type": "input_text", "text": "Reply with exactly: OK"}],
        }
    ],
}

# A) classic Responses: flat tools[]
CLASSIC = dict(BASE)
CLASSIC["tools"] = [
    {
        "type": "function",
        "name": "probe_noop",
        "description": "Does nothing.",
        "parameters": {"type": "object", "properties": {}, "additionalProperties": False},
        "strict": False,
    }
]
CLASSIC["tool_choice"] = "auto"
CLASSIC["parallel_tool_calls"] = False
CLASSIC["include"] = ["reasoning.encrypted_content"]

# B) Responses Lite: tools inside input[] as additional_tools
LITE = dict(BASE)
LITE["tool_choice"] = "auto"
LITE["parallel_tool_calls"] = False
LITE["include"] = ["reasoning.encrypted_content"]
LITE["text"] = {"verbosity": "low"}
LITE["input"] = [
    {
        "type": "additional_tools",
        "id": "at_probe0001",
        "role": "developer",
        "tools": [
            {
                "type": "namespace",
                "name": "functions",
                "description": "Callable tools.",
                "tools": [
                    {
                        "type": "function",
                        "name": "probe_noop",
                        "description": "Does nothing.",
                        "parameters": {
                            "type": "object",
                            "properties": {},
                            "additionalProperties": False,
                        },
                        "strict": False,
                    }
                ],
            }
        ],
    },
    {
        "type": "message",
        "role": "user",
        "content": [{"type": "input_text", "text": "Reply with exactly: OK"}],
    },
]


def load_key():
    try:
        with open(KEY_PATH, "r", encoding="utf-8") as f:
            key = f.read().strip()
    except FileNotFoundError:
        print("KEY-MISSING: %s not found" % KEY_PATH)
        sys.exit(2)
    if not key:
        print("KEY-EMPTY")
        sys.exit(2)
    return key


def call(key, label, body):
    data = json.dumps(body).encode()
    req = urllib.request.Request(URL, data=data, method="POST")
    req.add_header("Authorization", "Bearer " + key)
    req.add_header("Content-Type", "application/json")
    try:
        with urllib.request.urlopen(req, timeout=60) as resp:
            payload = json.loads(resp.read().decode())
            text = ""
            for item in payload.get("output", []):
                for part in item.get("content", []):
                    if part.get("type") == "output_text":
                        text += part.get("text", "")
            print("[%s] HTTP %d  model=%s  text=%r" % (label, resp.status, payload.get("model"), text[:40]))
            usage = payload.get("usage") or {}
            print("        usage: %s" % json.dumps({k: usage.get(k) for k in
                  ("input_tokens", "output_tokens", "total_tokens")}))
            return True
    except urllib.error.HTTPError as e:
        raw = e.read().decode(errors="replace")
        try:
            err = json.loads(raw)
            etype = (err.get("error") or {}).get("type")
            ecode = (err.get("error") or {}).get("code")
            emsg = ((err.get("error") or {}).get("message") or "")[:220]
            print("[%s] HTTP %d  type=%s code=%s\n        %s" % (label, e.code, etype, ecode, emsg))
        except Exception:
            print("[%s] HTTP %d  %s" % (label, e.code, raw[:220]))
        return False
    except Exception as e:
        print("[%s] transport error: %s" % (label, e))
        return False


if __name__ == "__main__":
    key = load_key()
    ok_classic = call(key, "CLASSIC tools[]", CLASSIC)
    ok_lite = call(key, "LITE additional_tools", LITE)
    print()
    if ok_classic and ok_lite:
        print("结论: 两种形态都被接受 → 走经典（更简单，无需 code mode）")
    elif ok_classic:
        print("结论: 只接受经典 → 目标 B")
    elif ok_lite:
        print("结论: 只接受 additional_tools → 目标 A（需实现 RLite + code mode）")
    else:
        print("结论: 两者都被拒 → 看上方错误：model_not_found 说明该型号 API 不可用")
