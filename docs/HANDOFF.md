# Handoff: where GravitySand stands

Branch `feat/falling-sand-engine`. Milestones M0–M14 in `docs/ROADMAP.md`
are done (M8.5, performance, postponed; M11–M13 with known limits listed
there), and so is the M5 "later" list except the GPU falling-sand step.
M9 recorded baselines (`make scenarios`), M10 added neighbour forces, M11
the liquid pressure solve, M12 gas buoyancy and thermal motion, M13 the
GPU paths for both, M14 the UI, presets and world file v2. The roadmap holds the
decisions and edge cases per milestone; `README.md` has the build,
controls, tests and the benchmark tables.

## Run and test

- `make run`: build and start. `make PROFILE=1` builds with Tracy (pinned
  `TRACY_TAG`, fetched into `lib/tracy`); run `make fclean` when switching,
  because make doesn't track flags.
- `make test`: headless simulation tests (`tests/sim_test.cpp`).
  `make test SAN=1`: the same under ASan/UBSan (~8 min).
- `make scenarios`: the M9 baselines (sealed atmosphere, leak, mixing,
  plume, U-tube, dam break, waterfall, drop, lava on water) as numbers,
  run under the Rules model then the Forces model.
- `make gputest`: GPU checks (field, tree, heat, fluid forces, pressure,
  fallbacks) through a
  surfaceless EGL context (`tests/HeadlessGL.hpp`), no window. It runs
  twice: as GL 4.3 (`#version 430`) and with `GPU_GLSL330=1`, which
  compiles every shader the way the game window does (`#version 330` + ARB
  extensions). It exits 0 with a note on a machine without compute.
- `make scenes` (M8.5): three n-body scenes (solids, planet + vapour, gas
  only) at four sizes up to ~460k particles; ms per tick by phase and the
  worst tick. `./scenes <scene> <radius> <ticks>` prints one JSON line.
  Timings move by a few ms between runs on this machine: compare the best
  of 3 runs, and rebuild `scenes` first (`make scenes` does).
- `make profile`: the same scenes under callgrind, single-threaded, top
  functions inside `World::step`.
- `make bench`: CPU vs GPU and 1 vs N threads at 10k / 100k / 1M particles.
  GPU timings move a lot with the GPU's clock: run it twice, and not while
  something else loads the machine.
- Config in `config/` (git-ignored): `settings.json` (autosaved on quit
  unless it was broken at load), `materials.json` and `reactions.json`
  (written from the built-in defaults when missing). The game reads these
  files, not the defaults: a change to a built-in default must also be made
  in the local file (or the file deleted to regenerate it). Saved worlds go
  to `saves/*.gsnd` (git-ignored).

## A tick

`World::step`: every 120 ticks (16k+ particles) `sortParticles` puts the
pool in chunk and cell order → `contextFor` (settings, uniform gravity, and
with n-body or attractors `prepareGravity`: block masses for awake chunks,
tree, field per block for due chunks, surface level every 10 ticks) →
`updateBodies` (label every `bodyInterval` ticks, gather only when needed,
pull, move) → `scanAll` (falling-sand rules, 4 checkerboard passes,
multithreaded) → `applyBodyLoss` → `diffuseHeat` (multithreaded, or GPU
when chosen) → `react` (sequential) → `despawnFar` / `settleChunks` →
`recordTracked`. With the Forces model, `computeForces` (WorldForces.cpp,
CPU or GPU) runs before the scan and `solvePressure` (WorldPressure.cpp)
right after the liquids' prediction; gases move in `Gas::stepOnForces`. `getTimings()` has the milliseconds of each phase; the
overlay (F3) shows them. `App` runs ticks through `SimClock`, which stops
catching up after one tick period of real time per frame.

## Code map (`classes/game/`)

- `App`: scenes, menus, shortcuts (through `Keymap`), save/load, drag and
  drop, scenario gravity, inspector follow, wiring of the GPU evaluators.
- `Settings`: registry of every setting; the panel, JSON and resets are
  generated from it. `loadText` / `dumpText` take a section filter (world
  files carry only time, world, gravity, atmosphere, thermal). `Keymap`
  lives in it and is saved under `"keys"`.
- `World` (`World.cpp`): chunked grid, particle pool (swap-remove,
  `sortParticles`), movement (`travel`, `tryMove`, `displace`), sleep, the
  4-pass scan (`scanAll`, `createScanRing`, `takeSnapshots`, `eraseDead`),
  presets, drawing (chunk pixels go into shared atlas textures:
  `colourPixels` in parallel, `uploadPixels`, `atlasSource`).
