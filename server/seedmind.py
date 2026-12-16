"""SeedMind sensory receptor bridge.

A SeedMind archive (brain.mmap, cortex.mmap, mentalese.lex, bond_state.json,
seed_meta.json) is imported and run as an embodied inhabitant of a world seed.
The bridge enforces the contract that matters:

  * the archive is never parsed -- members are streamed to disk, and only
    seed_meta.json is ever read (for a display name);
  * the inhabitant receives nothing but sensory frames: sight, hearing,
    touch/temperature/proprioception. No field dumps, no organism tables,
    no world internals of any kind;
  * the inhabitant's ANCHOR_AGENCY choices are routed back into the physics
    core as real actions.

If no seedmind-core executable is available the bridge runs a deterministic
proxy policy that is itself driven only by the sensory frame, so the whole
loop remains testable and demonstrable without the SeedMind runtime present.
"""

from __future__ import annotations

import hashlib
import io
import json
import math
import os
import queue
import shutil
import subprocess
import threading
import time
import zipfile
from typing import Any, Dict, List, Optional, Tuple

REQUIRED_MEMBERS = (
    "brain.mmap",
    "cortex.mmap",
    "mentalese.lex",
    "bond_state.json",
    "seed_meta.json",
)

ACTION_CHOICES = (
    "move",
    "inspect",
    "touch_or_lift",
    "combine_or_use",
    "vocalize",
    "rest",
)
# "turn" is a motor primitive the body also accepts, but it is not one of the
# six ANCHOR_AGENCY choices an inhabitant is scored on.
MOTOR_CHOICES = ACTION_CHOICES + ("turn",)

# The complete vocabulary an inhabitant may receive. Anything outside this
# whitelist is dropped before it reaches the Seed.
SENSORY_KEYS = {
    "sight": {"w", "h", "luminance", "depth", "edges", "motion"},
    "hearing": {"bands", "cadence"},
    "touch": {"resistance", "roughness", "thermal_warmth", "effort_load"},
    "proprioception": {"x", "y", "heading", "body_energy", "carried", "water_depth",
                       "organisms_visible"},
}
SENSORY_CHANNELS = tuple(SENSORY_KEYS)


class SeedImportError(ValueError):
    pass


# --------------------------------------------------------------------------
# archive import
# --------------------------------------------------------------------------
def _safe_member(name: str) -> bool:
    if not name or name.startswith("/") or name.startswith("\\"):
        return False
    parts = name.replace("\\", "/").split("/")
    return all(p not in ("", ".", "..") for p in parts)


def import_seed_archive(data: bytes, seeds_root: str) -> Dict[str, Any]:
    """Extract a SeedMind .zip into seeds_root and return its manifest.

    Only seed_meta.json is read. Every other member is copied byte-for-byte.
    """
    try:
        zf = zipfile.ZipFile(io.BytesIO(data))
    except zipfile.BadZipFile as exc:
        raise SeedImportError("not a zip archive: %s" % exc) from exc

    names = zf.namelist()
    missing = [m for m in REQUIRED_MEMBERS if m not in names]
    if missing:
        raise SeedImportError("seed archive is missing: %s" % ", ".join(missing))
    for name in names:
        if not _safe_member(name):
            raise SeedImportError("unsafe member path: %r" % name)

    seed_id = "seed-" + hashlib.sha256(data).hexdigest()[:12]
    dest = os.path.join(seeds_root, seed_id)
    if os.path.isdir(dest):
        shutil.rmtree(dest)
    os.makedirs(dest, exist_ok=True)

    files: List[Dict[str, Any]] = []
    read_files: List[str] = []
    for name in names:
        if name.endswith("/"):
            continue
        info = zf.getinfo(name)
        target = os.path.join(dest, name)
        os.makedirs(os.path.dirname(target) or dest, exist_ok=True)
        with zf.open(name) as src, open(target, "wb") as dst:
            shutil.copyfileobj(src, dst, length=1 << 20)
        files.append({"name": name, "bytes": info.file_size})

    # the only member whose contents we look at: identity metadata
    meta: Dict[str, Any] = {}
    try:
        with zf.open("seed_meta.json") as fh:
            meta = json.loads(fh.read().decode("utf-8", "replace") or "{}")
        read_files.append("seed_meta.json")
    except Exception:
        meta = {}
    zf.close()

    name = str(meta.get("name") or meta.get("seed_name") or seed_id)
    manifest = {
        "id": seed_id,
        "name": name,
        "dir": dest,
        "files": files,
        "bytes": sum(f["bytes"] for f in files),
        "read_files": read_files,
        "meta": {
            "name": name,
            "generation": meta.get("generation"),
            "bond": meta.get("bond"),
            "created": meta.get("created"),
        },
        "imported_at": time.time(),
    }
    with open(os.path.join(dest, "genesis_import.json"), "w", encoding="utf-8") as fh:
        json.dump(manifest, fh, indent=2)
    return manifest


