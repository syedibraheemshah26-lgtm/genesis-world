# AGENTS.md

genesis-world: a multi-seed self-forming world engine (portable C11 core +
Python stdlib server + dependency-free web UI).

## Build and test

```sh
make            # bin/genesis-core
make test       # 4 C suites + 4 Python suites (133 checks, 29 tests)
make run        # http://127.0.0.1:8440
```

Strict flags are mandatory: `-std=c11 -Wall -Wextra -Wpedantic -ffp-contract=off`.
Never add `-ffast-math`; it breaks the energy audit and determinism tests.

## Invariants

* **Conservation.** Every transfer goes through `move_energy()` in
  `core/genesis_physics.c`; it clamps to the donor's stock and credits the
  receiver with exactly what left. `total == e0 + e_in - e_out` must hold to
  ~1e-14 over 50 000 epochs in *both* presets. `e_in`/`e_out` use Kahan
  compensation — do not replace with plain `+=`.
* **Determinism.** Same `--seed` ⇒ bit-identical world. No global RNG, no
  file-scope mutable scratch that survives across epochs, no pointer-order
  iteration. Per-world RNG lives in `World.rng`.
* **No peeking at SeedMind.** `server/seedmind.py` reads only `seed_meta.json`
  from an imported archive. Everything else is streamed to disk byte-for-byte
  and handed to `seedmind-core` untouched. The only channel into the inhabitant
  is `build_frame()` (sight / hearing / touch / proprioception).
* **No external assets.** `web/` must not reference any URL, CDN, font or
  framework. `test_ui_assets.py` enforces this.

## Layout notes

* `core/genesis_life.c` — occupancy grid `World.occ` is rebuilt at the top of
  every `life_step()`; it drives the crowding cost of metabolism and the
  reproduction gate. Keep it in sync on spawn/move/death or the biosphere
  silently stops reproducing and ages out.
* `core/genesis_sense.c` — the 16×12 receptor grid is ray-marched from the
  avatar eye; sky luminance is per-pixel so water reflection reads correctly.
* `server/world_store.py` — one `genesis-core --serve` subprocess per world,
  plus an optional `seedmind-core` per inhabitant. `ensure_core()` and
  `ensure_bridge()` re-attach after a restart.
* `runtime/` is generated state and git-ignored.
