"""SeedMind import and the sensory-only bridge contract."""

from __future__ import annotations

import io
import json
import os
import sys
import tempfile
import unittest
import zipfile

import support
from seedmind import (
    ACTION_CHOICES,
    REQUIRED_MEMBERS,
    SeedImportError,
    build_frame,
    frame_violations,
    import_seed_archive,
)

FAKE = support.FAKE_CORE


class ImportTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="seeds-")

    def test_import_extracts_and_never_parses(self):
        data = support.make_seed_zip("Aster")
        manifest = import_seed_archive(data, self.tmp)
        self.assertEqual(manifest["name"], "Aster")
        self.assertEqual(sorted(f["name"] for f in manifest["files"]), sorted(REQUIRED_MEMBERS))
        # the only member whose contents were read is the identity metadata
        self.assertEqual(manifest["read_files"], ["seed_meta.json"])
        for member in REQUIRED_MEMBERS:
            self.assertTrue(os.path.isfile(os.path.join(manifest["dir"], member)))
        # the archive is streamed byte-for-byte
        with open(os.path.join(manifest["dir"], "brain.mmap"), "rb") as fh:
            self.assertEqual(fh.read(), bytes(range(256)) * 64)

    def test_import_rejects_incomplete_archive(self):
        buf = io.BytesIO()
        with zipfile.ZipFile(buf, "w") as zf:
            zf.writestr("brain.mmap", b"x")
        with self.assertRaises(SeedImportError) as ctx:
            import_seed_archive(buf.getvalue(), self.tmp)
        self.assertIn("missing", str(ctx.exception))

    def test_import_rejects_traversal(self):
        buf = io.BytesIO()
        with zipfile.ZipFile(buf, "w") as zf:
            for m in REQUIRED_MEMBERS:
                zf.writestr(m, b"x")
            zf.writestr("../escape.txt", b"nope")
        with self.assertRaises(SeedImportError):
            import_seed_archive(buf.getvalue(), self.tmp)

    def test_import_rejects_non_zip(self):
        with self.assertRaises(SeedImportError):
            import_seed_archive(b"this is not a zip", self.tmp)


class FrameTest(unittest.TestCase):
    def test_frame_carries_only_receptors(self):
        senses = {
            "sight": {"w": 16, "h": 12, "luminance": [0.1] * 192, "depth": [0.5] * 192,
                      "edges": [0.0] * 192, "motion": [0.0] * 192, "leak": "terrain table"},
            "hearing": {"bands": [0.1] * 16, "cadence": 0.4},
            "touch": {"resistance": 0.2, "roughness": 0.3, "thermal_warmth": 0.4,
                      "effort_load": 0.5},
            "proprioception": {"x": 3.0, "y": 4.0, "heading": 0.1, "body_energy": 3.0,
                               "carried": 0.0, "water_depth": 0.2, "organisms_visible": 4},
            "organisms": [["a", "b"]],
            "energy": {"total": 1.0},
        }
        frame = build_frame(senses, 7)
        self.assertEqual(frame["type"], "sensory_frame")
        self.assertEqual(frame["tick"], 7)
        self.assertEqual(frame_violations(frame), [])
        self.assertNotIn("leak", frame["sight"])
        self.assertNotIn("organisms", frame)
        self.assertNotIn("energy", frame)


