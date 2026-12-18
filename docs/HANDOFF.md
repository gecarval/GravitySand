# Handoff: where the falling-sand engine stands

Branch `feat/falling-sand-engine`. M0, M1 and M2 from `docs/ROADMAP.md` are
done; the roadmap has the full decisions and edge cases per milestone. Next is
**M3: temperature and reactions**.

## Run and test

- `make run`: build and start. `make test`: headless simulation tests
  (`tests/sim_test.cpp`), `make test SAN=1` with ASan/UBSan (slow, ~3 min).
- Config lives in `config/` (git-ignored): `settings.json` (autosaved on quit
  unless it was broken at load) and `materials.json` (written from the
  built-in defaults in `MaterialRegistry.cpp` when missing). Delete either to
  get the defaults back.

## Code map (`classes/game/`)

- `App`: scenes (main menu / simulation), pause menu, shortcuts, wiring.
- `Settings`: registry of every setting (field + range + label). The settings
  panel, JSON and resets are generated from it; listeners get the changed
  `Entry` (its `section` decides whether to wake the world).
- `SettingsPanel`: tabs per settings section + the Materials editor tab.
- `World`: chunked grid (Fixed = pre-created chunks + edge rules, Infinite =
  chunks on demand, freed after 600 empty ticks). Owns the particle pool
  (swap-remove), movement (`travel`, `tryMove`, `displace` for density
  swaps), particle and chunk sleep, gas ground height, chunk textures and
  render modes.
- `Particle` (40-byte POD): int32 cell, sub-cell offset, velocity,
  temperature, life, material, state (parity bit + liquid flow bit), shade,
  still (sleep counter).
- `Substance` → `Solid` / `Liquid` / `Gas`: per-material rules. Named
  `Substance` because raylib already has a global `struct Material`.
- `MaterialRegistry`: load / save / revert-by-name of `materials.json`.
- `Brush`, `MaterialPalette`, `Hud` (overlay + status bar + legend),
  `CameraController`, `SimClock` (fixed timestep), `Random` (xoshiro256**),
  `Notifications`, `Heatmap`, `GLFunctions` (compute loader from
  ParticleLifeCpp, only used for detection so far).

## Things that bit us (don't undo them)

- Liquid levelling: surface particles move only toward a drop they can see up
  to `fluidity × 64` cells along their row, and surface particles with an
  open side are kept awake (`World::keepAwake`). Without that, pools froze on
  terraces because a far-away drop doesn't wake anyone.
- A failed density swap resets `still`, or sand falls asleep on a water
  surface before it sinks.
- Gas band target uses the particle's `shade` as a fixed offset inside the
  band, so clouds form a layer instead of a one-cell sheet. Fire flickers by
  rewriting its shade every tick, which is fine only because Fire has
  `"band": false`.
- Settings changes in `time` / `gravity` / `atmosphere` call
  `World::wakeAll()`; render changes must not (they would wake every sleeping
  particle and break the "Sleeping" view).
- `Settings` is non-copyable (entries point into its fields); tests copy the
  sub-structs (`t.world = s.world`).

## Not done / known gaps

- N-body gravity was removed in M1 with the old Particle/QuadTree; it comes
  back in M4 (flat Barnes–Hut with θ, potential φ for gas bands).
- Single-threaded update; the checkerboard multithreading is parked for M5.
- Temperature is stored per particle but nothing changes it yet (M3).
- Load world is a placeholder (M6).
- Nothing was tested with a real mouse in the last sessions: the brush,
  palette, Materials tab, render modes and middle-click pick were checked
  through code review and rendered screenshots only. Worth a manual pass.

## M3 starting points

- Heat diffusion: add a pass after the scan over awake chunks; needs
  per-material conductivity/heat capacity in `Substance::Properties` and
  `materials.json` (add to `knownKeys`, the reader, `save()` and the
  Materials tab).
- Reactions: `config/reactions.json` with threshold rules (with hysteresis)
  and contact rules, as described in the roadmap. A conversion only changes
  `particle.material` (+ life/temperature), keeping the index and cell.
- Ambient temperature lapse with height can reuse `StepContext.ground/up`.
