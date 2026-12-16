#!/usr/bin/env python3
"""A stand-in for seedmind-core used by the bridge tests.

It speaks the documented wire protocol, and it is deliberately paranoid: it
records every frame it receives so the tests can prove that nothing except
sensory data ever crosses the bridge.

    --seed <dir> --protocol 1
"""

from __future__ import annotations

import json
import os
import sys

ALLOWED = {
    "sight": {"w", "h", "luminance", "depth", "edges", "motion"},
    "hearing": {"bands", "cadence"},
    "touch": {"resistance", "roughness", "thermal_warmth", "effort_load"},
    "proprioception": {"x", "y", "heading", "body_energy", "carried", "water_depth",
                       "organisms_visible"},
}
TOP_LEVEL = {"type", "tick"} | set(ALLOWED)


def main(argv):
    seed_dir = ""
    log_path = os.environ.get("SEEDMIND_LOG", "")
    for i, arg in enumerate(argv):
        if arg == "--seed" and i + 1 < len(argv):
            seed_dir = argv[i + 1]
    log = open(log_path, "a", encoding="utf-8") if log_path else None

    def record(obj):
        if log:
            log.write(json.dumps(obj) + "\n")
            log.flush()

    record({"event": "start", "seed_dir": seed_dir, "argv": argv})
    print(json.dumps({"type": "ready", "protocol": 1}), flush=True)

    step = 0
    for line in sys.stdin:
        line = line.strip()
        if not line:
            continue
        try:
            msg = json.loads(line)
        except json.JSONDecodeError:
            record({"event": "bad_json", "raw": line[:200]})
            continue
        kind = msg.get("type")
        record({"event": "recv", "kind": kind, "keys": sorted(msg.keys())})
        if kind == "bye":
            break
        if kind == "hello":
            record({"event": "hello", "seed_id": msg.get("seed_id")})
            continue
        if kind == "message":
            record({"event": "message", "text": msg.get("text")})
            print(json.dumps({"type": "say", "text": "I hear you: %s" % msg.get("text", "")}),
                  flush=True)
            continue
        if kind != "sensory_frame":
            continue

        violations = [k for k in msg if k not in TOP_LEVEL]
        for channel, allowed in ALLOWED.items():
            if channel in msg:
                violations.extend(
                    "%s.%s" % (channel, k) for k in msg[channel] if k not in allowed
                )
        if violations:
            record({"event": "violation", "keys": violations})
        record(
            {
                "event": "frame",
                "tick": msg.get("tick"),
                "channels": sorted(k for k in msg if k in ALLOWED),
                "lum_len": len((msg.get("sight") or {}).get("luminance") or []),
                "bands_len": len((msg.get("hearing") or {}).get("bands") or []),
            }
        )
        step += 1
        # a simple embodied reflex, driven only by what it can sense
        body = msg.get("proprioception") or {}
        touch = msg.get("touch") or {}
        energy = float(body.get("body_energy") or 0.0)
        if energy < 0.5:
            choice, args = "rest", {}
        elif step % 5 == 0:
            choice, args = "inspect", {}
        elif float(touch.get("resistance") or 0.0) > 0.6:
            choice, args = "touch_or_lift", {}
        else:
            choice, args = "move", {"dx": 1, "dy": 0}
        print(json.dumps({"type": "action", "choice": choice, "args": args}), flush=True)
        if step % 7 == 0:
            print(json.dumps({"type": "mentalese", "tokens": ["<m%d>" % step]}), flush=True)
            print(json.dumps({"type": "say", "text": "frame %d: warmth %.2f"
                              % (step, float(touch.get("thermal_warmth") or 0.0))}),
                  flush=True)
    if log:
        record({"event": "stop", "frames": step})
        log.close()
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv))