- `WorldThermal.cpp`: heat (`diffuseHeat` in gather form, per-material-pair
  coefficient table, `heatChunks`, GPU job packing), reactions (`react`,
  `tryReaction`, `convert`), heat brush.
- `WorldGravity.cpp`: block masses (`aggregateMass`, parallel per chunk),
  tree build (CPU, or on the GPU via `FieldEvaluator::evaluateMasses`),
  field evaluation per block with the Auto / CPU / GPU choice and compare
  mode, `sampleField` / `localGravity`, `findSurfacePotential`, attractors,
  gravity overlays.
- `WorldBodies.cpp`: body motion (M8): labelling (`labelBodies`: parallel
  flood fill per chunk, border links, union-find, numbering), members and
  centres (`gatherBodies`), momentum hand-over (`loseMomentum`,
  `applyBodyLoss`), pull between bodies (`pullBodies`), whole-body shifts
  (`moveBodies`, `shiftBody`), collisions, the Binary orbit.
- `WorldIO.cpp`: `.gsnd` files (`save`, `readFile`, `restore`; version 2
  writes body grains loose with absolute velocities), stroke undo,
  particle tracking for the inspector.
- `WorldForces.cpp` (M10): neighbour forces (repulsion, cohesion,
  viscosity, `mix` exceptions) per fluid particle; GPU packing and compare
  mode. `WorldPressure.cpp` (M11): per-chunk pressure blocks, cached faces,
  CG with a multigrid preconditioner, resting liquid, wake-on-flow, and
  the flattening for the GPU solve.
- `FluidEvaluator` / `GpuFluids` (M13): force shader and red-black
  pressure shader.
- `Substance` → `Solid` / `Liquid` / `Gas`: per-material rules (named so
  because raylib has a global `struct Material`). `Particle`: 40-byte POD.
- `MaterialRegistry`, `ReactionTable`: the JSON-driven materials and rules
  (built-in defaults in their `.cpp`).
- `GravityField`: flat CPU quadtree (`build` → `buildRange`, top-down by
  partitioning; `at`, `direct`). `FieldEvaluator` / `HeatEvaluator`: the
  interfaces `World` uses for the GPU, so the simulation never includes GL.
- `GpuGravity` (field walk on the CPU's tree), `GpuTree` (LBVH: Morton,
  radix sort, Karras, bottom-up, walk), `GpuHeat` (heat substeps).
  `GLFunctions`: the compute function loader and shader header.
- `Brush` (paint / heat / cool / inspect, strokes for undo), `Hud` (overlay,
  status bar, legend, help, inspector), `SettingsPanel` (tabs, Materials,
  Reactions), `CameraController`, `Keymap`, `SimClock`, `Random`,
  `Notifications`, `Heatmap`, `MaterialPalette`, `Menus`.
- `classes/core/Profiler.hpp`: Tracy macros, empty without `PROFILE=1`.
- `tests/scenes.cpp`: the M8.5 scenes. `docs/profiles/`: the HTML tick
  profile M8.5 started from (2026-12-19).

## Things that bit us (don't undo them)

Simulation
- Liquids move toward a drop they can see up to `fluidity × 64` cells along
  their row, and surface particles with an open side stay awake; without it
  pools freeze on terraces. A failed density swap resets `still`.
- Gas band offsets come from `shade`; Fire may rewrite its shade only
  because it has `"band": false`.
- Physics settings call `wakeAll()`; render settings must not.
- Substances read `context.height`; never recompute height from position
  (only right under uniform gravity). Height is Δφ / √(g · g_surface).
- Uniform-only gravity keeps its global fast path (`_fieldMode` false).

Bodies (M8)
- A particle's velocity inside a body is relative to the body. Anything
  that moves a particle out of or into a body must convert it (see
  `labelBodies`, `gatherBodies`, `dissolveBodies`).
- A body's position is integrated, not measured: measuring it every tick
  let water sloshing inside a planet drain its orbit.
- Loose particles touching a body are in the wrong frame and lose
  momentum when the falling-sand rules stop them; cells up to
  `_bodyReach` apart therefore count as connected.
- Bodies reaching into each other must not pull as points (a ring around
  a planet blew apart).
