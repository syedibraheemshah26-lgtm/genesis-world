#!/usr/bin/env python3
"""genesis-world observatory: localhost HTTP API + static workstation UI.

    python3 server/bridge.py --port 8440

Everything is Python standard library. The heavy lifting happens in the C11
core; this process owns world bookkeeping, the SeedMind receptor bridge and
the web front end.
"""

from __future__ import annotations

import argparse
import json
import mimetypes
import os
import posixpath
import re
import signal
import sys
import threading
import traceback
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from typing import Any, Dict, Optional, Tuple
from urllib.parse import urlparse

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
sys.path.insert(0, HERE)

from genesis_core import CoreError, binary_info  # noqa: E402
from seedmind import ACTION_CHOICES, SeedImportError  # noqa: E402
from world_store import PRESET_DEFAULTS, WorldError, WorldStore  # noqa: E402

WEB_ROOT = os.path.join(ROOT, "web")
MAX_BODY = 256 * 1024 * 1024

WORLD_RE = re.compile(r"^/api/worlds/([A-Za-z0-9_-]+)(/.*)?$")


class Api:
    def __init__(self, store: WorldStore) -> None:
        self.store = store

    # -- helpers -----------------------------------------------------------
    def health(self) -> Dict[str, Any]:
        return {
            "ok": True,
            "service": "genesis-world",
            "version": "1.0.0",
            "engine": binary_info(),
            "worlds": len(self.store.list_worlds()),
            "active": self.store.active,
            "action_choices": list(ACTION_CHOICES),
            "presets": list(PRESET_DEFAULTS),
        }

    def list_worlds(self) -> Dict[str, Any]:
        return {"worlds": self.store.list_worlds(), "active": self.store.active}

    def create_world(self, body: Dict[str, Any]) -> Tuple[int, Dict[str, Any]]:
        preset = body.get("preset") or "quantum_attraction"
        meta = self.store.create(
            name=body.get("name"),
            preset=preset,
            params=body.get("params"),
            seed=body.get("seed"),
        )
        world = self.store.get(meta["id"])
        return 201, {
            "ok": True,
            "world": {
                "id": world.id,
                "name": meta["name"],
                "preset": meta["preset"],
                "params": meta["params"],
                "epoch": meta["epoch"],
                "seed": meta["seed_number"],
            },
        }

    def delete_world(self, world_id: str) -> Tuple[int, Dict[str, Any]]:
        self.store.delete(world_id)
        return 200, {"ok": True, "active": self.store.active}

    def activate(self, world_id: str) -> Tuple[int, Dict[str, Any]]:
        return 200, self.store.activate(world_id)

    def state(self, world_id: str) -> Tuple[int, Dict[str, Any]]:
        world = self.store.get(world_id)
        with world.lock:
            return 200, world.state()

    def senses(self, world_id: str, tick: int = 1) -> Tuple[int, Dict[str, Any]]:
        world = self.store.get(world_id)
        with world.lock:
            out = world.senses(tick_epochs=tick)
            out["id"] = world_id
            return 200, out

    def evolve(self, world_id: str, body: Dict[str, Any]) -> Tuple[int, Dict[str, Any]]:
        epochs = int(body.get("epochs", 1000))
        epochs = max(0, min(epochs, 200_000))
        world = self.store.get(world_id)
        with world.lock:
            out = world.evolve(epochs)
        return 200, {"ok": True, "epochs": epochs, **out}

    def act(self, world_id: str, body: Dict[str, Any]) -> Tuple[int, Dict[str, Any]]:
        choice = str(body.get("choice", ""))
        if choice not in ACTION_CHOICES and choice != "turn":
            return 400, {"ok": False, "error": "unknown action choice: %s" % choice}
        world = self.store.get(world_id)
        with world.lock:
            out = world.act(choice, float(body.get("a", 0.0)), float(body.get("b", 0.0)))
            out["senses"] = world.core.senses() if world.core else {}
        return 200, out

    def import_seed(self, world_id: str, data: bytes) -> Tuple[int, Dict[str, Any]]:
        if not data:
            return 400, {"ok": False, "error": "empty upload"}
        world = self.store.get(world_id)
        with world.lock:
            manifest = self.store.import_seed(data, world_id)
            status = world.bridge.status() if world.bridge else None
        return 200, {
            "ok": True,
            "seed": {
                "id": manifest["id"],
                "name": manifest["name"],
                "bytes": manifest["bytes"],
                "files": [f["name"] for f in manifest["files"]],
                "read_files": manifest["read_files"],
            },
            "inhabitant": status,
        }

    def eject(self, world_id: str) -> Tuple[int, Dict[str, Any]]:
        world = self.store.get(world_id)
        with world.lock:
            return 200, world.eject()

    def message(self, world_id: str, body: Dict[str, Any]) -> Tuple[int, Dict[str, Any]]:
        text = str(body.get("text", "")).strip()
        if not text:
            return 400, {"ok": False, "error": "empty message"}
        world = self.store.get(world_id)
        if world.bridge is None:
            return 409, {"ok": False, "error": "no seed inhabits this world"}
        with world.lock:
            reply = world.bridge.send_message(text)
        return 200, {"ok": True, "reply": reply, "inhabitant": world.bridge.status()}

    def seeds(self) -> Dict[str, Any]:
        return {"seeds": self.store.seeds()}


