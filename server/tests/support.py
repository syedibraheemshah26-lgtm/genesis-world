"""Shared helpers for the Python test suites."""

from __future__ import annotations

import io
import json
import os
import shutil
import subprocess
import sys
import tempfile
import threading
import time
import unittest
import urllib.error
import urllib.request
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
SERVER = os.path.dirname(HERE)
ROOT = os.path.dirname(SERVER)
sys.path.insert(0, SERVER)

from bridge import build_server  # noqa: E402
from world_store import WorldStore  # noqa: E402

FAKE_CORE = os.path.join(HERE, "fake_seedmind_core.py")


def require_binary() -> str:
    binary = os.path.join(ROOT, "bin", "genesis-core")
    if not os.path.exists(binary):
        raise unittest.SkipTest("bin/genesis-core missing; run `make` first")
    return binary


def make_seed_zip(name: str = "Aster", seed_id: str = "seed-test-1") -> bytes:
    """Build a minimal but complete SeedMind export."""
    buf = io.BytesIO()
    with zipfile.ZipFile(buf, "w", zipfile.ZIP_DEFLATED) as zf:
        zf.writestr("brain.mmap", bytes(range(256)) * 64)
        zf.writestr("cortex.mmap", b"\x00\x01\x02\x03" * 2048)
        zf.writestr("mentalese.lex", "\n".join("token_%d" % i for i in range(500)))
        zf.writestr("bond_state.json", json.dumps({"bond": 0.87, "anchor": "curious"}))
        zf.writestr(
            "seed_meta.json",
            json.dumps({"name": name, "seed_id": seed_id, "generation": 3, "created": 1.0}),
        )
    return buf.getvalue()


class ServerFixture:
    """Runs the observatory on an ephemeral port against a temp runtime."""

    def __init__(self, bootstrap: bool = False) -> None:
        self.tmp = tempfile.mkdtemp(prefix="genesis-test-")
        self.server, self.store = build_server(
            "127.0.0.1", 0, runtime=self.tmp, quiet=True, bootstrap=bootstrap
        )
        self.port = self.server.server_address[1]
        self.base = "http://127.0.0.1:%d" % self.port
        self.thread = threading.Thread(target=self.server.serve_forever, kwargs={"poll_interval": 0.05},
                                       daemon=True)
        self.thread.start()

    def close(self) -> None:
        try:
            self.server.shutdown()
        except Exception:
            pass
        self.server.server_close()
        try:
            self.store.close()
        except Exception:
            pass
        shutil.rmtree(self.tmp, ignore_errors=True)

    # -- http ---------------------------------------------------------------
    def request(self, method: str, path: str, body=None, raw: bytes = None,
                headers=None) -> tuple:
        data = None
        hdrs = dict(headers or {})
        if raw is not None:
            data = raw
        elif body is not None:
            data = json.dumps(body).encode()
            hdrs.setdefault("Content-Type", "application/json")
        req = urllib.request.Request(self.base + path, data=data, method=method, headers=hdrs)
        try:
            with urllib.request.urlopen(req, timeout=120) as resp:
                payload = resp.read()
                ctype = resp.headers.get("Content-Type", "")
                if "json" in ctype:
                    return resp.status, json.loads(payload or b"{}")
                return resp.status, payload
        except urllib.error.HTTPError as exc:
            payload = exc.read()
            try:
                return exc.code, json.loads(payload or b"{}")
            except json.JSONDecodeError:
                return exc.code, {"raw": payload[:200]}

    def get(self, path: str):
        return self.request("GET", path)

    def post(self, path: str, body=None, raw: bytes = None, headers=None):
        return self.request("POST", path, body=body, raw=raw, headers=headers)

    def delete(self, path: str):
        return self.request("DELETE", path)


def wait_for(predicate, timeout: float = 5.0, interval: float = 0.02):
    deadline = time.time() + timeout
    while time.time() < deadline:
        value = predicate()
        if value:
            return value
        time.sleep(interval)
    return predicate()