- `insertRaw` clears `Particle::body` (undo, file loads).
- A body's momentum is the body's plus its grains' relative motion. The
  scan hands every grain's velocity change to its body (`loseMomentum`,
  applied in `applyBodyLoss` right after the scan); `impact` debits its
  kicks. Excluding the grain's gravity from that credit made bodies gain
  momentum: grains fall for several ticks before they land.
- Relabelling sums every member's full momentum and re-frames every
  member, including the body that keeps its identity; skipping that left
  rigid grains with stale speeds (a stone moon nearly doubled momentum).
- Labelling numbers bodies in the order their first cell appears (sorted
  chunks, then cells), whatever the threads do; keep that when changing it.
- `_members` are gathered again only after labelling or when `_layout`
  changed. Anything that moves particles between pool slots or changes a
  material must bump `_layout` (`remove`, `eraseDead`, `convert`,
  `insertRaw`, `sortParticles` do).
- The two-disk test's centre-of-mass drift reads 0.49 cells: one disk
  shifts a whole cell a tick before the other. Momentum stays about 0.

Determinism and threads
- The thread count must never change a result (`make test` checks 1 vs 4
  threads in Fixed, Infinite and n-body worlds). In anything the scan
  touches use `world.random()` (a per-chunk stream during the scan),
  `remove()` (deferred during the scan) and `probeFar()` for reads past
  `_farLimit`. Never `_random` directly on the scan path.
- Parallel sums over particles use a fixed number of index slices (64)
  added in slice order (`gatherBodies`, `labelBodies`), never a reduction
  whose order depends on the thread count. Body momentum hand-over uses
  fixed-point integer atomics for the same reason.
- Iterate chunks with `sortedChunks()` wherever order changes a result;
  hash-map order made loaded worlds drift from the saved ones.
- `findChunk()`'s cache is thread-local and keyed by `_generation` (changes
  when chunks are freed). `Chunk::count`, `changed`, `active`, `pixelsDirty`
  are atomics. The chunk map must not grow during the scan.
- The scan and heat loops use `num_threads(_scanThreads)`. The loops added
  in M8.5 (`aggregateMass`, `labelBodies`, `gatherBodies`,
  `sortParticles`, field evaluation) use OpenMP's default thread count, so
  the Threads setting doesn't limit them yet; results don't depend on it
  either way. Add `num_threads(_scanThreads)` to them if that matters.
- Displacement in the scan reads the gravity of the particle being stepped
  from `ScanState` (set by `applyGravity`), not from `_downX/_downY`.

Heat and reactions
- The reaction pass walks the pool from the end; `removeDuringReactions`
  carries the "reacted" mark across swap-removes.
- Heat only exchanges with particles whose chunk is processed (`heatMark`),
  or energy leaks; wrap edges make every chunk count.
- Awake chunks without heat activity are checked every 4 ticks, not every
  tick; dropping the awake rule entirely would miss hot sand landing in
  cold water (both sides look quiet until they touch).
- A NaN temperature is reset before the exchange, or it spreads.
- Clouds rain or snow with a 0.0005 chance per tick (~33 s per cloud cell);
  each emit removes the cloud cell, so total water stays constant.

Staggered work (M8.5)
- Awake chunks re-evaluate their field every 3 ticks, quiet ones every 30;
  the surface level is found every 10 ticks. Auto then uses the GPU field
  on fewer ticks (619 of 900 in the GPU world test): some ticks fall under
  the 2048-sample threshold, where the CPU is cheaper.

Fluids on forces (M10–M13)
- Determinism holds here too: the force pass and the pressure solve give
  the same result for any thread count (fixed slice order, red-black).
- Resting liquid (`quietTicks = 8`) skips the solve; only flow across a
  fixed face wakes it (wake-on-flow, applied serially after the solve).
- GPU forces differ from the CPU by rounding except at r = 1 where the
  force law jumps: tests check the share of mismatches, not the max.
- The GPU pressure solve has no multigrid: 32 sweeps plus warm start.
  Deep pools from cold take a few ticks; the setting "Pressure sweeps per
  tick (GPU)" trades speed for that.
- Several experiments failed and were reverted (solving every other tick,
  a film flowSideways rule, gas viscosity, cell-centred liquid forces,
  skipping rigid stone); the roadmap says why.

Files, undo, tracking
- `restore()` puts the `still` counters back after placing everything
  (`place()` wakes neighbours). `remove()` / `eraseDead()` /
  `sortParticles()` keep `_tracked` valid; any new way of moving particles
  between pool slots must too.

GPU
- The game window is a GL 3.3 context: compute shaders compile as
  `#version 330` with ARB extensions, so no GLSL 4.x built-ins (`findMSB`
  broke every GPU path). `make gputest` checks that path.