class Handler(BaseHTTPRequestHandler):
    server_version = "genesis-world/1.0"
    api: Api
    quiet = False

    # -- plumbing ----------------------------------------------------------
    def log_message(self, fmt: str, *args: Any) -> None:
        if not self.quiet:
            sys.stderr.write("[genesis] %s\n" % (fmt % args))

    def _json(self, code: int, payload: Dict[str, Any]) -> None:
        body = json.dumps(payload).encode("utf-8")
        self.send_response(code)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", "no-store")
        self.end_headers()
        try:
            self.wfile.write(body)
        except (BrokenPipeError, ConnectionResetError):
            pass

    def _read_body(self) -> bytes:
        length = int(self.headers.get("Content-Length") or 0)
        if length <= 0:
            return b""
        if length > MAX_BODY:
            raise WorldError("upload too large")
        chunks = []
        remaining = length
        while remaining > 0:
            chunk = self.rfile.read(min(remaining, 1 << 20))
            if not chunk:
                break
            chunks.append(chunk)
            remaining -= len(chunk)
        return b"".join(chunks)

    def _json_body(self) -> Dict[str, Any]:
        raw = self._read_body()
        if not raw:
            return {}
        try:
            return json.loads(raw.decode("utf-8"))
        except (json.JSONDecodeError, UnicodeDecodeError) as exc:
            raise WorldError("invalid JSON body: %s" % exc) from exc

    def _static(self, path: str) -> None:
        rel = posixpath.normpath(path.lstrip("/")) if path != "/" else "index.html"
        if rel.startswith("..") or rel.startswith("/"):
            self._json(403, {"ok": False, "error": "forbidden"})
            return
        full = os.path.join(WEB_ROOT, rel)
        if not os.path.isfile(full):
            self._json(404, {"ok": False, "error": "not found: %s" % rel})
            return
        ctype = mimetypes.guess_type(full)[0] or "application/octet-stream"
        with open(full, "rb") as fh:
            body = fh.read()
        self.send_response(200)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", "no-cache")
        self.end_headers()
        try:
            self.wfile.write(body)
        except (BrokenPipeError, ConnectionResetError):
            pass

    # -- routing -----------------------------------------------------------
    def do_GET(self) -> None:
        self._dispatch("GET")

    def do_POST(self) -> None:
        self._dispatch("POST")

    def do_DELETE(self) -> None:
        self._dispatch("DELETE")

    def _dispatch(self, method: str) -> None:
        parsed = urlparse(self.path)
        path = parsed.path
        try:
            if not path.startswith("/api/"):
                if method != "GET":
                    self._json(405, {"ok": False, "error": "method not allowed"})
                    return
                self._static(path)
                return

            if path == "/api/health" and method == "GET":
                self._json(200, self.api.health())
                return
            if path == "/api/worlds" and method == "GET":
                self._json(200, self.api.list_worlds())
                return
            if path == "/api/worlds" and method == "POST":
                code, payload = self.api.create_world(self._json_body())
                self._json(code, payload)
                return
            if path == "/api/seeds" and method == "GET":
                self._json(200, self.api.seeds())
                return
            if path == "/api/engine" and method == "GET":
                self._json(200, {"ok": True, **binary_info()})
                return

            match = WORLD_RE.match(path)
            if match:
                world_id, rest = match.group(1), (match.group(2) or "")
                if rest in ("", "/") and method == "DELETE":
                    code, payload = self.api.delete_world(world_id)
                    self._json(code, payload)
                    return
                if rest == "/activate" and method == "POST":
                    code, payload = self.api.activate(world_id)
                    self._json(code, payload)
                    return
                if rest == "/state" and method == "GET":
                    code, payload = self.api.state(world_id)
                    self._json(code, payload)
                    return
                if rest == "/senses" and method == "GET":
                    tick = 1
                    if parsed.query:
                        for part in parsed.query.split("&"):
                            if part.startswith("tick="):
                                try:
                                    tick = int(part.split("=", 1)[1])
                                except ValueError:
                                    tick = 1
                    code, payload = self.api.senses(world_id, max(0, min(tick, 500)))
                    self._json(code, payload)
                    return
                if rest == "/evolve" and method == "POST":
                    code, payload = self.api.evolve(world_id, self._json_body())
                    self._json(code, payload)
                    return
                if rest == "/act" and method == "POST":
                    code, payload = self.api.act(world_id, self._json_body())
                    self._json(code, payload)
                    return
                if rest == "/import-seed" and method == "POST":
                    data = self._read_body()
                    code, payload = self.api.import_seed(world_id, data)
                    self._json(code, payload)
                    return
                if rest == "/eject" and method == "POST":
                    code, payload = self.api.eject(world_id)
                    self._json(code, payload)
                    return
                if rest == "/companion/message" and method == "POST":
                    code, payload = self.api.message(world_id, self._json_body())
                    self._json(code, payload)
                    return

            self._json(404, {"ok": False, "error": "no route for %s %s" % (method, path)})
        except WorldError as exc:
            self._json(400, {"ok": False, "error": str(exc)})
        except SeedImportError as exc:
            self._json(422, {"ok": False, "error": str(exc)})
        except CoreError as exc:
            self._json(500, {"ok": False, "error": "simulation core error: %s" % exc})
        except (BrokenPipeError, ConnectionResetError):
            pass
        except Exception as exc:  # pragma: no cover
            traceback.print_exc()
            self._json(500, {"ok": False, "error": "%s: %s" % (type(exc).__name__, exc)})


