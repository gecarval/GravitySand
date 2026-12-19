# GravitySand Roadmap

Falling sand with reactions, on a grid, pulled by Barnes–Hut gravity, with the
heavy work on the GPU.

## Core design

### World: a grid with float particles

- The world is a grid where each cell holds at most one particle
  (`int32 cell -> particle index`, `-1` for empty). The main menu chooses one
  of two modes when you create the world:
  - **Fixed**: one grid of `W x H` cells (e.g. 512x288 up to 2048x2048), with
    each edge set to `Wall | Void (delete) | Wrap`.
  - **Infinite**: the grid is split into chunks (e.g. 64x64 cells) kept in a
    hash map by chunk coordinate. A chunk is created when something enters it
    and freed when it has been empty for a while. Only chunks with moving
    particles are simulated; the rest sleep.
- Both modes sit behind one `World` interface (`at`, `swap`, `spawn`,
  `forEachActiveChunk`), so materials, reactions and gravity don't know which
  mode they run in. Fixed mode is just one big chunk with edge rules.
- Cell coordinates are `int64` with floor division, so negative coordinates
  work. A particle's float position is stored relative to its chunk, which keeps
  float precision even far from the origin.
- Each particle also keeps a float `pos`, `vel` and `acc`. The cell it sits in
  is always `floor(pos)`. The float part is the sub-cell offset, so slow
  movement builds up over frames instead of rounding down to zero.
- Each tick a particle wants to move `vel * dt`. It walks the path cell by
  cell (DDA) until it hits something. That collision is where the falling-sand
  rules run: slide, spread, swap or react.
- The grid is the authority on who is where. Floats never overlap, because a
  particle only moves into a cell it has claimed.

### Particle model

You asked for `Particle -> Solid/Liquid/Gas -> Sand/Water/...`. A virtual object
per particle would rule out the GPU and kill the cache, so the hierarchy lives
on the **material**, and each particle is plain data:

```
struct Particle {                // POD, one per cell in use, GPU-uploadable
    Vector2  pos, vel, acc;
    float    temperature;
    float    life;               // gas/fire lifetime, -1 = forever
    float    potential;          // φ from the gravity pass, gives gas height
    float    moisture;           // clouds: water left to rain or snow
    uint16_t material;           // index into MaterialRegistry
    uint8_t  flags;              // updated-this-tick, static/asleep, ...
    uint8_t  colorJitter;        // per-grain shade so piles aren't flat
};

class Material {                 // base: shared, data-driven properties
    name, colour(s), mass, density, heatCapacity, conductivity,
    friction, restitution, spawnTemperature, brushable
    virtual MoveResult move(World&, ParticleRef) const = 0;
};
class SolidMaterial  : Material  // falls, piles up at an angle of repose
class LiquidMaterial : Material  // falls, then spreads sideways by `fluidity`
class GasMaterial    : Material  // floats to its height band, spreads, `life` decays
```

The materials are **instances** of those three classes. Their numbers come
from `config/materials.json`, so you can tune them without recompiling.
**Every material can be painted with the brush**; the "made by" column is
where it also comes from during a run.

| Class  | Material     | Also made by                                    |
|--------|--------------|-------------------------------------------------|
| Solid  | Sand         | —                                               |
| Solid  | Stone        | Lava cools below `freezePoint`                  |
| Solid  | Glass        | Sand heats above `meltPoint`                    |
| Solid  | Ice          | Water cools below 0°                            |
| Solid  | Snow         | Cloud precipitates while cold                   |
| Liquid | Water        | Ice / Snow melt, Cloud precipitates while warm  |
| Liquid | Lava         | Stone heats above `meltPoint`                   |
| Gas    | Fire         | —                                               |
| Gas    | Water vapour | Water heats above `boilPoint`                   |
| Gas    | Cloud        | Water vapour condenses in its altitude band     |

