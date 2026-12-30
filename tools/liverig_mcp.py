#!/usr/bin/env python3
"""Minimal MCP (stdio JSON-RPC) bridge for LiveRig Host's --control socket.

The app must be running with --control <port> (default app port: 8093). This
script only uses the Python standard library. It speaks MCP on stdin/stdout and
the app's one-line JSON protocol on a loopback TCP socket.
"""
import argparse
import json
import socket
import sys
import time

PROTOCOL = "2024-11-05"
SERVER = {"name": "liverig-host", "version": "1.0.0"}


def call_app(host, port, request, timeout=15.0):
    with socket.create_connection((host, port), timeout=timeout) as sock:
        sock.sendall((json.dumps(request, ensure_ascii=False) + "\n").encode("utf-8"))
        data = b""
        while b"\n" not in data:
            chunk = sock.recv(65536)
            if not chunk:
                break
            data += chunk
    line = data.split(b"\n", 1)[0].decode("utf-8", "replace")
    if not line:
        raise RuntimeError("LiveRig returned an empty response")
    return json.loads(line)


def pretty(value):
    return json.dumps(value, indent=2, ensure_ascii=False, sort_keys=False)


TOOLS = [
    {
        "name": "liverig_state",
        "description": (
            "Read LiveRig Host's complete semantic state without a screenshot: session, window, audio "
            "device, visible/open overlays, mixer SOF, selection, and every used channel with gain, pan, "
            "mute, PAFL, I/O, inserts, sends, groups, mute groups and views."
        ),
        "inputSchema": {"type": "object", "properties": {}, "additionalProperties": False},
    },
    {
        "name": "liverig_action",
        "description": (
            "Perform one action in LiveRig Host and return {ok:true} or {ok:false,error}. "
            "Actions: select, set_gain, set_pan, set_mute, set_pafl, clear_pafl, set_send, "
            "set_aux_send, set_matrix_send, set_sof, show_mixer, add, remove, rename, colour, "
            "set_io, load_plugin, remove_plugin, move_plugin, open_inserts, close_overlays, "
            "screenshot, save_rig, load_session, quit. "
            "Examples: {action:'set_gain',params:{channel:0,db:-6}}; "
            "{action:'add',params:{kind:'track'}}; {action:'select',params:{channel:3}}. "
            "Call liverig_state afterwards when you need the new state."
        ),
        "inputSchema": {
            "type": "object",
            "properties": {
                "action": {"type": "string"},
                "params": {"type": "object", "default": {}},
            },
            "required": ["action"],
            "additionalProperties": False,
        },
    },
    {
        "name": "liverig_batch",
        "description": (
            "Run several actions in order in one round trip. Each item is {action,params}. "
            "Useful for test setup (add tracks, set gains, select channels) without repeated calls. "
            "Set return_state=true to append the complete final state."
        ),
        "inputSchema": {
            "type": "object",
            "properties": {
                "actions": {
                    "type": "array",
                    "items": {
                        "type": "object",
                        "properties": {
                            "action": {"type": "string"},
                            "params": {"type": "object", "default": {}},
                        },
                        "required": ["action"],
                    },
                },
                "return_state": {"type": "boolean", "default": False},
            },
            "required": ["actions"],
            "additionalProperties": False,
        },
    },
    {
        "name": "liverig_screenshot",
        "description": (
            "Optional last resort: render the app to a PNG. Prefer liverig_state for verification. "
            "Optionally crop with x/y/w/h in client coordinates."
        ),
        "inputSchema": {
            "type": "object",
            "properties": {
                "path": {"type": "string"},
                "x": {"type": "integer"},
                "y": {"type": "integer"},
                "w": {"type": "integer"},
                "h": {"type": "integer"},
            },
            "additionalProperties": False,
        },
    },
    {
        "name": "liverig_wait",
        "description": "Wait for a number of milliseconds (useful between actions that animate or load).",
        "inputSchema": {
            "type": "object",
            "properties": {"ms": {"type": "integer", "minimum": 0, "maximum": 60000}},
            "required": ["ms"],
            "additionalProperties": False,
        },
    },
]