- GLSL reserves `half` and `common`. GPU buffers only grow: pass counts as
  uniforms, never use `.length()` of an SSBO array.
- `GravityField::Node` (44 bytes) is uploaded as is; keep the
  `static_assert` and the GLSL struct in step.
- The compute modes (`Settings::ComputeModes`, one per simulation) are
  read in `contextFor()` every tick. A new simulation gets its own switch
  and its own reason in `ComputeStatus`; never reuse another one's.
- The GPU tree (LBVH) differs from the CPU quadtree by the Barnes–Hut error
  (~1–5%), not by rounding; compare-mode thresholds must allow that.

Drawing
- Chunk pixels live in 2048×2048 atlases (`_atlases`, a slot per chunk,
  `_freeSlots` when chunks are freed) drawn grouped by atlas. Source
  rectangles are inset by 1/100 texel so nearest sampling never reads a
  neighbouring slot. Every awake chunk is marked dirty each tick
  (`settleChunks`); colouring is parallel, uploads stay on the main thread.

Build and measuring
- `-Werror=reorder`: a constructor's initialiser list must follow the
  member order in the header (`World`, `Chunk`); add new members where the
  initialiser list expects them (or give them default member initialisers).
- `Settings` is non-copyable; tests copy the sub-structs.
- A stale `scenes` binary once made two experiments look useless: rebuild
  before measuring.

## Known gaps

- Nothing added since M3 has run in a real window: the heat / cool /
  inspect tools, Heat, Reactions and Gravity tabs, attractor menu, gravity
  overlays, Compute tab, body overlay and "Colour by: Body", the Binary
  preset, F1 help, inspector panel and follow, save / load menus, drag and
  drop. Since this handoff also: the atlas renderer (check for seams between
  chunks when zoomed out, all colour modes, painting, loading) and the
  `SimClock` change (a slow world should run in slow motion at a steady
  frame rate, with "behind" in the HUD).
- M8.5 targets not met (400k particles, 4 threads; see the roadmap table):
  solids 20 ms per tick (target 16), planet + vapour 47 (25), gas only 18
  (10). What's left: moving gas in the scan (~33 ms in planet + vapour,
  needs M12's forces), sand settling (~9.5 ms in solids), heat in the gas
  scene (real cooling, memory-bound). Postponed by the user.
- GPU heat works but is slower than the multithreaded CPU pass at every
  size; Auto keeps heat on the CPU.
- N-body worlds match the saved run closely after loading, not bit for bit
  (cached block fields are re-evaluated). Uniform worlds replay exactly.
- Gases aren't part of bodies, so a loaded planet's atmosphere doesn't
  start with its planet's velocity.
- M13: the pressure step is ~9.5 ms at 100k liquid cells on either path
  (budget 2 ms); meeting it needs the liquid's state kept on the GPU.
- Not tried in a window yet: the M14 Fluids settings, "Mix with" editor,
  "Colour by: Pressure", and the Dam break / U-tube / Gas chamber presets.

## Status at the last handoff (2026-12-20)

- Committed and pushed through M14 on `feat/falling-sand-engine`. `make
  test`, `make scenarios` and `make gputest` pass; `make test SAN=1` was
  run at the M14 merge (see the last commit).
- Pushing: SSH to GitHub is refused from the agent's shell; push over HTTPS
  with `git -c credential.helper='!gh auth git-credential' push
  https://github.com/gecarval/GravitySand.git feat/falling-sand-engine`, then
  fetch the same way into `refs/remotes/origin/feat/falling-sand-engine`
  (`origin` is an SSH URL) so `git status` is right.
- How the user works: one milestone at a time, a commit and push per
  finished step, no AI attribution in commits, minimal comments, long
  jobs in the background (they hate waiting), and no code agents since
  M12. They play the game while you work; ask them for a `make run` check
  when a change can't be seen headlessly.

## Next steps (pick one)

- A manual pass with `make run` over the Known gaps, fixing what it finds.
- Merge `feat/falling-sand-engine` into `master`.
- A GPU-resident liquid pipeline (positions, chunks and velocities kept on
  the GPU between ticks) to meet the 2 ms pressure budget.
- M8.5 leftovers when performance comes back: block masses updated on
  `place` / `unplace`, each block's finished pull stored so particles skip
  `gravityFrom`, skipping relabelling when nothing changed, and a field
  refresh driven by mass change.
