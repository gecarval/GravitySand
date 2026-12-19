# Handoff: where GravitySand stands

Branch `feat/falling-sand-engine`. Milestones M0–M6 in `docs/ROADMAP.md` are
done, and so is the M5 "later" list except the GPU falling-sand step (the
roadmap says why it was left). After M6 came the multithreaded scan and heat
pass, the GPU tree build (LBVH), GPU heat and air resistance. The roadmap
holds the decisions and edge cases per milestone; `README.md` has the build,
controls, tests and the benchmark tables.

## Run and test

- `make run`: build and start. `make PROFILE=1` builds with Tracy (pinned
  `TRACY_TAG`, fetched into `lib/tracy`); run `make fclean` when switching,
  because make doesn't track flags.
- `make test`: headless simulation tests (`tests/sim_test.cpp`).
  `make test SAN=1`: the same under ASan/UBSan (~8 min).
- `make gputest`: GPU checks (field, tree, heat, fallbacks) through a
  surfaceless EGL context (`tests/HeadlessGL.hpp`), no window. It exits 0
  with a note on a machine without compute.
- `make bench`: CPU vs GPU and 1 vs N threads at 10k / 100k / 1M particles.
  GPU timings move a lot with the GPU's clock: run it twice, and not while
  something else loads the machine.
- Config in `config/` (git-ignored): `settings.json` (autosaved on quit
  unless it was broken at load), `materials.json` and `reactions.json`
  (written from the built-in defaults when missing). Delete a file to get
  the defaults back. Saved worlds go to `saves/*.gsnd` (git-ignored).

## A tick

`World::step`: `contextFor` (settings, uniform gravity, and with n-body or
attractors `prepareGravity`: block masses, tree, field per block) →
`scanAll` (falling-sand rules, 4 checkerboard passes, multithreaded) →
`diffuseHeat` (multithreaded, or GPU when chosen) → `react` (sequential) →
`despawnFar` / `settleChunks` → `recordTracked`. `getTimings()` has the
milliseconds of each phase; the overlay (F3) shows them.

## Code map (`classes/game/`)

- `App`: scenes, menus, shortcuts (through `Keymap`), save/load, drag and
  drop, scenario gravity, inspector follow, wiring of the GPU evaluators.
- `Settings`: registry of every setting; the panel, JSON and resets are
  generated from it. `loadText` / `dumpText` take a section filter (world
  files carry only time, world, gravity, atmosphere, thermal). `Keymap`
  lives in it and is saved under `"keys"`.
- `World` (`World.cpp`): chunked grid, particle pool (swap-remove), movement
  (`travel`, `tryMove`, `displace`), sleep, the 4-pass scan (`scanAll`,
  `createScanRing`, `takeSnapshots`, `eraseDead`), presets, drawing.
- `WorldThermal.cpp`: heat (`diffuseHeat` in gather form, GPU job packing,
  `heatCode`), reactions (`react`, `tryReaction`, `convert`), heat brush.
- `WorldGravity.cpp`: block masses, tree build (CPU, or on the GPU via
  `FieldEvaluator::evaluateMasses`), field evaluation per block with the
  Auto / CPU / GPU choice and compare mode, `localGravity`, attractors,
  gravity overlays.
- `WorldBodies.cpp`: body motion (M8): labelling (`labelBodies`), members
  and centres (`gatherBodies`), pull between bodies (`pullBodies`), whole-
  body shifts (`moveBodies`, `shiftBody`), collisions, the Binary orbit.
- `WorldIO.cpp`: `.gsnd` files (`save`, `readFile`, `restore`), stroke undo,
  particle tracking for the inspector.
- `Substance` → `Solid` / `Liquid` / `Gas`: per-material rules (named so
  because raylib has a global `struct Material`). `Particle`: 40-byte POD.
- `MaterialRegistry`, `ReactionTable`: the JSON-driven materials and rules.
- `GravityField`: flat CPU quadtree (`build`, `at`, `direct`).
  `FieldEvaluator` / `HeatEvaluator`: the interfaces `World` uses for the
  GPU, so the simulation never includes GL.
- `GpuGravity` (field walk on the CPU's tree), `GpuTree` (LBVH: Morton,
  radix sort, Karras, bottom-up, walk), `GpuHeat` (heat substeps).
  `GLFunctions`: the compute function loader.
- `Brush` (paint / heat / cool / inspect, strokes for undo), `Hud` (overlay,
  status bar, legend, help, inspector), `SettingsPanel` (tabs, Materials,
  Reactions), `CameraController`, `Keymap`, `SimClock`, `Random`,
  `Notifications`, `Heatmap`, `MaterialPalette`, `Menus`.
- `classes/core/Profiler.hpp`: Tracy macros, empty without `PROFILE=1`.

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
- The two-disk test's centre-of-mass drift reads 0.50 cells: one disk
  shifts a whole cell a tick before the other. Momentum stays about 0.

