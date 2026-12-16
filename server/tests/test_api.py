"""HTTP surface: world seeds, presets, evolution and lifecycle."""

from __future__ import annotations

import json
import unittest

import support


class ApiTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        support.require_binary()
        cls.fx = support.ServerFixture(bootstrap=True)

    @classmethod
    def tearDownClass(cls):
        cls.fx.close()

    def test_health(self):
        code, body = self.fx.get("/api/health")
        self.assertEqual(code, 200)
        self.assertTrue(body["ok"])
        self.assertTrue(body["engine"]["exists"])
        self.assertEqual(body["engine"]["rss_budget_mb"], 100)
        self.assertIn("quantum_attraction", body["presets"])
        self.assertIn("pure_wave_emergent", body["presets"])
        self.assertIn("custom_seed", body["presets"])
        self.assertEqual(
            sorted(body["action_choices"]),
            sorted(["move", "inspect", "touch_or_lift", "combine_or_use", "vocalize", "rest"]),
        )

    def test_bootstrap_worlds(self):
        code, body = self.fx.get("/api/worlds")
        self.assertEqual(code, 200)
        self.assertGreaterEqual(len(body["worlds"]), 2)
        presets = {w["preset"] for w in body["worlds"]}
        self.assertIn("quantum_attraction", presets)
        self.assertIn("pure_wave_emergent", presets)
        self.assertEqual(sum(1 for w in body["worlds"] if w["active"]), 1)

    def test_create_evolve_delete(self):
        code, body = self.fx.post(
            "/api/worlds",
            {"name": "Unit World", "preset": "custom_seed",
             "params": {"energy_density": 1.3, "attraction_coupling": 0.42}, "seed": 99},
        )
        self.assertEqual(code, 201)
        world = body["world"]
        self.assertEqual(world["name"], "Unit World")
        self.assertAlmostEqual(world["params"]["energy_density"], 1.3)
        self.assertAlmostEqual(world["params"]["attraction_coupling"], 0.42)
        wid = world["id"]

        code, out = self.fx.post("/api/worlds/%s/evolve" % wid, {"epochs": 120})
        self.assertEqual(code, 200)
        self.assertEqual(out["epoch"], 120)
        self.assertLess(abs(out["drift"]), 1e-9)
        self.assertGreaterEqual(out["population"], 0)

        code, state = self.fx.get("/api/worlds/%s/state" % wid)
        self.assertEqual(code, 200)
        self.assertEqual(state["epoch"], 120)
        self.assertEqual(state["map"]["w"] * state["map"]["h"], len(state["map"]["height"]))
        self.assertIn("energy", state)
        self.assertIn("life", state)

        code, _ = self.fx.delete("/api/worlds/%s" % wid)
        self.assertEqual(code, 200)
        code, _ = self.fx.get("/api/worlds/%s/state" % wid)
        self.assertEqual(code, 400)

    def test_pure_wave_pins_attraction_to_zero(self):
        code, body = self.fx.post(
            "/api/worlds",
            {"preset": "pure_wave_emergent", "params": {"attraction_coupling": 0.9}},
        )
        self.assertEqual(code, 201)
        self.assertEqual(body["world"]["params"]["attraction_coupling"], 0.0)
        self.fx.delete("/api/worlds/%s" % body["world"]["id"])

    def test_parameter_bounds(self):
        code, body = self.fx.post(
            "/api/worlds",
            {"preset": "custom_seed",
             "params": {"attraction_coupling": 5.0, "energy_density": -3.0,
                        "frequency_diversity": 2.0, "thermal_gradient": -1.0}},
        )
        self.assertEqual(code, 201)
        p = body["world"]["params"]
        self.assertEqual(p["attraction_coupling"], 1.0)
        self.assertEqual(p["energy_density"], 0.05)
        self.assertEqual(p["frequency_diversity"], 1.0)
        self.assertEqual(p["thermal_gradient"], 0.0)
        self.fx.delete("/api/worlds/%s" % body["world"]["id"])

    def test_bad_preset_and_bad_route(self):
        code, body = self.fx.post("/api/worlds", {"preset": "impossible"})
        self.assertEqual(code, 400)
        self.assertIn("unknown preset", body["error"])
        code, body = self.fx.get("/api/worlds/nope/state")
        self.assertEqual(code, 400)
        code, body = self.fx.get("/api/does-not-exist")
        self.assertEqual(code, 404)

    def test_activate_switch(self):
        code, body = self.fx.post("/api/worlds", {"name": "Switch Me", "seed": 5})
        wid = body["world"]["id"]
        code, out = self.fx.post("/api/worlds/%s/activate" % wid)
        self.assertEqual(code, 200)
        self.assertEqual(out["active"], wid)
        code, listing = self.fx.get("/api/worlds")
        self.assertEqual(listing["active"], wid)
        self.fx.delete("/api/worlds/%s" % wid)

    def test_senses_shape(self):
        _, listing = self.fx.get("/api/worlds")
        wid = listing["active"]
        self.fx.post("/api/worlds/%s/evolve" % wid, {"epochs": 40})
        code, body = self.fx.get("/api/worlds/%s/senses?tick=1" % wid)
        self.assertEqual(code, 200)
        senses = body["senses"]
        self.assertEqual(len(senses["sight"]["luminance"]), 16 * 12)
        self.assertEqual(len(senses["sight"]["depth"]), 16 * 12)
        self.assertEqual(len(senses["sight"]["edges"]), 16 * 12)
        self.assertEqual(len(senses["sight"]["motion"]), 16 * 12)
        self.assertEqual(len(senses["hearing"]["bands"]), 16)
        for key in ("resistance", "roughness", "thermal_warmth", "effort_load"):
            self.assertIn(key, senses["touch"])
        for key in ("x", "y", "heading", "body_energy", "carried", "water_depth"):
            self.assertIn(key, senses["proprioception"])
        for v in senses["sight"]["luminance"]:
            self.assertGreaterEqual(v, 0.0)
            self.assertLessEqual(v, 1.0)

    def test_act_validation(self):
        _, listing = self.fx.get("/api/worlds")
        wid = listing["active"]
        code, body = self.fx.post("/api/worlds/%s/act" % wid, {"choice": "teleport"})
        self.assertEqual(code, 400)
        code, body = self.fx.post("/api/worlds/%s/act" % wid, {"choice": "inspect"})
        self.assertEqual(code, 200)
        self.assertTrue(body["ok"])


if __name__ == "__main__":
    unittest.main(verbosity=2)
