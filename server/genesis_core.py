"""Driver for the C11 simulation core (bin/genesis-core).

The core speaks a tiny line protocol on stdin/stdout, one JSON object per
command. Keeping it as a long-lived subprocess means a world stays resident in
~2.5 MB of RSS and the HTTP layer never has to re-serialise the whole field
between requests.
"""

from __future__ import annotations

import json
import os
import shutil
import subprocess
import threading
from typing import Any, Dict, Optional

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DEFAULT_BINARY = os.path.join(ROOT, "bin", "genesis-core")

PRESETS = ("quantum_attraction", "pure_wave_emergent", "custom_seed")


class CoreError(RuntimeError):
    pass


class GenesisCore:
    """A live world held inside a genesis-core process."""

    def __init__(
        self,
        world_path: str,
        binary: Optional[str] = None,
        preset: Optional[str] = None,
        seed: Optional[int] = None,
        params: Optional[Dict[str, float]] = None,
        timeout: float = 120.0,
    ) -> None:
        self.world_path = world_path
        self.binary = binary or os.environ.get("GENESIS_CORE") or DEFAULT_BINARY
        self.timeout = timeout
        self._lock = threading.RLock()
        self._proc: Optional[subprocess.Popen] = None
        self._start(preset, seed, params)

    # -- process management -------------------------------------------------
    def _start(self, preset, seed, params) -> None:
        if not os.path.exists(self.binary):
            raise CoreError(
                "genesis-core binary missing at %s -- run `make` first" % self.binary
            )
        args = [self.binary, "--world", self.world_path, "--serve", "--quiet"]
        if preset:
            args += ["--preset", preset]
        if seed is not None:
            args += ["--seed", str(int(seed))]
        for key in ("energy_density", "frequency_diversity", "attraction_coupling", "thermal_gradient"):
            if params and key in params:
                flag = {
                    "energy_density": "--energy",
                    "frequency_diversity": "--freq",
                    "attraction_coupling": "--attract",
                    "thermal_gradient": "--thermal",
                }[key]
                args += [flag, repr(float(params[key]))]
        self._proc = subprocess.Popen(
            args,
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
            bufsize=1,
        )

    def _send(self, line: str) -> Dict[str, Any]:
        proc = self._proc
        if proc is None or proc.poll() is not None:
            raise CoreError("genesis-core is not running")
        try:
            proc.stdin.write(line + "\n")
            proc.stdin.flush()
            raw = proc.stdout.readline()
        except (BrokenPipeError, ValueError) as exc:  # pragma: no cover
            raise CoreError("genesis-core pipe failed: %s" % exc) from exc
        if not raw:
            err = ""
            if proc.stderr is not None:
                try:
                    err = proc.stderr.read()[-400:]
                except Exception:
                    err = ""
            raise CoreError("genesis-core closed the pipe %s" % err)
        try:
            return json.loads(raw)
        except json.JSONDecodeError as exc:  # pragma: no cover
            raise CoreError("bad response from genesis-core: %r" % raw[:200]) from exc

    # -- protocol -----------------------------------------------------------
    def step(self, epochs: int = 1) -> Dict[str, Any]:
        with self._lock:
            return self._send("STEP %d" % max(0, int(epochs)))

    def info(self) -> Dict[str, Any]:
        with self._lock:
            return self._send("INFO")

    def senses(self) -> Dict[str, Any]:
        with self._lock:
            return self._send("SENSE")

    def act(self, choice: str, a: float = 0.0, b: float = 0.0) -> Dict[str, Any]:
        with self._lock:
            return self._send("ACT %s %r %r" % (choice, float(a), float(b)))

    def save(self) -> Dict[str, Any]:
        with self._lock:
            return self._send("SAVE")

    def rss_mb(self) -> float:
        with self._lock:
            out = self._send("RSS")
            return float(out.get("rss_mb", -1.0))

    def close(self) -> None:
        with self._lock:
            proc, self._proc = self._proc, None
        if proc is None:
            return
        try:
            if proc.poll() is None:
                proc.stdin.write("QUIT\n")
                proc.stdin.flush()
        except Exception:
            pass
        try:
            proc.wait(timeout=5)
        except Exception:  # pragma: no cover
            proc.kill()
        for stream in (proc.stdin, proc.stdout, proc.stderr):
            try:
                if stream is not None:
                    stream.close()
            except Exception:
                pass

    def __enter__(self) -> "GenesisCore":
        return self

    def __exit__(self, *exc) -> None:
        self.close()


def binary_info(binary: Optional[str] = None) -> Dict[str, Any]:
    path = binary or os.environ.get("GENESIS_CORE") or DEFAULT_BINARY
    return {"path": path, "exists": os.path.exists(path), "rss_budget_mb": 100}


def available() -> bool:
    return os.path.exists(os.environ.get("GENESIS_CORE") or DEFAULT_BINARY)


def which_shell() -> str:  # pragma: no cover - convenience for diagnostics
    return shutil.which("sh") or ""