Ice is a rigid solid (it doesn't slide, like Stone). Snow is a light powder
solid: it falls slowly, drifts sideways and piles steeper than sand.

### Atmosphere: gases settle at a height set by gravity

Gases don't just rise. Each gas settles in a band at a certain "height" above
the mass and floats there, like layers of an atmosphere around a planet.

- "Height" is the **gravitational potential** φ, which the Barnes–Hut walk
  computes next to the acceleration at almost no extra cost. Using φ instead of
  the distance to one centre of mass means it still works with two planets, an
  odd-shaped one, or uniform gravity, where φ is simply height along `g`.
- The air density falls with height: `ρ_air(φ) = ρ0 · exp(-(φ - φ_surface)/H)`.
  A gas is pushed up while it is denser than the air would be at its height
  and down while it is lighter, so it settles where `ρ_gas == ρ_air`. Each gas
  can also set an explicit `targetHeight` in `materials.json` to override that.
- Vapour settles low; Cloud is lighter and settles higher. Fire just rises
  fast and burns out before it settles.
- Inside its band a gas spreads sideways (around the planet) and away from its
  own kind, so clouds form a shell instead of a clump.
- No gravity at all: there's no band, so gases just diffuse.

### "Hot" and "cold" are temperatures

Every particle carries a temperature. Heat spreads between neighbours according
to `conductivity`. Fire and Lava are heat sources and the ambient temperature
is a heat sink. A reaction is a rule in `config/reactions.json`:

```json
{ "from": "Sand",  "when": "temp > 1700", "to": "Glass" }
{ "from": "Stone", "when": "temp > 1200", "to": "Lava"  }
{ "from": "Lava",  "when": "temp < 900",  "to": "Stone" }
{ "from": "Water", "when": "temp > 100",  "to": "WaterVapour" }
{ "from": "Water", "when": "temp < 0",    "to": "Ice" }
{ "from": "Ice",   "when": "temp > 2",    "to": "Water" }
{ "from": "Snow",  "when": "temp > 1",    "to": "Water" }
{ "from": "WaterVapour", "when": "temp < 60 && inBand && neighbours(WaterVapour) >= 3", "to": "Cloud" }
{ "from": "Cloud", "emit": "Water", "when": "temp >= 0", "chance": 0.002 }
{ "from": "Cloud", "emit": "Snow",  "when": "temp < 0",  "chance": 0.002 }
```

`emit` rules spawn a new particle in the free cell below the cloud (relative to
local gravity) and use up some of the cloud's `moisture`. A cloud with no
moisture left dissolves.

So "Sand X Hot" means "Sand next to anything hot enough to heat it past the
threshold". Fire, lava and a heat brush all count without any special code.
Contact rules (`A touching B -> C + D`, with a probability) use the same table,
for cases like Lava + Water -> Stone + Vapour, which is a lot faster than
waiting for heat to spread.

### Gravity

Two sources, mixed by settings:

1. **Uniform gravity**: a constant `g` vector, the usual falling-sand "down".
2. **Barnes–Hut n-body**: each particle is pulled by the mass of all the others.
   A proper θ-criterion traversal with softening `ε`.

The falling-sand rules have to work relative to the **local** gravity
direction, not screen-down. The acceleration is rounded to one of 8 directions
and that gives "below", "below-left" and "below-right". This is what lets sand
pile up around a planet's core.

### GPU strategy (following ParticleLifeCpp)

Reuse the `GLFunctions` loader from ParticleLifeCpp: compute through the ARB
extensions on raylib's GL 3.3 context, with a CPU fallback when compute isn't
available.

- **Rendering**: the grid becomes an `RGBA8` texture, one pixel per cell, drawn
  with point filtering through `Camera2D`. That's one draw call instead of
  30k `DrawRectangle` calls. In Infinite mode each visible chunk has its own
  small texture (pooled and reused), and only chunks inside the camera view
  are drawn.
- **Barnes–Hut on the GPU**, in stages: build the tree on the CPU as a flat
  array → upload it to an SSBO → walk it in a compute shader with a stack.
  Later, build the tree on the GPU too (Morton codes + radix sort + LBVH, Karras
  2012).
- **Cellular step on the GPU** comes last: Margolus / checkerboard passes so
  threads never claim the same cell. Until then the CA runs on the CPU with
  OpenMP over checkerboard chunks.
- One side owns the state at a time. No full readback every frame.

---

## M0: Groundwork ✅

**Done**
- [x] `GLFunctions` copied from ParticleLifeCpp (compute support is detected
      at startup and shown in the overlay), `CameraController` adapted,
      `json.hpp` added.
- [x] `Settings` registry (`classes/game/Settings.*`): every setting is a plain
      field plus an entry with range, default, label and listeners. The
      settings panel, `config/settings.json` and "Reset to defaults" are all
      generated from it, so a new setting is one line.
- [x] Fixed timestep (`SimClock`): `dt = 1 / tickRate`, accumulator, speed
      multiplier, max ticks per frame. When the cap is hit, leftover time is
      dropped and the overlay shows "behind".
- [x] Seeded RNG (`Random`, xoshiro256**): gives the same sequence with any
      compiler or standard library.
- [x] Debug overlay (F3): FPS, sim ms, ticks per frame, tick, particles,
      world, seed, compute path.
- [x] Status bar: world position under the mouse, cell, chunk (Infinite),
      "outside the world" (Fixed), zoom, mode, run state, shortcuts.
- [x] Main menu: New world (Fixed or Infinite with their own options, seed,
      preset), Load world (says it isn't available yet), Settings, Quit.
      Esc opens the pause menu (Resume, Settings, Back to main menu, Quit).
- [x] Old-code bugs fixed: `Particle::operator=` (now the default copy) and
      the y-flip in `renderAt` (removed; particles are drawn in camera space).

**UI/UX**: tabbed settings panel (Tab) with Time / World / Gravity / Render /
Debug tabs, "Reset to defaults" on each, Save / Load buttons. Space pauses, `.`
steps one tick (and pauses first if running). Fixed-world edges are drawn in
the colour of their rule: wall grey, void red, wrap blue.

**Edge cases handled**: missing settings file (defaults, no warning); broken
JSON (defaults plus an error notification, and the file isn't overwritten on
exit until you save); wrong types, unknown keys, unknown choices and
out-of-range values (clamped, with warnings); a save is written to a `.tmp`
file and renamed, so it's never half-written; NaN slider input; restarting
the world from the World tab takes two clicks; keys go to a slider while its
value is being typed.

**Notes**
- Until M1 the world is filled with the old n-body particles, so there's
  something to tick. Edges, despawn distance, seed and presets already apply.
  Chunk size and limit are stored but only used from M1.
- No Thermal tab yet: it comes with M3, so it doesn't show settings that do
  nothing.
- No separate substeps setting: ticks per second covers it for now.

## M1: Grid world, new Particle, base materials ✅

**Done**
- [x] `World` (`classes/game/World.*`): chunked grid for both modes (a Fixed
      world is its chunks created up front, with edge rules), dense particle
      pool with swap-remove, `spawn`, `erase`, `remove`, `particleAt`,
      `probe`, `tryMove`.
- [x] `Particle` is a 40-byte plain struct: `int32` cell, sub-cell float
      offset, velocity, temperature, life, material, parity, shade. The cell is
      the authority; the offset keeps slow movement from rounding away and
      keeps precision far from the origin.
- [x] `Substance` → `Solid` / `Liquid` / `Gas` (the base is not called
      `Material` because raylib already has a global `struct Material`), plus
      `MaterialRegistry` loaded from `config/materials.json`. The file is
      written from built-in defaults when missing; a broken file falls back to
      the defaults with an error. All 10 materials are in it and can be
      painted: rigid solids (Stone, Glass, Ice) don't move, Snow falls slowly
      with drift, Lava is a slow liquid, gases rise (no height bands until M2).
- [x] Movement: gravity → drag → displacement capped at `maxSpeed` cells per
      tick → sub-steps under one cell, x then y, so nothing skips a cell.
      Blocked axis: offset clamped, velocity × `-restitution`. Then the
      substance's rule runs, relative to gravity rounded to 8 directions
      (solids slide diagonally, liquids also spread by `fluidity`, gases do
      the same upside down and drift).
- [x] Chunk textures (one per chunk, rebuilt only when the chunk changed).
- [x] Brush: material palette (click or 1–9, 0), radius on Ctrl+wheel,
      circle or square, spray density, "paint over particles", Shift erases,
      preview outline, strokes stamped along the mouse path.

**UI/UX**: palette at the bottom centre with hotkeys and the hovered/selected
material's name; Brush tab in settings; status bar shows the particle under
the mouse (material, °C, velocity, remaining life) and the brush material;
overlay shows particles / limit and chunks (awake, limit reached); Render tab
has "Chunk borders" (awake chunks in green).

**Edge cases handled** (covered by a headless test run under ASan/UBSan):
every particle sits in the cell that points back to it after every tick;
parity flag stops double updates; scan starts downstream and flips the cross
direction each tick; Fixed edges Wall / Void / Wrap; Infinite chunks are
created on entry, freed after 600 empty ticks, capped by the chunk limit (move
is blocked and painting refused with a warning); particles past the despawn
distance from the centre of mass are deleted; pool full refuses spawns with
one warning per stroke and never reallocates; same seed gives the same world;
a falling-sand pile comes to rest and its chunks go to sleep; water levels
flat; fire burns out. Spawn offsets are random so falling grains don't form
stripes.

**Notes**
- N-body gravity is gone until M4: the old particles and quadtree were
  removed with the old `Particle` class. Uniform gravity only for now.
- Chunks are updated on one thread. The checkerboard multithreaded update is
  moved to M5.
- ~60k particles cost about 10 ms per tick when most chunks are awake; M2's
  per-particle sleep should cut that.

## M2: Material behaviour and density ✅

**Done**
- [x] Particle sleep: a particle that hasn't changed cell for `sleepTicks`
      (Time tab, default 10) is skipped by the scan. Any change in its 8
      neighbours, a velocity, or a failed sink attempt wakes it. On top of the
      chunk sleep from M1; a settled pool steps 0 particles per tick.
- [x] Solid: down → random diagonal (chance 1 − friction) → rest. A grain that
      fails to slide falls asleep until disturbed, so high friction (Snow 0.5)
      holds steeper piles.
- [x] Liquid: down → diagonal → sideways. A surface particle only moves
      toward a drop it can see along its row (up to `fluidity × 64` cells
      away, moving at most `fluidity` per tick); a particle with liquid or
      solid on top is pressed into any free side cell. A stored flow
      direction (one bit in the particle) keeps it from jittering. Pools
      level to within one row and then sleep.
- [x] Density: a heavier particle sinks into a lighter liquid or gas along
      gravity, a lighter one rises into a heavier fluid against it; chance
      `1 − lighter / heavier` per try, so equal densities never swap. Sand
      sinks in water, floats on lava, vapour bubbles up through water.
- [x] Gas height bands under uniform gravity ("Air" tab): the ground is the
      99th-percentile height of everything that isn't gas; each banded gas is
      pulled like a spring (capped at its buoyancy) toward
      `H · ln(ρ0 / ρgas)` cells above it, or the `height` in materials.json,
      spread over a band of configurable thickness. Vapour ≈ 35, Cloud ≈ 90
      cells up with the defaults. Fire has `"band": false` and just rises.
      No gravity: gases diffuse.
- [x] Fire flickers (random shade every tick, colour by remaining life).
- [x] Snow / Ice behaviour (already in M1).

**UI/UX**: Materials tab (pick a material; live sliders for density,
gravity scale, drag, friction, bounce, drift, fluidity, band height, spawn
temperature, colour variation; Rigid and Band toggles; Save to file / Revert
to file). Render tab "Colour by": Material / Temperature / Velocity / Density
/ Sleeping, with a legend bottom-left. Middle click picks the material under
the cursor (a middle drag still pans). Overlay shows how many particles
stepped last tick. Physics settings wake everything; render settings don't.

**Edge cases handled** (headless tests, ASan/UBSan): equal densities never
swap; liquid in a one-cell gap rests; a pool on a flat floor levels and
sleeps instead of shimmering (surface particles with an open side stay awake
until level, because a drop far along the row doesn't wake them); sand on a
water surface can't fall asleep before it sinks; gas in a sealed box packs
against the ceiling and nothing is lost; fire with nothing near burns out;
removing a support wakes the pile above through the neighbour wake.

**Notes**
- Revert to file updates materials by name; adding, removing or reordering
  materials needs a new world (particles refer to materials by position).
- The multithreaded chunk update isn't needed yet: a 10k-particle scene
  steps in under 1 ms. It stays a candidate for M5.

## M3: Temperature and reactions ✅

**Done**
- [x] Heat diffusion (`classes/game/WorldThermal.cpp`): each side pair of
      particles exchanges `rate · harmonic(k_a, k_b) · ΔT`, divided by each
      side's heat capacity, so energy is conserved between particles. Free
      cells are air at the ambient temperature (a heat sink, `Air
      conductivity`); walls insulate. Substeps keep every pair under a quarter
      of the difference per substep (`rate` is lowered if 8 substeps aren't
      enough). Heat sources (Fire, `"heatSource": true`) hold their spawn
      temperature. New material keys: `conductivity`, `heatCapacity`,
      `heatSource`.
- [x] Chunks whose temperatures stopped changing (< 0.01 °C per tick for 30
      ticks) are skipped, together with chunks that aren't next to an awake
      or warm one. A settled 57k-particle world costs ~0.5 ms per tick more
      than with heat off; a lava blob in it ~2 ms.
- [x] `ReactionTable` (`config/reactions.json`, written from the built-in
      rules when missing): threshold rules (`above` / `below`), contact rules
      (`touching`, `otherTo`), emit rules (`emit`), with `chance` per tick,
      `heat` / `otherHeat` released or absorbed, `neighbours` (same or target
      material among the 8 neighbours) and `minHeight` above the ground.
- [x] Sand → Glass, Stone ↔ Lava, Water ↔ Ice, Snow → Water, Water → Vapour
      → Cloud → rain or snow; Lava + Water → Stone + Vapour on contact.
- [x] Water cycle closes: in the test, 576 water boils, becomes cloud and
      rains back, and the water total never changes on any tick.
- [x] Ambient temperature drops with height above the ground (`lapseRate`,
      0 turns it off), so high clouds snow.
- [x] A conversion keeps the index, cell, offset, velocity and temperature
      and only changes the material (and with it mass, colour and rules).

**UI/UX**: Heat tab (heat on/off, flow speed, air conductivity, ambient,
lapse rate, reactions on/off, latent heat on/off). Brush tool Paint / Heat /
Cool (H and C toggle, number keys and the palette go back to Paint) with a
rate in °C per second and an orange / cyan outline. Reactions tab: pick a
rule, switch it off, edit threshold, chance, heat and min height live, Save
to file / Revert to file. Materials tab: conductivity, heat capacity, heat
source. Render tab: "Flash cells that just reacted". Overlay: reactions per
second with the busiest two, water total, clamped temperatures. Temperature
legend now goes to 2000 °C.

**Edge cases handled** (headless tests, ASan/UBSan): energy conserved in a
packed box and no overshoot; the fastest settings stay stable; a NaN
temperature is reset to ambient before it spreads and counted in the
overlay; values are clamped to [-273.15, 100000]; hysteresis (stone between
900 and 1200 stays stone, and a load warning when a change-back threshold
isn't below the change, or the latent heat pushes the product back over it);
one conversion per particle per tick (hot snow → water, vapour only on the
next tick), also across removals; emits never overwrite a cell and keep the
cloud instead; a lava pool cools to stone and then stops reacting; broken or
unknown rules are skipped with a warning.

**Notes**
- The rule syntax is `"above": 100` / `"below": 0` instead of the
  `"when": "temp > 100"` strings sketched above: no expression parser, and
  the file is checked for hysteresis on load.
- `inBand` became `minHeight` (cells above the ground) on the condense rule,
  so vapour doesn't condense straight back over boiling water.
- Moisture: one cloud particle holds exactly one particle of water. An emit
  spawns the rain/snow below the cloud and the cloud is used up, so no
  moisture field was added to `Particle` (still 40 bytes).
- Latent heat (the checkbox) applies to threshold rules. Contact rules
  always apply their `heat`, because without it Lava + Water would make
  stone at 1400 °C that melts again on the next tick.
- Glass is a dead end on purpose: nothing melts it back in this version.
- Lava now spawns at 1400 °C (it was 1200), or it could never melt stone at
  1200 °C.
- Vapour takes ~40 s to cool enough to condense with the default air
  conductivity; raise it (Heat tab) for a faster cycle.

## M4: Barnes–Hut gravity (CPU, correct) ✅

**Done**
- [x] `GravityField` (`classes/game/GravityField.*`): a flat quadtree (nodes
      in one `std::vector` with child indices) rebuilt every tick. The root
      is a power-of-two square snapped to the block grid, so the tree keeps
      its shape while nothing grows; positions are relative to its centre.
- [x] The tree is built over 4×4-cell **blocks** of mass, not particles:
      subdivision stops at the block size, and masses landing in the same
      smallest leaf merge. Blocks are summed only in awake chunks; sleeping
      chunks keep their cached blocks (the "static solids" mass cache).
- [x] θ walk with an explicit stack, Barnes' offset criterion (a node whose
      centre of mass sits off its middle must be further away) and softening
      ε. Returns acceleration **and** potential φ. Against the direct sum:
      θ 0.1 → 0.03% mean force error, θ 0.6 (default) → 1.4% mean, 6%
      worst, φ within 1%.
- [x] The field is evaluated at every block centre of the awake chunks, in
      parallel with OpenMP (`WorldGravity.cpp`); sleeping chunks refresh on
      a staggered round-robin every 30 ticks. A particle reads its field by
      bilinear interpolation between the four nearest block centres (the
      tree is walked directly where no block has a field yet).
- [x] Modes: uniform (unchanged fast path, global "down"), n-body, both, and
      point attractors (right click) that work in any mode.
- [x] Per-particle gravity rounded to 8 directions with hysteresis
      (22.5° + 7.5°, the last direction is kept in 3 spare `state` bits).
      Under `gMin` a particle has no "down" and floats.
- [x] Gas bands and the ambient lapse use φ: height = (φ − φ_surface) /
      √(g · g_surface), where φ_surface is the 99th percentile of φ over the
      blocks with solids or liquids and g_surface the mean pull over the
      outermost 5%. That is the exact radial distance around a point mass
      and the plain height under uniform gravity, so the atmosphere wraps
      around whatever mass there is.
- [x] Chunks are scanned deepest-φ first, each from its own downstream side.

**UI/UX**: Gravity tab: N-body toggle, G, θ, softening, gas mass, minimum
pull, mass of new attractors. Right click (a right drag still pans) opens
Place / Remove attractor here / Remove all. Render tab: quadtree, centres of
mass, field arrows (red where the pull is below the minimum), height
contours (every 16 cells) with each banded gas's band shaded. Status bar: g
and height under the mouse. Overlay: gravity mode, tree nodes, field
samples, gravity ms, attractors. The Planet preset reminds you to turn on
n-body.

**Edge cases handled** (headless tests, ASan/UBSan): softening keeps the
pull finite at a mass; a loose ring falls onto a planet and piles around the
core, which settles (mean speed 0, nothing stepping, no jitter); vapour forms
a shell all the way round at its band height (37.6 cells, 34.7 expected);
gas between two planets settles (mean speed 0.4 cells/s); an attractor in an
empty world gathers sand around it; zero pull leaves particles where they
are; same seed, same world with the parallel field evaluation.

**Notes**
- Gas gravitational mass is a setting, zero by default.
- The integrator is semi-implicit Euler with the existing speed cap; no
  leapfrog option was needed for stability so far.
- Cost on the default 640×360 Planet preset (40k particles, 4 threads):
  1.5 ms of gravity per tick while it settles, 0.5 ms once settled.
- Gravity is only read where a block has a field. A particle that flies
  into an empty chunk walks the tree once per tick until that chunk gets a
  field on the next tick.

## M5: GPU path ✅ (first part; the "later" items stay open)

**Done**
- [x] `GpuGravity` (`classes/game/GpuGravity.*`): the flat tree, the block
      centres and the attractors go up as std430 SSBOs, a compute shader
      walks the tree with the same opening rule and float formulas as the
      CPU, and only the samples (acceleration, φ) come back. It plugs into
      `World` through `FieldEvaluator`, so `World` never sees GL. Against
      the CPU walk: 0.002% of the RMS pull, φ within 0.00003%.
- [x] Chunk textures are only rebuilt for dirty chunks (since M1). Writing
      them from compute waits until the CA itself runs on the GPU.
- [x] `make bench`: CPU vs GPU at 10k / 100k / 1M particles, table in the
      README.
- [x] Tracy (`make PROFILE=1`, pinned to `TRACY_TAG`, fetched into the
      git-ignored `lib/tracy`): zones for every tick phase, the gravity
      steps, the GPU dispatch, texture uploads and the frame; plots of
      particles and stepped particles. Without Tracy the overlay shows the
      milliseconds of each phase.
- [x] `make gputest`: the GPU checks run headless through a surfaceless EGL
      context, no window.

**UI/UX**: Debug tab: "Compute: Auto / CPU / GPU" switches live (Auto uses
the GPU from 2048 field samples, where the dispatch and readback pay off),
"Compare CPU and GPU every tick". The overlay shows the path, the samples
and their milliseconds, why it isn't the GPU (chosen, under the Auto
threshold, no compute, shader error, SSBO limit, failure), the compare
difference, and a per-phase tick breakdown.

**Edge cases handled**: no compute support (CPU, said in the overlay and a
notification with the shader or loader error); buffers above the driver's
SSBO limit (CPU with the reason; tested by lowering the limit); CPU and GPU
drifting apart (compare mode reports the largest difference relative to the
RMS pull); buffers only grow, so the shader gets its counts as uniforms (an
empty tree once walked the previous tick's nodes through `.length()`).

**Notes**
- The readback is one blocking `glGetBufferSubData` per tick, but only of
  the samples (16 bytes each, ~1 MB at 1M particles). Double-buffered
  results with fences would hide it; not needed at these sizes.
- Over the SSBO limit the GPU path is skipped, not split.
- From the benchmark, what is left on the CPU at 1M particles: the
  falling-sand scan (single-threaded) dominates the tick, then mass
  aggregation and the tree build.

**Later** (done after M6, except the GPU falling-sand step)
- [x] Multithreaded scan: chunks in four checkerboard passes; chunks of one
      pass are two apart and a particle writes at most `W = max speed + max
      fluidity + 4` cells from itself, so with `2W ≤ chunk size` they run in
      parallel. Each chunk has its own random stream seeded by (seed, tick,
      chunk), removals wait for the end of the pass, a liquid's look-ahead
      past `W` reads a start-of-tick occupancy snapshot, and Infinite worlds
      create the chunks around awake ones before the passes. The pass
      structure is the same for any thread count, so **the result is
      identical with 1 or N threads** (tested in Fixed, Infinite and n-body
      worlds, and saved worlds still replay exactly). 479 → 207 ms per tick
      at 1M particles on 4 threads. "Simulation threads" in the Time tab.
- [x] Heat diffusion multithreaded in gather form (each particle sums the
      flow from its four sides; j's share is exactly −i's, so energy is
      still conserved and the thread count doesn't matter): 56 → 23 ms at
      1M particles.
- [x] The tree built on the GPU (`GpuTree`, LBVH after Karras 2012): Morton
      codes, a 4-pass radix sort, Karras hierarchy, bottom-up centres of mass
      with atomic counters, and a binary-tree walk with the same opening
      rule on tight boxes. As accurate as the CPU quadtree (θ 0.6: 1.6% /
      4.7% mean / worst force error vs 1.9% / 5.9%), 70k masses in ~3 ms.
      Used on the GPU path from 16k masses; the CPU tree is then only built
      for compare mode, the tree overlays or a fallback.
- [x] Heat diffusion as a compute shader (`GpuHeat`): the chunk grids and
      the codes of the cells just outside each chunk go up, substeps run as
      ping-pong dispatches, only temperatures come back. Matches the CPU
      pass to 0.00006 °C per tick. **Slower than the multithreaded CPU pass
      at every size** (packing and copying cost more than they save), so Auto
      keeps heat on the CPU.
- [ ] The falling-sand step itself on the GPU (Margolus passes, every
      material rule in GLSL, chunk textures written from compute). Not done:
      it would mean a second implementation of every rule that behaves
      differently and gives up same-seed determinism on that path, and
      the heat experiment shows the per-tick copies would eat much of the
      gain unless the whole simulation state lived on the GPU.

**Also after M6**: air resistance (Gravity tab): quadratic drag over
density, so the terminal speed grows with √density and lava outfalls sand,
sand outfalls snow; 0 is a vacuum where everything falls alike (tested).

## M6: Tools, persistence and polish ✅

**Done**
- [x] Save / load the world (`WorldIO.cpp`): a binary `.gsnd` file with the
      physics settings (time, world, gravity, air, heat), the material names,
      the tick, parity and random state, attractors, every chunk's sleep
      counters and the raw particle pool, closed by an FNV-1a checksum.
      Materials are matched by name, so a reordered `materials.json` still
      loads; unknown materials are skipped and named. A uniform-gravity world
      replays **exactly** after a load (tested: 300 more ticks, same hash
      and temperatures). Pause menu "Save world" (to `saves/`), quick save /
      load (F5 / F9), main menu "Load world" (the newest file in `saves/`),
      and dropping a `.gsnd` file on the window loads it.
- [x] Chunks are now walked in a fixed order (row, then column) wherever the
      order changes a result (scan ties, heat, gravity masses, surface), so a
      world doesn't depend on the hash map's insertion history.
- [x] Undo for brush strokes (Ctrl+Z): the first time a stroke paints,
      erases or heats in a chunk, the chunk's particles are copied; undo
      clears those chunks and puts the copies back. Up to 32 strokes or 4M
      saved particles.
- [x] Scenario presets: Hourglass (glass cones, sand through a two-cell
      neck), Volcano (stone cone, lava chamber and vent, a lake), Rain
      (ground, pond, a cloud layer at the cloud band), Planet (now with an
      ocean ring). Starting one sets the gravity it needs (n-body for
      Planet, uniform for the others) and says so.
- [x] Inspector: the Inspect tool (I) picks a particle; a panel shows its
      material, cell, velocity, temperature, sleep, gravity and height, with
      graphs of its temperature and speed over the last 600 ticks. F makes
      the camera follow it. The world keeps the tracked index through
      swap-removals.
- [x] Shortcut help (F1), generated from the keymap. Every keyboard shortcut
      is an action in `settings.json` under `"keys"` (`"undo": "CTRL+Z"`,
      CTRL / ALT / SHIFT modifiers); bad entries keep their default with a
      warning.

**Edge cases handled** (headless tests, ASan/UBSan): damaged (flipped
byte), truncated, foreign and missing files are refused with a reason;
particles that don't fit (outside
a Fixed world, cell taken, chunk or particle limit) are counted and reported;
a saved world carries no viewer preferences (render, brush, debug, keys
stay); an empty stroke isn't an undo step; undo restores the exact cells
(position, material, shade, temperature); a removed tracked particle is let
go; every preset builds and runs in Fixed and Infinite worlds; the
hourglass holds its sand.

**Notes**
- N-body worlds re-evaluate their cached block fields after a load, so they
  match the saved run closely but not to the last bit.
- Undo is per chunk while the simulation keeps running: particles that fell
  out of a stroke's chunks since the stroke stay where they are.
- The number keys (materials) and the mouse are not remappable; the arrow
  keys and +/- always pan and zoom besides the mapped keys.
- A file with another format version is refused by `readFile` (not covered
  by a test yet).
- The world file stores particles as they are in memory (40-byte struct,
  little-endian), like the GPU upload; a layout change needs a new version.

---

## Decisions

- World mode: both. Fixed or Infinite is chosen in the main menu when you
  create a world.
- Gas gravitational mass: a setting, zero by default.