def load_seed_manifests(seeds_root: str) -> List[Dict[str, Any]]:
    out: List[Dict[str, Any]] = []
    if not os.path.isdir(seeds_root):
        return out
    for entry in sorted(os.listdir(seeds_root)):
        path = os.path.join(seeds_root, entry, "genesis_import.json")
        if os.path.isfile(path):
            try:
                with open(path, encoding="utf-8") as fh:
                    out.append(json.load(fh))
            except Exception:
                continue
    return out


# --------------------------------------------------------------------------
# frame construction
# --------------------------------------------------------------------------
def build_frame(senses: Dict[str, Any], tick: int) -> Dict[str, Any]:
    """Project the core's sense document onto the receptor whitelist."""
    frame: Dict[str, Any] = {"type": "sensory_frame", "tick": int(tick)}
    for channel, allowed in SENSORY_KEYS.items():
        src = senses.get(channel) or {}
        frame[channel] = {k: v for k, v in src.items() if k in allowed}
    return frame


def frame_violations(frame: Dict[str, Any]) -> List[str]:
    bad = [k for k in frame if k not in ("type", "tick") and k not in SENSORY_CHANNELS]
    for channel, allowed in SENSORY_KEYS.items():
        if channel in frame:
            bad.extend("%s.%s" % (channel, k) for k in frame[channel] if k not in allowed)
    return bad


# --------------------------------------------------------------------------
# proxy mind: a stand-in that also only ever sees the frame
# --------------------------------------------------------------------------
class ProxyMind:
    """Deterministic, sensory-only policy used when seedmind-core is absent."""

    mode = "proxy"

    def __init__(self) -> None:
        self.tick = 0
        self.last_say = 0.0

    def decide(self, frame: Dict[str, Any]) -> Tuple[str, Dict[str, float]]:
        self.tick += 1
        sight = frame.get("sight") or {}
        touch = frame.get("touch") or {}
        body = frame.get("proprioception") or {}
        depth = sight.get("depth") or []
        lum = sight.get("luminance") or []
        w = int(sight.get("w") or 16)
        h = int(sight.get("h") or 12)

        energy = float(body.get("body_energy") or 0.0)
        heading = float(body.get("heading") or 0.0)
        carried = float(body.get("carried") or 0.0)
        resistance = float(touch.get("resistance") or 0.0)
        warmth = float(touch.get("thermal_warmth") or 0.0)

        def depth_at(col_frac: float) -> float:
            if not depth:
                return 1.0
            col = min(w - 1, max(0, int(col_frac * w)))
            total = 0.0
            for row in range(h):
                total += float(depth[row * w + col])
            return total / max(1, h)

        forward = depth_at(0.5)
        left = depth_at(0.2)
        right = depth_at(0.8)

        if energy < 0.55:
            return "rest", {}
        if carried > 0.45 and resistance < 0.35:
            return "combine_or_use", {}
        if resistance > 0.62 and carried < 0.45 and self.tick % 3 == 0:
            return "touch_or_lift", {}
        if self.tick % 17 == 0:
            return "vocalize", {}
        if self.tick % 11 == 0:
            return "inspect", {}
        if forward < 0.18 or (left < forward * 0.6 and right < forward * 0.6):
            return "turn", {"angle": 0.9}
        cos_h, sin_h = math.cos(heading), math.sin(heading)
        if abs(cos_h) >= abs(sin_h):
            return "move", {"dx": 1 if cos_h >= 0 else -1, "dy": 0}
        return "move", {"dx": 0, "dy": 1 if sin_h >= 0 else -1}

    def speak(self, frame: Dict[str, Any]) -> Optional[str]:
        touch = frame.get("touch") or {}
        hearing = frame.get("hearing") or {}
        bands = hearing.get("bands") or []
        loud = max(range(len(bands)), key=lambda i: bands[i]) if bands else 0
        warmth = float(touch.get("thermal_warmth") or 0.0)
        effort = float(touch.get("effort_load") or 0.0)
        lines = [
            "the ground here reads warmth %.2f under an effort of %.2f" % (warmth, effort),
            "something is sounding in band %d; the air carries it low" % loud,
            "the light is uneven ahead -- I will follow the open side",
        ]
        return lines[self.tick % len(lines)]