def build_server(host: str, port: int, runtime: Optional[str] = None, quiet: bool = False,
                 bootstrap: bool = True) -> Tuple[ThreadingHTTPServer, WorldStore]:
    store = WorldStore(runtime) if runtime else WorldStore()
    if bootstrap and not store.list_worlds():
        store.create(name="Primordial A", preset="quantum_attraction")
        store.create(name="Pure Wave B", preset="pure_wave_emergent")
        store.activate(store.list_worlds()[0]["id"])
    api = Api(store)

    handler = type("BoundHandler", (Handler,), {"api": api, "quiet": quiet})
    httpd = ThreadingHTTPServer((host, port), handler)
    httpd.daemon_threads = True
    return httpd, store


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description="genesis-world observatory")
    parser.add_argument("--host", default="127.0.0.1")
    parser.add_argument("--port", type=int, default=8440)
    parser.add_argument("--runtime", default=None, help="runtime directory for worlds")
    parser.add_argument("--quiet", action="store_true")
    parser.add_argument("--no-bootstrap", action="store_true")
    args = parser.parse_args(argv)

    httpd, store = build_server(
        args.host, args.port, args.runtime, args.quiet, bootstrap=not args.no_bootstrap
    )
    url = "http://%s:%d" % (args.host, httpd.server_address[1])

    def shutdown(*_a):
        if not args.quiet:
            sys.stderr.write("\n[genesis] shutting down\n")
        threading.Thread(target=httpd.shutdown, daemon=True).start()

    signal.signal(signal.SIGINT, shutdown)
    signal.signal(signal.SIGTERM, shutdown)

    print("genesis-world observatory -> %s" % url, flush=True)
    print("  worlds: %d   runtime: %s" % (len(store.list_worlds()), store.runtime), flush=True)
    try:
        httpd.serve_forever(poll_interval=0.2)
    finally:
        store.close()
        httpd.server_close()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
