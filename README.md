# genesis-world

A multi-seed, self-forming world engine with a SeedMind sensory receptor bridge.
Portable C11 simulation core, Python standard library server, zero-dependency
workstation UI. No ML frameworks, no game engine, no external runtime
dependencies. Baseline resident set size: **~2.8 MB**.

Nothing in a world is authored. A seed is a compact primordial energy field, and
everything that follows — terrain, oceans, climate, weather, acoustics, and the
organisms that live there — condenses out of conservation laws and local
interference.

```
make            # build bin/genesis-core
make test       # C11 suites + Python suites
make run        # observatory on http://127.0.0.1:8440
```

---

## 1. What is in here

| path | role |
| --- | --- |
| `core/genesis.h` | the whole data model: cells, organisms, avatar, senses, presets |
| `core/genesis_math.c` | deterministic RNG (SplitMix64 + xoshiro), noise, helpers |
| `core/genesis_physics.c` | wave field, conservation, thermal, atmosphere, crust, hydrology, acoustics |
| `core/genesis_life.c` | abiogenesis, genome, metabolism, reproduction, death, niches |
| `core/genesis_sense.c` | first-person sight, hearing, touch/temperature/proprioception |
| `core/genesis_act.c` | ANCHOR_AGENCY actions with real physical consequences |
| `core/genesis_io.c` | JSON writer, world serialisation, metrics |
| `core/genesis_main.c` | CLI + stdio line protocol |
| `server/bridge.py` | localhost HTTP API and static UI server |
| `server/world_store.py` | multi-world seed manager (hatch / switch / evolve / delete) |
| `server/seedmind.py` | SeedMind archive import and the sensory receptor bridge |
| `server/genesis_core.py` | long-lived subprocess driver for the C core |
| `web/` | observatory UI (vanilla JS, no CDN, no fonts, no frameworks) |
| `tests/` | C11 test suites |
| `server/tests/` | Python test suites |

---

## 2. Multi-world seed manager

Every world seed is an independent simulation with its own field, climate,
biosphere and inhabitant, stored under `runtime/worlds/<world_id>/`.

```
POST   /api/worlds                    hatch a seed
GET    /api/worlds                    list seeds (epoch, preset, inhabitant)
DELETE /api/worlds/<id>               destroy a seed
POST   /api/worlds/<id>/activate      make it the active world
POST   /api/worlds/<id>/evolve        {"epochs": N} fast-forward
GET    /api/worlds/<id>/state         full planetary state
GET    /api/worlds/<id>/senses        one sensory frame (+ inhabitant tick)
POST   /api/worlds/<id>/act           drive the body directly
POST   /api/worlds/<id>/import-seed   SeedMind .zip (raw body, application/zip)
POST   /api/worlds/<id>/eject         remove the inhabitant
POST   /api/worlds/<id>/companion/message   {"text": "..."}
GET    /api/seeds                     imported SeedMind archives
```

### Physics law presets

| preset | `attraction_coupling` | what it produces |
| --- | --- | --- |
| `quantum_attraction` | 0.75 (tunable) | long-range phase attraction plus gravitational clustering of matter: dense planetary cores, distinct land/ocean basins, cohesive ecological niches |
| `pure_wave_emergent` | pinned to **0.0** | no long-range force at all; terrain, currents and organisms emerge only from local interference, thermal gradients, resonance locking and conservation |
| `custom_seed` | 0.0 – 1.0 | every primordial parameter under your control |

`custom_seed` exposes the four primordial knobs:

| parameter | range | meaning |
| --- | --- | --- |
| `energy_density` | 0.05 – 3.0 | how much primordial energy each cell starts with |
| `frequency_diversity` | 0.0 – 1.0 | spread of the initial wave frequencies (chaos vs coherence) |
| `attraction_coupling` | 0.0 – 1.0 | long-range phase attraction; 0.0 = pure local resonance |
| `thermal_gradient` | 0.0 – 1.0 | equator-to-pole forcing |

---

## 3. Bottom-up energy to biosphere

A hatch writes a complex wave field `A·e^(iθ)` per cell with frequency drawn from
the seed, plus a thermal field carrying the stellar gradient. Then every epoch:

1. **wave** — `∂²φ/∂t² = c²∇²φ` integrated as an explicit hopping term (energy
   conserving by construction), decoherence, lithification of standing wave
   energy into crust, and stellar pumping. With attraction on, energy migrates up
   the smoothed potential gradient and phases align — that positive feedback is
   what condenses cores instead of diffusing them away.
