"""Multi-world seed manager.

Each world seed lives in runtime/worlds/<world_id>/ as a C11 world file plus a
small manifest. Worlds are independent: hatching, evolving, inhabiting or
deleting one never touches another.
"""

from __future__ import annotations

import json
import os
import shutil
import threading
import time
import uuid
from collections import deque
from typing import Any, Dict, List, Optional

from genesis_core import CoreError, GenesisCore
from seedmind import SeedMindBridge, import_seed_archive, load_seed_manifests

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
RUNTIME = os.environ.get("GENESIS_RUNTIME", os.path.join(ROOT, "runtime"))

PRESET_DEFAULTS = {
    "quantum_attraction": {
        "energy_density": 1.0,
        "frequency_diversity": 0.55,
        "attraction_coupling": 0.75,
        "thermal_gradient": 0.6,
    },
    "pure_wave_emergent": {
        "energy_density": 1.0,
        "frequency_diversity": 0.55,
        "attraction_coupling": 0.0,
        "thermal_gradient": 0.6,
    },
    "custom_seed": {
        "energy_density": 1.0,
        "frequency_diversity": 0.55,
        "attraction_coupling": 0.35,
        "thermal_gradient": 0.6,
    },
}

PARAM_BOUNDS = {
    "energy_density": (0.05, 3.0),
    "frequency_diversity": (0.0, 1.0),
    "attraction_coupling": (0.0, 1.0),
    "thermal_gradient": (0.0, 1.0),
}


class WorldError(RuntimeError):
    pass


def _clamp_params(preset: str, params: Optional[Dict[str, Any]]) -> Dict[str, float]:
    base = dict(PRESET_DEFAULTS.get(preset, PRESET_DEFAULTS["quantum_attraction"]))
    for key, (lo, hi) in PARAM_BOUNDS.items():
        if params and key in params:
            try:
                base[key] = min(hi, max(lo, float(params[key])))
            except (TypeError, ValueError):
                raise WorldError("parameter %s is not a number" % key)
    if preset == "pure_wave_emergent":
        base["attraction_coupling"] = 0.0
    return base


