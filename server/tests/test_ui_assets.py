"""The workstation UI is served locally and depends on nothing external."""

from __future__ import annotations

import os
import re
import unittest

import support

WEB = os.path.join(support.ROOT, "web")


class AssetsTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        support.require_binary()
        cls.fx = support.ServerFixture()

    @classmethod
    def tearDownClass(cls):
        cls.fx.close()

    def test_index_served(self):
        code, body = self.fx.get("/")
        self.assertEqual(code, 200)
        html = body.decode() if isinstance(body, bytes) else str(body)
        self.assertIn("genesis", html.lower())
        for anchor in ("world-list", "map-canvas", "sight-canvas", "spectrum", "chat",
                       "seed-file", "evolve-btn", "new-world-btn"):
            self.assertIn(anchor, html, "missing UI anchor: %s" % anchor)

    def test_styles_and_scripts_served(self):
        for path, needle in (("/style.css", "--accent"), ("/app.js", "renderSight")):
            code, body = self.fx.get(path)
            self.assertEqual(code, 200, path)
            text = body.decode() if isinstance(body, bytes) else str(body)
            self.assertIn(needle, text)

    def test_no_external_resources(self):
        for name in ("index.html", "style.css", "app.js"):
            with open(os.path.join(WEB, name), encoding="utf-8") as fh:
                text = fh.read()
            for pattern in (r"https?://", r"cdn\.", r"unpkg", r"jsdelivr", r"googleapis"):
                hits = re.findall(pattern, text, re.I)
                self.assertEqual(hits, [], "%s references %s" % (name, pattern))

    def test_path_traversal_blocked(self):
        code, _ = self.fx.get("/../server/bridge.py")
        self.assertIn(code, (403, 404))
        code, _ = self.fx.get("/%2e%2e/server/bridge.py")
        self.assertIn(code, (403, 404))

    def test_ui_covers_every_requirement(self):
        with open(os.path.join(WEB, "index.html"), encoding="utf-8") as fh:
            html = fh.read()
        with open(os.path.join(WEB, "app.js"), encoding="utf-8") as fh:
            js = fh.read()
        # three physics law presets are offered at hatch time
        for preset in ("quantum_attraction", "pure_wave_emergent", "custom_seed"):
            self.assertIn(preset, html)
        # the four tunable primordial parameters exist as sliders
        for param in ("energy_density", "frequency_diversity", "attraction_coupling",
                      "thermal_gradient"):
            self.assertIn(param, js)
        # fast forward controls
        for epochs in ("500", "2000", "10000", "50000"):
            self.assertIn('data-epochs="%s"' % epochs, html)
        # the four sight channels are switchable
        for layer in ("luminance", "depth", "edges", "motion"):
            self.assertIn('data-layer="%s"' % layer, html)
        # the four planetary layers are switchable
        for layer in ("terrain", "temp", "water", "life"):
            self.assertIn('data-layer="%s"' % layer, html)
        # companion chat and import are wired
        self.assertIn("/companion/message", js)
        self.assertIn("/import-seed", js)


if __name__ == "__main__":
    unittest.main(verbosity=2)
