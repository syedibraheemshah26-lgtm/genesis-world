"""Energy conservation and emergence through the HTTP surface.

These are the acceptance tests for the two physics-law presets: the budget must
close in both, and the two laws must produce measurably different worlds.
"""

from __future__ import annotations

import unittest

import support


class ConservationTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        support.require_binary()
        cls.fx = support.ServerFixture()

    @classmethod
    def tearDownClass(cls):
        cls.fx.close()

    def _world(self, preset, params=None, seed=1234):
        code, body = self.fx.post(
            "/api/worlds", {"name": preset, "preset": preset, "params": params, "seed": seed}
        )
        self.assertEqual(code, 201)
        return body["world"]["id"]

    def test_quantum_conservation_and_emergence(self):
        wid = self._world("quantum_attraction")
        code, out = self.fx.post("/api/worlds/%s/evolve" % wid, {"epochs": 1500})
        self.assertEqual(code, 200)
        self.assertLess(abs(out["drift"]), 1e-9, "quantum budget drifted")
        _, state = self.fx.get("/api/worlds/%s/state" % wid)
        self.assertGreater(state["terrain"]["height_std"], 0.05, "no terrain formed")
        self.assertGreater(state["life"]["population"], 0, "no biosphere emerged")
        self.assertGreaterEqual(state["life"]["niches"], 1)
        self.assertGreater(state["energy"]["input"], 0.0)
        self.assertGreater(state["energy"]["output"], 0.0)

    def test_pure_wave_conservation_and_emergence(self):
        wid = self._world("pure_wave_emergent")
        code, out = self.fx.post("/api/worlds/%s/evolve" % wid, {"epochs": 1500})
        self.assertEqual(code, 200)
        self.assertLess(abs(out["drift"]), 1e-9, "pure wave budget drifted")
        _, state = self.fx.get("/api/worlds/%s/state" % wid)
        self.assertEqual(state["params"]["attraction_coupling"], 0.0)
        self.assertGreater(state["terrain"]["height_std"], 0.02,
                           "no structure formed without attraction")
        self.assertGreater(state["life"]["population"], 0, "no biosphere emerged")

    def test_attraction_changes_the_world(self):
        """Same seed, different law: the worlds must diverge."""
        q = self._world("quantum_attraction", seed=777)
        w = self._world("pure_wave_emergent", seed=777)
        self.fx.post("/api/worlds/%s/evolve" % q, {"epochs": 1200})
        self.fx.post("/api/worlds/%s/evolve" % w, {"epochs": 1200})
        _, sq = self.fx.get("/api/worlds/%s/state" % q)
        _, sw = self.fx.get("/api/worlds/%s/state" % w)
        self.assertNotEqual(sq["map"]["height"], sw["map"]["height"])
        self.assertGreater(
            abs(sq["terrain"]["height_std"] - sw["terrain"]["height_std"]), 1e-3,
            "attraction had no structural effect",
        )

    def test_custom_coupling_is_honoured(self):
        wid = self._world("custom_seed", params={"attraction_coupling": 0.0}, seed=9)
        _, state = self.fx.get("/api/worlds/%s/state" % wid)
        self.assertEqual(state["params"]["attraction_coupling"], 0.0)
        code, out = self.fx.post("/api/worlds/%s/evolve" % wid, {"epochs": 400})
        self.assertLess(abs(out["drift"]), 1e-9)

    def test_long_run_stays_closed(self):
        wid = self._world("quantum_attraction", seed=2024)
        for _ in range(4):
            code, out = self.fx.post("/api/worlds/%s/evolve" % wid, {"epochs": 750})
            self.assertEqual(code, 200)
            self.assertLess(abs(out["drift"]), 1e-9, "drift after %d epochs" % out["epoch"])
        _, state = self.fx.get("/api/worlds/%s/state" % wid)
        self.assertEqual(state["epoch"], 3000)
        self.assertLess(abs(state["energy"]["drift"]), 1e-9)


if __name__ == "__main__":
    unittest.main(verbosity=2)