class WorldRuntime:
    """One world seed: its manifest, its core process and its inhabitant."""

    def __init__(self, store: "WorldStore", meta: Dict[str, Any]) -> None:
        self.store = store
        self.meta = meta
        self.lock = threading.RLock()
        self.core: Optional[GenesisCore] = None
        self.bridge: Optional[SeedMindBridge] = None
        self.last_senses: Dict[str, Any] = {}
        self.recent_actions: deque = deque(maxlen=40)
        self.ticks = 0
        self.dirty = 0

    # -- paths -------------------------------------------------------------
    @property
    def id(self) -> str:
        return self.meta["id"]

    @property
    def dir(self) -> str:
        return os.path.join(self.store.worlds_root, self.id)

    @property
    def world_file(self) -> str:
        return os.path.join(self.dir, "world.bin")

    # -- core --------------------------------------------------------------
    def ensure_core(self) -> GenesisCore:
        if self.core is None:
            # the core hatches a fresh world when the file is absent, then SAVE
            # materialises it, so a brand-new seed needs no special case here
            self.core = GenesisCore(
                self.world_file,
                preset=self.meta.get("preset"),
                seed=self.meta.get("seed_number"),
                params=self.meta.get("params"),
            )
        return self.core

    def ensure_bridge(self) -> None:
        """Re-attach a resident seed after a restart, from its manifest."""
        if self.bridge is not None:
            return
        record = self.meta.get("inhabitant")
        if not isinstance(record, dict) or not record.get("id"):
            return
        for manifest in load_seed_manifests(self.store.seeds_root):
            if manifest.get("id") == record["id"]:
                self.inhabit(manifest)
                return
        self.meta.pop("inhabitant", None)

    def state(self) -> Dict[str, Any]:
        self.ensure_bridge()
        core = self.ensure_core()
        info = core.info()
        info["id"] = self.id
        info["name"] = self.meta.get("name", self.id)
        info["created"] = self.meta.get("created")
        info["inhabitant"] = self.bridge.status() if self.bridge else None
        info["seed_package"] = self.meta.get("inhabitant")
        return info

    def senses(self, tick_epochs: int = 1) -> Dict[str, Any]:
        self.ensure_bridge()
        core = self.ensure_core()
        epoch = self.meta.get("epoch", 0)
        if tick_epochs > 0:
            stepped = core.step(tick_epochs)
            epoch = stepped.get("epoch", epoch)
            self.meta["epoch"] = epoch
        senses = core.senses()
        self.last_senses = senses
        self.ticks += 1
        action = None
        if self.bridge is not None:
            try:
                action = self.bridge.step(senses)
            except CoreError as exc:  # pragma: no cover
                action = {"error": str(exc)}
            if action:
                self.recent_actions.append(action)
                self.dirty += 1
        self.dirty += 1
        if self.dirty >= 12:
            self.persist()
        return {
            "epoch": epoch,
            "senses": senses,
            "action": action,
            "actions": list(self.recent_actions)[-8:],
            "inhabitant": self.bridge.status() if self.bridge else None,
        }

    def persist(self) -> None:
        if self.core is None:
            return
        try:
            self.core.save()
            info = self.core.info()
            self.meta["epoch"] = info.get("epoch", self.meta.get("epoch", 0))
            self.dirty = 0
            self.store.write_meta(self)
        except CoreError:
            pass

    def evolve(self, epochs: int) -> Dict[str, Any]:
        core = self.ensure_core()
        out = core.step(epochs)
        self.meta["epoch"] = out.get("epoch", self.meta.get("epoch", 0))
        self.persist()
        return out

    def act(self, choice: str, a: float = 0.0, b: float = 0.0) -> Dict[str, Any]:
        core = self.ensure_core()
        out = core.act(choice, a, b)
        self.dirty += 1
        if self.dirty >= 8:
            self.persist()
        return out

    # -- inhabitant --------------------------------------------------------
    def inhabit(self, seed: Dict[str, Any]) -> Dict[str, Any]:
        if self.bridge is not None:
            self.bridge.stop()
        self.bridge = SeedMindBridge(seed, self.ensure_core(), logger=lambda *a: None)
        self.bridge.start()
        self.meta["inhabitant"] = {"id": seed.get("id"), "name": seed.get("name")}
        self.store.write_meta(self)
        return self.bridge.status()

    def eject(self) -> Dict[str, Any]:
        if self.bridge is not None:
            self.bridge.stop()
            self.bridge = None
        self.meta.pop("inhabitant", None)
        self.store.write_meta(self)
        return {"ok": True, "inhabitant": None}

    def close(self) -> None:
        if self.bridge is not None:
            self.bridge.stop()
            self.bridge = None
        if self.core is not None:
            try:
                self.core.save()
            except CoreError:
                pass
            self.core.close()
            self.core = None