# --------------------------------------------------------------------------
# the bridge
# --------------------------------------------------------------------------
class SeedMindBridge:
    """Embodies one Seed inside one world through senses and actions only."""

    def __init__(self, seed: Dict[str, Any], core, logger=None) -> None:
        self.seed = seed
        self.core = core
        self.log = logger or (lambda *a, **k: None)
        self.tick = 0
        self.frames_sent = 0
        self.actions_applied = 0
        self.action_log: List[Dict[str, Any]] = []
        self.chat: List[Dict[str, Any]] = []
        self.last_action: Optional[Dict[str, Any]] = None
        self._proc: Optional[subprocess.Popen] = None
        self._reader: Optional[threading.Thread] = None
        self._actions: "queue.Queue[Dict[str, Any]]" = queue.Queue()
        self._says: "queue.Queue[str]" = queue.Queue()
        self._stop = threading.Event()
        self._proxy = ProxyMind()
        self._last_frame: Dict[str, Any] = {}
        self.binary = os.environ.get("SEEDMIND_CORE", "")
        self.mode = "seedmind-core" if self.binary and os.path.exists(self.binary) else "proxy"
        self.ready = False

    # -- lifecycle ---------------------------------------------------------
    def start(self) -> None:
        if self.mode == "seedmind-core":
            self._spawn()
        self.chat.append(
            {
                "who": "system",
                "text": "Seed %s embodied in the world (%s mode)"
                % (self.seed.get("name", "unknown"), self.mode),
                "t": time.time(),
            }
        )

    def _spawn(self) -> None:
        args = [self.binary, "--seed", self.seed.get("dir", ""), "--protocol", "1"]
        self._proc = subprocess.Popen(
            args,
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=subprocess.DEVNULL,
            text=True,
            bufsize=1,
        )
        self._reader = threading.Thread(target=self._read_loop, daemon=True)
        self._reader.start()
        self._write({"type": "hello", "protocol": 1, "seed_id": self.seed.get("id")})

    def _read_loop(self) -> None:
        proc = self._proc
        if proc is None or proc.stdout is None:
            return
        while not self._stop.is_set():
            line = proc.stdout.readline()
            if not line:
                break
            line = line.strip()
            if not line:
                continue
            try:
                msg = json.loads(line)
            except json.JSONDecodeError:
                self.log("seedmind-core emitted non-JSON: %r", line[:120])
                continue
            kind = msg.get("type")
            if kind == "action":
                self._actions.put(msg)
            elif kind == "say":
                text = str(msg.get("text", ""))
                self.chat.append({"who": "seed", "text": text, "t": time.time()})
                self._says.put(text)
            elif kind == "ready":
                self.ready = True
            elif kind == "mentalese":
                # opaque internal tokens: recorded, never interpreted
                self.log("mentalese tokens: %d", len(msg.get("tokens") or []))
        self.ready = False

    def _write(self, msg: Dict[str, Any]) -> bool:
        proc = self._proc
        if proc is None or proc.poll() is not None or proc.stdin is None:
            return False
        try:
            proc.stdin.write(json.dumps(msg) + "\n")
            proc.stdin.flush()
            return True
        except Exception:
            return False

    def stop(self) -> None:
        self._stop.set()
        if self._proc is not None:
            self._write({"type": "bye"})
            proc, self._proc = self._proc, None
            try:
                proc.wait(timeout=2)
            except Exception:
                proc.kill()
            for stream in (proc.stdin, proc.stdout, proc.stderr):
                try:
                    if stream is not None:
                        stream.close()
                except Exception:
                    pass
        self.mode = "stopped"

    # -- the loop ----------------------------------------------------------
    def step(self, senses: Dict[str, Any]) -> Optional[Dict[str, Any]]:
        """Stream one sensory frame in, apply one agency choice out."""
        self.tick += 1
        frame = build_frame(senses, self.tick)
        self._last_frame = frame
        self.frames_sent += 1
        choice: Optional[str] = None
        args: Dict[str, float] = {}

        if self.mode == "seedmind-core" and self._proc is not None:
            self._write(frame)
            try:
                msg = self._actions.get(timeout=1.5)
                choice = str(msg.get("choice") or "")
                args = msg.get("args") or {}
            except queue.Empty:
                choice = None
        else:
            choice, args = self._proxy.decide(frame)
            if self.tick % 23 == 0:
                line = self._proxy.speak(frame)
                if line:
                    self.chat.append({"who": "seed", "text": line, "t": time.time()})
                    self._says.put(line)

        if choice not in MOTOR_CHOICES:
            return None
        a = float(args.get("dx", args.get("angle", 0.0)) or 0.0)
        b = float(args.get("dy", 0.0) or 0.0)
        result = self.core.act(choice, a, b)
        entry = {
            "tick": self.tick,
            "choice": choice,
            "args": {"a": a, "b": b},
            "ok": bool(result.get("ok")),
            "result": result.get("result", ""),
            "t": time.time(),
        }
        self.action_log.append(entry)
        del self.action_log[:-60]
        self.last_action = entry
        self.actions_applied += 1
        return entry

    def send_message(self, text: str, wait: float = 2.0) -> str:
        self.chat.append({"who": "human", "text": text, "t": time.time()})
        if self.mode == "seedmind-core" and self._proc is not None:
            if not self._write({"type": "message", "text": text}):
                return "(the seed is not listening)"
            deadline = time.time() + wait
            while time.time() < deadline:
                try:
                    return self._says.get(timeout=max(0.05, deadline - time.time()))
                except queue.Empty:
                    break
            return "(no answer yet)"
        # the proxy answers from the last frame it actually sensed
        line = self._proxy.speak(self._last_frame) or "..."
        self.chat.append({"who": "seed", "text": line, "t": time.time()})
        return line

    def status(self) -> Dict[str, Any]:
        return {
            "seed_id": self.seed.get("id"),
            "seed_name": self.seed.get("name"),
            "mode": self.mode,
            "ready": self.ready,
            "tick": self.tick,
            "frames_sent": self.frames_sent,
            "actions_applied": self.actions_applied,
            "last_action": self.last_action,
            "chat": self.chat[-12:],
        }