2. **thermal** — diffusion, stellar forcing with a day/night term, and radiative
   loss to space.
3. **atmosphere** — pressure, wind from the pressure gradient plus Coriolis
   rotation, vapour advection, orographic lift, condensation, precipitation.
4. **crust** — uplift, gravitational clustering of mobile material above a
   lithosphere floor, sediment transport, hydrothermal weathering. Material
   properties (mass, hardness, moisture, warmth, conductivity) are derived from
   the local state, not assigned.
5. **hydrology** — water flows down the hydraulic head `height + water`, capped
   per step so nothing teleports; evaporation returns it to vapour.
6. **acoustics** — wind over terrain, water flow, and organism calls, decaying
   into 16 harmonic bands.
7. **life** — abiogenesis, metabolism, perception, movement, reproduction,
   mutation, death, decomposition.

### Energy accounting

```
total = wave + thermal + latent + vapour + water + sound + biomass + avatar
invariant:  total == e0 + e_in - e_out
```

`e_in` is stellar input, `e_out` is radiative loss to space. Both are accumulated
with Kahan compensation so the bookkeeping itself does not drift. The reported
`drift` is `(total - e0 - e_in + e_out) / e0` and sits at `1e-14` or below over
tens of thousands of epochs — verified in both presets by `tests/test_physics.c`
and `server/tests/test_conservation_api.py`.

Every transfer goes through `move_energy()`, which clamps to the donor's stock and
credits the receiver with exactly what left. Nothing is created or destroyed by
an interaction.

---

## 4. Emergent life

There is no scripted behaviour and no model. An organism is a genome of six
homeostatic drives plus a body:

| gene | drive |
| --- | --- |
| 0 | energy harvesting efficiency |
| 1 | thermal preference |
| 2 | structural repair rate |
| 3 | sensory range |
| 4 | motility |
| 5 | harmonic vocalisation |

Abiogenesis fires where free wave energy, warmth and moisture coincide and the
local interference pattern is strong enough to lock a protocell. Organisms
perceive their cell and neighbours, harvest, move toward richer ground, repair
damage, call, reproduce when their reserve passes a threshold (with mutation),
and die — returning every unit of energy to the crust and the acoustic field.
Dead biomass feeds the next generation, so the ecology closes.

Niches are counted by discretised (temperature × water) bins actually occupied by
living organisms, so `niches` rises only when the biosphere genuinely
differentiates.

---

## 5. First-person sensory receptor bridge

`POST /api/worlds/<id>/import-seed` accepts a SeedMind export:

```
brain.mmap  cortex.mmap  mentalese.lex  bond_state.json  seed_meta.json
```

Members are streamed to disk byte-for-byte. **Only `seed_meta.json` is read**, for
a display name; the import manifest records `read_files: ["seed_meta.json"]` as
proof. `brain.mmap` is never opened, parsed, or summarised.

The inhabitant is then spawned as `seedmind-core --seed <dir> --protocol 1` and
lives inside the world. Everything it receives is a receptor frame:

```json
{"type":"sensory_frame","tick":41,
 "sight":{"w":16,"h":12,"luminance":[...192],"depth":[...],"edges":[...],"motion":[...]},
 "hearing":{"bands":[...16],"cadence":0.62},
 "touch":{"resistance":0.41,"roughness":0.18,"thermal_warmth":0.73,"effort_load":0.22},
 "proprioception":{"x":31.0,"y":18.0,"heading":1.57,"body_energy":3.4,
                   "carried":0.0,"water_depth":0.12,"organisms_visible":6}}
```

* **Sight** is ray-marched from the avatar's eye along its heading: terrain
  height, water surface, surface normals, sun azimuth/elevation, material albedo,
  distance fog, grazing water reflection, and organism bodies. 16×12 luminance,
  depth, edge and motion grids.
* **Hearing** is 16 harmonic bands plus a cadence measure, synthesised from wind,
  water flow, terrain acoustics and organism calls near the body.
* **Touch / temperature / proprioception** are computed from the cell under the
  body: resistance and roughness from hardness and mineral, warmth from the
  thermal field and weather, effort from the load being carried, plus position,
  heading, energy and water depth.

Its replies are ANCHOR_AGENCY choices, routed straight back into the physics:

```
{"type":"action","choice":"touch_or_lift","args":{}}
```