class Bridge:
    def __init__(self, host, port):
        self.host = host
        self.port = port
        self.seq = 0

    def app(self, request):
        self.seq += 1
        request.setdefault("id", self.seq)
        reply = call_app(self.host, self.port, request)
        if "error" in reply and not isinstance(reply.get("result"), dict):
            raise RuntimeError(pretty(reply["error"]))
        return reply.get("result", reply)

    def state(self):
        return self.app({"method": "state"})

    def action(self, action, params=None):
        return self.app({"method": "action", "action": action, "params": params or {}})

    def tool(self, name, args):
        if name == "liverig_state":
            return pretty(self.state())
        if name == "liverig_action":
            return pretty(self.action(args.get("action", ""), args.get("params")))
        if name == "liverig_batch":
            results = []
            for item in args.get("actions", []):
                results.append(self.action(item.get("action", ""), item.get("params")))
            out = {"results": results}
            if args.get("return_state"):
                out["state"] = self.state()
            return pretty(out)
        if name == "liverig_screenshot":
            params = {k: args[k] for k in ("path", "x", "y", "w", "h") if k in args}
            return pretty(self.action("screenshot", params))
        if name == "liverig_wait":
            time.sleep(max(0, min(60000, int(args.get("ms", 0)))) / 1000.0)
            return pretty({"ok": True, "waited_ms": int(args.get("ms", 0))})
        raise RuntimeError("unknown tool: " + name)


def send(message):
    sys.stdout.write(json.dumps(message, ensure_ascii=False) + "\n")
    sys.stdout.flush()


def result(request_id, value):
    send({"jsonrpc": "2.0", "id": request_id, "result": value})


def error(request_id, code, message):
    send({"jsonrpc": "2.0", "id": request_id, "error": {"code": code, "message": message}})


def main():
    # MCP is UTF-8 JSON lines; Windows consoles otherwise use the active code page
    try:
        sys.stdin.reconfigure(encoding="utf-8")
        sys.stdout.reconfigure(encoding="utf-8", newline="\n")
    except Exception:
        pass
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=8093)
    args = ap.parse_args()
    bridge = Bridge(args.host, args.port)

    for line in sys.stdin:
        line = line.strip()
        if not line:
            continue
        try:
            msg = json.loads(line)
        except Exception as exc:
            error(None, -32700, "parse error: " + str(exc))
            continue
        if not isinstance(msg, dict):
            error(None, -32600, "invalid request")
            continue
        method = msg.get("method", "")
        request_id = msg.get("id")
        is_notification = request_id is None

        try:
            if method == "initialize":
                result(request_id, {
                    "protocolVersion": PROTOCOL,
                    "capabilities": {"tools": {}},
                    "serverInfo": SERVER,
                })
            elif method in ("notifications/initialized", "initialized"):
                pass
            elif method == "ping":
                result(request_id, {})
            elif method == "tools/list":
                result(request_id, {"tools": TOOLS})
            elif method == "tools/call":
                params = msg.get("params") or {}
                name = params.get("name", "")
                arguments = params.get("arguments") or {}
                try:
                    text = bridge.tool(name, arguments)
                    result(request_id, {
                        "content": [{"type": "text", "text": text}],
                        "isError": False,
                    })
                except Exception as exc:
                    result(request_id, {
                        "content": [{"type": "text", "text": "LiveRig error: " + str(exc)}],
                        "isError": True,
                    })
            elif method in ("resources/list", "prompts/list"):
                result(request_id, {"resources": []} if method == "resources/list" else {"prompts": []})
            else:
                if not is_notification:
                    error(request_id, -32601, "method not found: " + method)
        except Exception as exc:
            if not is_notification:
                error(request_id, -32603, "internal error: " + str(exc))


if __name__ == "__main__":
    main()