class WorldStore:
    def __init__(self, runtime: str = RUNTIME) -> None:
        self.runtime = runtime
        self.worlds_root = os.path.join(runtime, "worlds")
        self.seeds_root = os.path.join(runtime, "seeds")
        os.makedirs(self.worlds_root, exist_ok=True)
        os.makedirs(self.seeds_root, exist_ok=True)
        self._lock = threading.RLock()
        self._worlds: Dict[str, WorldRuntime] = {}
        self.active: Optional[str] = None
        self._load()

    # -- persistence -------------------------------------------------------
    def _state_path(self) -> str:
        return os.path.join(self.runtime, "state.json")

    def _load(self) -> None:
        for entry in sorted(os.listdir(self.worlds_root)):
            meta_path = os.path.join(self.worlds_root, entry, "meta.json")
            if not os.path.isfile(meta_path):
                continue
            try:
                with open(meta_path, encoding="utf-8") as fh:
                    meta = json.load(fh)
            except Exception:
                continue
            # migrate manifests written before the inhabitant key was renamed
            if isinstance(meta.get("seed"), dict):
                meta.setdefault("inhabitant", meta.pop("seed"))
            self._worlds[meta["id"]] = WorldRuntime(self, meta)
        try:
            with open(self._state_path(), encoding="utf-8") as fh:
                self.active = json.load(fh).get("active")
        except Exception:
            self.active = None
        if self.active not in self._worlds:
            self.active = next(iter(self._worlds), None)

    def write_meta(self, world: WorldRuntime) -> None:
        os.makedirs(world.dir, exist_ok=True)
        tmp = os.path.join(world.dir, "meta.json.tmp")
        with open(tmp, "w", encoding="utf-8") as fh:
            json.dump(world.meta, fh, indent=2)
        os.replace(tmp, os.path.join(world.dir, "meta.json"))
        with open(self._state_path(), "w", encoding="utf-8") as fh:
            json.dump({"active": self.active}, fh)

    # -- CRUD --------------------------------------------------------------
    def list_worlds(self) -> List[Dict[str, Any]]:
        with self._lock:
            out = []
            for world in self._worlds.values():
                out.append(
                    {
                        "id": world.id,
                        "name": world.meta.get("name", world.id),
                        "preset": world.meta.get("preset"),
                        "params": world.meta.get("params"),
                        "seed": world.meta.get("seed_number"),
                        "epoch": world.meta.get("epoch", 0),
                        "created": world.meta.get("created"),
                        "inhabitant": world.meta.get("inhabitant"),
                        "active": world.id == self.active,
                    }
                )
            out.sort(key=lambda w: w.get("created") or 0)
            return out

    def get(self, world_id: str) -> WorldRuntime:
        with self._lock:
            world = self._worlds.get(world_id)
        if world is None:
            raise WorldError("no such world: %s" % world_id)
        return world

    def create(
        self,
        name: Optional[str] = None,
        preset: str = "quantum_attraction",
        params: Optional[Dict[str, Any]] = None,
        seed: Optional[int] = None,
        hatch: bool = True,
    ) -> Dict[str, Any]:
        if preset not in PRESET_DEFAULTS:
            raise WorldError("unknown preset: %s" % preset)
        world_id = "w-" + uuid.uuid4().hex[:10]
        world_dir = os.path.join(self.worlds_root, world_id)
        os.makedirs(world_dir, exist_ok=True)
        resolved = _clamp_params(preset, params)
        seed_number = int(seed) if seed is not None else (uuid.uuid4().int % 2_000_000_000)
        meta = {
            "id": world_id,
            "name": name or "%s #%d" % (preset.split("_")[0].title(), seed_number % 10000),
            "preset": preset,
            "params": resolved,
            "seed_number": seed_number,
            "epoch": 0,
            "created": time.time(),
        }
        world = WorldRuntime(self, meta)
        with self._lock:
            self._worlds[world_id] = world
            if self.active is None:
                self.active = world_id
        self.write_meta(world)
        if hatch:
            try:
                world.ensure_core()
                info = world.core.info()
                meta["epoch"] = info.get("epoch", 0)
                world.persist()
            except Exception:
                self.delete(world_id)
                raise
        return meta

    def delete(self, world_id: str) -> None:
        with self._lock:
            world = self._worlds.pop(world_id, None)
            if self.active == world_id:
                self.active = next(iter(self._worlds), None)
        if world is None:
            raise WorldError("no such world: %s" % world_id)
        world.close()
        shutil.rmtree(world.dir, ignore_errors=True)
        with open(self._state_path(), "w", encoding="utf-8") as fh:
            json.dump({"active": self.active}, fh)

    def activate(self, world_id: str) -> Dict[str, Any]:
        with self._lock:
            if world_id not in self._worlds:
                raise WorldError("no such world: %s" % world_id)
            self.active = world_id
        with open(self._state_path(), "w", encoding="utf-8") as fh:
            json.dump({"active": self.active}, fh)
        return {"ok": True, "active": self.active}

    def active_world(self) -> Optional[WorldRuntime]:
        with self._lock:
            if self.active is None:
                return None
            return self._worlds.get(self.active)

    # -- seeds -------------------------------------------------------------
    def import_seed(self, data: bytes, world_id: Optional[str] = None) -> Dict[str, Any]:
        manifest = import_seed_archive(data, self.seeds_root)
        if world_id:
            self.get(world_id).inhabit(manifest)
        return manifest

    def seeds(self) -> List[Dict[str, Any]]:
        return load_seed_manifests(self.seeds_root)

    def close(self) -> None:
        with self._lock:
            worlds = list(self._worlds.values())
        for world in worlds:
            world.close()