class BridgeTest(unittest.TestCase):
    def setUp(self):
        support.require_binary()
        self.log = tempfile.mktemp(suffix=".log")
        os.environ["SEEDMIND_CORE"] = FAKE
        os.environ["SEEDMIND_LOG"] = self.log
        self.fx = support.ServerFixture()

    def tearDown(self):
        self.fx.close()
        os.environ.pop("SEEDMIND_CORE", None)
        os.environ.pop("SEEDMIND_LOG", None)

    def _world(self, preset="quantum_attraction", epochs=250, seed=31):
        code, body = self.fx.post("/api/worlds", {"name": "Bridge", "preset": preset, "seed": seed})
        self.assertEqual(code, 201)
        wid = body["world"]["id"]
        self.fx.post("/api/worlds/%s/evolve" % wid, {"epochs": epochs})
        return wid

    def test_import_and_stream_actions(self):
        wid = self._world()
        code, out = self.fx.post(
            "/api/worlds/%s/import-seed" % wid,
            raw=support.make_seed_zip("Aster"),
            headers={"Content-Type": "application/zip"},
        )
        self.assertEqual(code, 200)
        self.assertTrue(out["ok"])
        self.assertEqual(out["seed"]["read_files"], ["seed_meta.json"])
        self.assertEqual(out["inhabitant"]["mode"], "seedmind-core")

        seen = []
        for _ in range(6):
            code, body = self.fx.get("/api/worlds/%s/senses?tick=2" % wid)
            self.assertEqual(code, 200)
            self.assertIsNotNone(body["action"])
            self.assertTrue(body["action"]["ok"])
            seen.append(body["action"]["choice"])
        self.assertTrue(all(c in ACTION_CHOICES for c in seen), seen)
        self.assertGreaterEqual(len(set(seen)), 1)

        # the inhabitant only ever saw receptors
        with open(self.log, encoding="utf-8") as fh:
            events = [json.loads(line) for line in fh if line.strip()]
        violations = [e for e in events if e.get("event") == "violation"]
        self.assertEqual(violations, [], "sensory whitelist breached")
        frames = [e for e in events if e.get("event") == "frame"]
        self.assertGreaterEqual(len(frames), 5)
        for f in frames:
            self.assertEqual(f["channels"], ["hearing", "proprioception", "sight", "touch"])
            self.assertEqual(f["lum_len"], 192)
            self.assertEqual(f["bands_len"], 16)
        # nothing in the log may mention world internals
        with open(self.log, encoding="utf-8") as fh:
            raw = fh.read()
        for forbidden in ("latent", "organisms\"", "terrain", "wave_energy", "epoch\":"):
            self.assertNotIn(forbidden, raw)

    def test_chat_roundtrip(self):
        wid = self._world()
        self.fx.post("/api/worlds/%s/import-seed" % wid, raw=support.make_seed_zip("Aster"),
                     headers={"Content-Type": "application/zip"})
        code, out = self.fx.post("/api/worlds/%s/companion/message" % wid, {"text": "hello"})
        self.assertEqual(code, 200)
        self.assertIn("hello", out["reply"])
        roles = [line["who"] for line in out["inhabitant"]["chat"]]
        self.assertIn("human", roles)
        self.assertIn("seed", roles)

    def test_eject_and_move_between_worlds(self):
        wid_a = self._world(seed=41)
        wid_b = self._world(preset="pure_wave_emergent", epochs=200)
        z = support.make_seed_zip("Rover")
        self.fx.post("/api/worlds/%s/import-seed" % wid_a, raw=z,
                     headers={"Content-Type": "application/zip"})
        self.fx.get("/api/worlds/%s/senses?tick=1" % wid_a)

        # the same archive can inhabit a second world
        code, out = self.fx.post("/api/worlds/%s/import-seed" % wid_b, raw=z,
                                 headers={"Content-Type": "application/zip"})
        self.assertEqual(code, 200)
        self.assertEqual(out["inhabitant"]["seed_name"], "Rover")

        code, out = self.fx.post("/api/worlds/%s/eject" % wid_b)
        self.assertEqual(code, 200)
        code, body = self.fx.post("/api/worlds/%s/companion/message" % wid_b, {"text": "hi"})
        self.assertEqual(code, 409)
        self.assertIn("no seed", body["error"])

    def test_actions_have_physical_consequences(self):
        wid = self._world(epochs=400)
        self.fx.post("/api/worlds/%s/import-seed" % wid, raw=support.make_seed_zip("Aster"),
                     headers={"Content-Type": "application/zip"})
        _, before = self.fx.get("/api/worlds/%s/state" % wid)
        for _ in range(8):
            self.fx.get("/api/worlds/%s/senses?tick=2" % wid)
        _, after = self.fx.get("/api/worlds/%s/state" % wid)
        self.assertNotEqual(
            (before["avatar"]["x"], before["avatar"]["y"]),
            (after["avatar"]["x"], after["avatar"]["y"]),
            "the inhabitant never moved its body",
        )
        self.assertGreater(after["epoch"], before["epoch"])
        self.assertLess(abs(after["energy"]["drift"]), 1e-9)


class ProxyModeTest(unittest.TestCase):
    """Without seedmind-core the proxy still drives a real, sensory-only loop."""

    def setUp(self):
        support.require_binary()
        os.environ.pop("SEEDMIND_CORE", None)
        self.fx = support.ServerFixture()

    def tearDown(self):
        self.fx.close()

    def test_proxy_embodiment(self):
        _, body = self.fx.post("/api/worlds", {"name": "Proxy", "seed": 12})
        wid = body["world"]["id"]
        self.fx.post("/api/worlds/%s/evolve" % wid, {"epochs": 200})
        code, out = self.fx.post("/api/worlds/%s/import-seed" % wid,
                                 raw=support.make_seed_zip("Proxy Seed"),
                                 headers={"Content-Type": "application/zip"})
        self.assertEqual(code, 200)
        self.assertEqual(out["inhabitant"]["mode"], "proxy")
        choices = set()
        for _ in range(14):
            _, s = self.fx.get("/api/worlds/%s/senses?tick=2" % wid)
            if s["action"]:
                choices.add(s["action"]["choice"])
        self.assertTrue(choices)
        self.assertTrue(choices <= set(ACTION_CHOICES) | {"turn"}, choices)
        _, msg = self.fx.post("/api/worlds/%s/companion/message" % wid, {"text": "status"})
        self.assertTrue(msg["reply"])


if __name__ == "__main__":
    unittest.main(verbosity=2)