Determinism and threads
- The thread count must never change a result (`make test` checks 1 vs 4
  threads in Fixed, Infinite and n-body worlds). In anything the scan
  touches use `world.random()` (a per-chunk stream during the scan),
  `remove()` (deferred during the scan) and `probeFar()` for reads past
  `_farLimit`. Never `_random` directly on the scan path.
- Iterate chunks with `sortedChunks()` wherever order changes a result;
  hash-map order made loaded worlds drift from the saved ones.
- `findChunk()`'s cache is thread-local and keyed by `_generation` (changes
  when chunks are freed). `Chunk::count`, `changed`, `active`, `pixelsDirty`
  are atomics. The chunk map must not grow during the scan.
- Every OpenMP loop on the simulation uses `num_threads(_scanThreads)`.
- Displacement in the scan reads the gravity of the particle being stepped
  from `ScanState` (set by `applyGravity`), not from `_downX/_downY`.

Heat and reactions
- The reaction pass walks the pool from the end; `removeDuringReactions`
  carries the "reacted" mark across swap-removes.
- Heat only exchanges with particles whose chunk is processed (`heatMark`),
  or energy leaks; wrap edges make every chunk count.
- A NaN temperature is reset before the exchange, or it spreads.

Files, undo, tracking
- `restore()` puts the `still` counters back after placing everything
  (`place()` wakes neighbours). `remove()` / `eraseDead()` keep `_tracked`
  valid; any new way of moving particles between pool slots must too.

GPU
- GLSL reserves `half` and `common`. GPU buffers only grow: pass counts as
  uniforms, never use `.length()` of an SSBO array.
- `GravityField::Node` (44 bytes) is uploaded as is; keep the
  `static_assert` and the GLSL struct in step.
- The compute modes (`Settings::ComputeModes`, one per simulation) are
  read in `contextFor()` every tick. A new simulation gets its own switch
  and its own reason in `ComputeStatus`; never reuse another one's.
- The GPU tree (LBVH) differs from the CPU quadtree by the Barnes–Hut error
  (~1–5%), not by rounding; compare-mode thresholds must allow that.

Build
- `-Werror=reorder`: a constructor's initialiser list must follow the
  member order in the header (`World`, `Chunk`); add new members where the
  initialiser list expects them.
- `Settings` is non-copyable; tests copy the sub-structs.

## Known gaps

- Nothing added since M3 has run in a real window: the heat / cool /
  inspect tools, Heat, Reactions and Gravity tabs, attractor menu, gravity
  overlays, Compute tab, body overlay and "Colour by: Body", the Binary
  preset, F1 help, inspector panel and follow, save /
  load menus, drag and drop, and the GPU path on raylib's GL 3.3 context
  (only the headless 4.3 context ran the shaders). A manual pass with
  `make run` is the most useful next step.
- GPU heat works but is slower than the multithreaded CPU pass at every
  size; Auto keeps heat on the CPU.
- N-body worlds match the saved run closely after loading, not bit for bit
  (cached block fields are re-evaluated). Uniform worlds replay exactly.
- A world file with another format version is refused, but no test covers
  it.
- Body velocities aren't saved (M14): a loaded n-body world's bodies start
  from rest. Gases aren't part of bodies, so an atmosphere doesn't start
  with its planet's velocity.

## Status at the last handoff (2026-12-19)

- Committed and pushed: Part 2 plan, M7, M8, the stable debug overlay.
  `make test`, `make test SAN=1` and `make gputest` pass on that commit.
- Not run yet: `make bench`. It has new rows for the body phase (two bodies
  at 10k / 100k / 1M, finding bodies every 10 ticks and every tick); put the
  numbers in the README. The gravity rows now run with body motion off, so
  they stay comparable with the old table.
- Not tried in a window: everything listed under Known gaps, plus the
  overlay width fix.
- Pushing: SSH to GitHub is refused on this machine; push over HTTPS with
  `git -c credential.helper='!gh auth git-credential' push
  https://github.com/gecarval/GravitySand feat/falling-sand-engine`.
- How the user works: one milestone at a time, a commit and push only when
  asked, no AI attribution in commits, minimal comments, and when asked to
  plan, edit the docs only (no builds or experiments).

## Next steps (pick one)

- Part 2 of `docs/ROADMAP.md` (M7–M14): M7 (compute switches) and M8
  (bodies attract each other) are done. Next is M9 (baseline scenarios),
  then short-range neighbour forces on the grid particles (M10–M12):
  repulsion and a weak attraction from per-material values, with a small
  `mix` table for exceptions such as oil and water. Liquids get a pressure
  solve (the grid form of the repulsion), which must stay fast: multigrid,
  warm start, awake liquid only. No second particle pool, and no
  ParticleLifeCpp attraction table: that project is only a source of code
  (neighbour-sum loop, GPU scaffolding).

- The manual pass above, fixing what it finds.
- The GPU falling-sand step (roadmap M5 "later"): only worth it if the whole
  simulation state moves to the GPU; the heat experiment shows per-tick
  copies eat the gain.
- Cheaper CPU candidates (not profiled yet; Tracy would tell): block-mass
  aggregation and the surface percentile at 1M particles, the O(N)
  reaction and ground-height passes every tick.
