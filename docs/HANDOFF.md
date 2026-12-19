# Handoff: where the falling-sand engine stands

Branch `feat/falling-sand-engine`. M0 to M6 from `docs/ROADMAP.md` are done
(M5 without its "later" items); the roadmap has the full decisions and edge
cases per milestone. What's left is the M5 "later" list: a multithreaded
scan (the biggest cost at 1M particles), the GPU tree build and the GPU CA.

## Run and test

- `make run`: build and start. `make test`: headless simulation tests
  (`tests/sim_test.cpp`), `make test SAN=1` with ASan/UBSan (slow, ~5 min);
  `make gputest` and `make bench` use a headless EGL context
  (`tests/HeadlessGL.hpp`), no window. `make PROFILE=1` for Tracy (do a
  `make fclean` when switching, make doesn't track flags).
- Config lives in `config/` (git-ignored): `settings.json` (autosaved on quit
  unless it was broken at load) and `materials.json` (written from the
  built-in defaults in `MaterialRegistry.cpp` when missing) and
  `reactions.json` (same, from `ReactionTable.cpp`). Delete any of them to
  get the defaults back. An old `materials.json` from before M3 has no
  `conductivity` / `heatCapacity` / `heatSource`, so Fire won't be a heat
  source: delete it.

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
- `ReactionTable`: `reactions.json` rules resolved to material indices, with
  a per-material rule list. The world holds a pointer (nullptr = no
  reactions, which the older tests use).
- `WorldThermal.cpp`: the `World` methods for heat diffusion (`diffuseHeat`,
  `heatChunks`), reactions (`react`, `tryReaction`, `convert`), `addHeat`
  (heat brush) and `countWater`. A tick is gravity → scan → heat →
  reactions → despawn → settle.
- `WorldIO.cpp`: world files (`save`, `readFile`, `restore`), stroke undo
  (`beginStroke` / `endStroke` / `undo`, snapshots per chunk) and particle
  tracking for the inspector.
- `Keymap`: action → key binding, stored in `settings.json` under `"keys"`.
- `GravityField`: flat Barnes–Hut quadtree over point masses (`build`, `at`,
  `direct` for tests).
- `WorldGravity.cpp`: the `World` side of gravity. Block masses and fields
  live in `Chunk` (`blockMass`, `fieldX/Y/Phi`); `localGravity()` /
  `gravityAtPoint()` give what a particle feels (pull, up, 8-direction
  down, height); `applyGravity()` fills the per-particle `StepContext`
  during the scan. Attractors and the gravity overlays are here too.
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

- Single-threaded update; the checkerboard multithreading is parked for M5.
- Load world is a placeholder (M6).
- Nothing was tested with a real mouse in the last sessions: the brush,
  palette, Materials tab, render modes and middle-click pick were checked
  through code review and rendered screenshots only. Worth a manual pass.

- M3 UI (heat / cool brush, Heat and Reactions tabs, reaction flashes,
  overlay lines) builds but was never run in a window either.

## M3 things that bit us (don't undo them)

- The reaction pass walks the pool from the end: an emit removes the cloud,
  and `remove()` swap-moves the last particle into the hole, which was then
  already visited. `removeDuringReactions` carries its "reacted" mark along.
- A contact partner in a chunk that the heat pass skips must not get a
  delta (it would never be applied, and energy would leak), hence the
  `heatMark` check. Wrap edges make every chunk count, because wrapped
  neighbours aren't adjacent chunks.
- A NaN temperature is reset before the exchange, or it spreads to its
  neighbours within the same substep.
- The ground height is computed whenever heat with a lapse rate or reactions
  are on, not only for gas bands (`minHeight` and the ambient need it).

- M4 UI (right-click attractor menu, gravity overlays, Gravity tab
  sliders) builds but was never run in a window.

## M4 things that bit us (don't undo them)

- Uniform-only gravity keeps the old global path (`_fieldMode` false); the
  M1–M3 tests depend on its exact behaviour and it is the cheapest.
- `displace()` reads `_downX/_downY/_hasDown`; in field mode
  `applyGravity()` sets them for the particle being stepped.
- Height above the surface divides Δφ by √(g · g_surface), not by g: by g
  alone an atmosphere around a planet comes out squeezed by r/R.
- Substances must read `context.height`, never recompute it from position
  and `ground` (that is only right under uniform gravity).
- The Barnes–Hut accuracy test puts one mass per block, as the world does;
  random points closer than a block get merged by design.

- M5 in the game window (Compute dropdown, GPU on raylib's GL 3.3 context
  through the ARB extensions) is untested: only the headless 4.3 context
  ran the shader.

## M6 things that bit us (don't undo them)

- Never iterate `_chunks` directly where the order changes a result; use
  `sortedChunks()`. The hash map's order depends on insertion history, and
  a loaded world (chunks created in another order) drifted from the saved
  one until this was fixed.
- `restore()` must put back the `still` counters after placing everything:
  `place()` wakes the neighbours of each particle it puts down.
- `remove()` keeps `_tracked` valid (it's swap-remove); any new way of
  moving particles between pool slots must do the same.
- New members of `World` go after `_compareCompute` in the header or
  `-Werror=reorder` trips on the constructor's initialiser list.

## M5 things that bit us (don't undo them)

- `half` is a reserved word in GLSL; the node field is `halfSize` there.
- GPU buffers only grow: never use `.length()` of an SSBO array for a
  count, pass it as a uniform.
- `GravityField::Node` is uploaded as is (44 bytes, all 4-byte members);
  keep the `static_assert` and the GLSL struct in step.
- `World` talks to the GPU only through `FieldEvaluator`; the simulation
  tests build without GL.