| choice | physical consequence |
| --- | --- |
| `move` | steps one cell, pays effort, terrain resists, water slows |
| `inspect` | samples material properties of the cell underfoot |
| `touch_or_lift` | moves mass from the crust into the body (conservative) |
| `combine_or_use` | spends carried material to shape the ground |
| `vocalize` | converts body energy into sound in the local acoustic field |
| `rest` | draws warmth from the environment to recover |

Without a `seedmind-core` binary the bridge runs a deterministic proxy policy that
is itself driven **only** by the receptor frame, so the loop is demonstrable and
testable with no SeedMind runtime installed. Set `SEEDMIND_CORE=/path/to/core` to
use the real one.

### Wire protocol

Bridge → core, one JSON object per line on stdin:

```json
{"type":"hello","protocol":1,"seed_id":"seed-…"}
{"type":"sensory_frame","tick":N,"sight":{…},"hearing":{…},"touch":{…},"proprioception":{…}}
{"type":"message","text":"…"}
{"type":"bye"}
```

Core → bridge, one JSON object per line on stdout:

```json
{"type":"ready","protocol":1}
{"type":"action","choice":"move","args":{"dx":1,"dy":0}}
{"type":"say","text":"…"}
{"type":"mentalese","tokens":["<…>"]}
```

`mentalese` tokens are recorded in the log and never interpreted.

---

## 6. Observatory UI

`http://127.0.0.1:8440`

* **Left sidebar** — world switcher with live epoch and inhabitant badge, `+ New
  World Seed` (three law presets, four sliders), `Import SeedMind .zip` (click or
  drop), fast-forward (`+500`, `+2k`, `+10k`, `+50k`, or an exact count), and the
  companion panel with eject.
* **Planetary telemetry** — terrain / thermal / water / life layers, live energy
  conservation, terrain relief, sea level, land fraction, temperature range,
  vapour, population, niches, biomass, call count.
* **First-person receptors** — the live 16×12 luminance grid with depth, edge and
  motion views, the 16-band acoustic spectrum with cadence, and six tactile /
  thermal / proprioceptive meters.
* **Companion overlay** — the inhabitant's chat and its action log with the
  physical result of each choice.

The UI polls `/senses?tick=2`, so simply watching the world advances it and lets
the inhabitant act.

---

## 7. CLI

```sh
./bin/genesis-core --seed 7 --preset quantum_attraction --evolve 5000 --json
./bin/genesis-core --evolve 50000                 # fast primordial evolution
./bin/genesis-core --preset pure_wave_emergent --attract 0 --evolve 20000 --rss
./bin/genesis-core --senses --json                # one receptor frame
./bin/genesis-core --act touch_or_lift --json
./bin/genesis-core --serve                        # stdio line protocol
```

---

## 8. Tests

```
make test
```

* `tests/test_physics.c` — conservation over 3000 epochs in both presets,
  condensation (quantum clustering vs pure-wave), hydrology, save/load fidelity,
  determinism.
* `tests/test_life.c` — spontaneous abiogenesis, niche differentiation, viable
  survivors, genome diversity, a negative control (no free energy ⇒ no life).
* `tests/test_senses.c` — receptor ranges, occlusion/sky, motion, every action's
  physical consequence, conservation through actions.
* `tests/test_resources.c` — RSS under 100 MB, bounded JSON writer.
* `server/tests/test_api.py` — world CRUD, presets, bounds, senses shape.
* `server/tests/test_conservation_api.py` — both laws close their budget through
  HTTP and produce different worlds from the same seed.
* `server/tests/test_seed_bridge.py` — import validation, no-peeking audit,
  sensory whitelist enforced against a real subprocess, actions with physical
  consequences, moving a Seed between worlds.
* `server/tests/test_ui_assets.py` — assets served locally, zero external
  references, traversal blocked, every required control present.

---

## 9. Determinism

Fixed `--seed` ⇒ bit-identical worlds. The RNG is SplitMix64 seeding xoshiro256**,
built with `-ffp-contract=off` and no fast-math, so no FMA contraction or
reassociation can perturb a trajectory. Save/load reproduces the exact state and
continues on the same trajectory (`test_persistence`).

## 10. Budget

| metric | value |
| --- | --- |
| binary | ~100 KB |
| RSS after 50 000 epochs | ~2.8 MB |
| epoch cost (32×24 grid) | ~0.6 ms |
| 50 000 epochs | ~30 s |
