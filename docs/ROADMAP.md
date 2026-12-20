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
      gain unless the whole simulation state lived on the GPU. Moved to M16.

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

# Part 2: moving bodies, gases and liquids

M7 gives every simulation its own Auto / CPU / GPU switch. M8 fixes n-body
worlds, where bodies never pull together. M9 measures how gases and liquids
behave now. M10–M12 give liquid and gas particles short-range forces from
their neighbours on the grid (repulsion up close, a weak attraction), with
pressure for liquids. M13 moves those passes to the GPU, and M14 adds the
UI, files and docs.

### Approach: neighbour forces on the grid particles

There is one pool of particles and the grid stays the authority (one
particle per cell). What changes is how a liquid or gas particle decides to
move. Today it follows fixed rules (down, diagonal, sideways). Instead, its
velocity comes from the forces of its neighbours within a few cells:
a repulsion up close and a weak attraction a little further out. Both are
plain per-material properties (`repulsion`, `cohesion`, `range` in
`materials.json`), plus a small optional table for pairs that don't follow
the default, such as oil and water not mixing. The existing
`travel` moves it along that velocity cell by cell and collides it with
whatever is in the way. That gives:

- The close-range repulsion pushes particles out of crowded spots, like
  molecules that are too close. Liquid then behaves as if it can't be
  squeezed: a deep column pushes sideways and up, pools level and U-tubes
  balance. That is the pressure.
- A weak attraction past the core keeps neighbours moving together. That is
  the viscosity and cohesion (streams stay together, drops hold, a surface
  forms). Water: short range and weak. Lava: longer and stronger.
- Gas: repulsion only, plus a random kick that grows with temperature. Gas
  fills its container, leaks out of gaps, mixes, and hot gas expands.
- Between two different materials the default attraction is the weaker of
  their two `cohesion` values. A `mix` table lists only the exceptions: a
  value from 0 (don't mix: no attraction, a little extra repulsion where
  they meet, no gas swaps) to 1 (mix freely). Oil and water get 0, so they
  separate into layers instead of blending at the boundary. Which one ends
  up on top is still decided by the density swap.

Noita (GDC 2019, "Exploring the Tech and Design of Noita") keeps its
liquids on the grid and gives thrown pixels a velocity until they land.
GravitySand doesn't need that extra step: every particle here already has a
float velocity and a sub-cell offset, so a splash or a jet is just a
particle with speed. The forces give the liquid a behaviour Noita's rules
don't have.

**What ParticleLifeCpp gives: the way the computation is organised.**
Particle Life is fast because nothing reaches far: a particle only feels
the ones within a short range. So it never compares every pair. On the CPU
it puts particles into hashed cells and each particle reads only the few
cells around it. On the GPU the same short-range kernel runs as a compute
shader, one thread per particle. Liquids and gases here are built the same
way:
- Every liquid and gas pass reads only a small window around a cell: the
  forces (cohesion, viscosity, gas repulsion), and each relaxation step of
  the pressure, which reads 4 neighbours. Pressure reaches far by being
  passed from neighbour to neighbour over iterations and ticks, not by
  long-range reads.
- CPU: the world's chunks are already a hash map from chunk coordinate to
  a cell array, so the neighbour lookup is the hashed cells themselves (no
  separate `SpatialGrid`). Chunks run in parallel, and the result doesn't
  depend on the thread count.
- GPU: the same kernels as compute shaders. The awake chunks are packed
  with a one-cell border (as `GpuHeat` does), plus a table from chunk
  coordinate to slot, so a thread finds its neighbour chunk without the CPU.
- Code reused from ParticleLifeCpp: the neighbour-sum loop (distance
  clamps, SoA + `omp simd`) and the GPU scaffolding (`GpuSimulation` /
  `GpuShaders`: buffers, dispatch, CPU fallback). Its attraction-table
  logic (`AttractionMatrix`, `AttractionPattern`) is not used: the `mix`
  table only holds a few exceptions to the default rule and doesn't drive
  the motion.

### What is wrong today (read from the code)

N-body bodies don't attract each other:
1. `World::travel` sets any velocity component below `_restSpeed`
   (0.01 cells/s) to zero every tick (`World.cpp:372`). A distant pull
   under ~0.6 cells/s² (0.01 × 60 ticks/s) adds less than that per tick, so
   the velocity never builds up.
2. A settled particle sleeps (`still >= sleepTicks` is skipped by the scan,
   `World.cpp:823`), and so does its chunk. The slow change in the far pull
   never wakes either.
3. Rigid solids (Stone, Glass, Ice) return before gravity
   (`Solid::step`), so a stone planet can never move.
4. Even if every grain were awake, the CA can't move a body as one piece.
   Each grain's pull is dominated by its own body's gravity, and the far
   pull is a small bias on top. Grains on the trailing side are blocked by
   the grains in front of them, so at best the body creeps and smears.
5. `despawnFar` (Infinite worlds) deletes particles far from the overall
   centre of mass, so a body far from the rest can be deleted.

Gases:
- Their motion is fixed rules: a spring toward the band, then slide or
  spread when blocked, with an occasional sideways `drift`. Plumes rise in
  straight columns and gas forms flat sheets.
- A sealed box ends up packed against the ceiling (the M2 test expects
  that). A real gas fills the box, thinning with height.
- Two gases of equal density never swap, so they never mix. Temperature has
  no effect: hot gas doesn't rise faster or expand.

Liquids:
- No momentum: sideways spreading uses `tryMove`, not velocity. Waterfalls
  drop straight down, nothing splashes, and a jet doesn't arc.
- No pressure: liquid only moves into free cells on its own row, so a
  U-tube doesn't level its two arms (M9 measures it).
- Viscosity is `fluidity` and `friction` together. Nothing holds liquid
  together, so a drop in the air is a single cell.

## M7: A compute switch per simulation ✅

**Done**
- [x] `Settings::ComputeModes` (section `compute`): one Auto / CPU / GPU
      choice each for the gravity field, the gravity tree build, heat, the
      falling-sand scan and reactions, and a compare toggle each for gravity
      and heat. `World` copies them in `contextFor()` every tick
      (`_computeModes`), and each pass reads only its own switch.
- [x] The tree switch on its own: the GPU tree (LBVH) is only walked by the
      GPU field, so with the field on the CPU the tree is built on the CPU
      and says so. A GPU field can walk a CPU-built tree.
- [x] `ComputeStatus` has a reason for every simulation: `reason` (field),
      `treeReason`, `heatReason`, `scanReason`, `reactionsReason`. The scan
      and reactions have no GPU path yet: Auto says "CPU (auto: no GPU path
      yet)", picking GPU says "CPU (no GPU path yet)".
- [x] Auto thresholds stay per simulation: the field from 2048 samples, the
      GPU tree from 16k masses, heat always on the CPU (GPU heat is slower at
      every size, see the README).
- [x] Migration: an old `settings.json` with `debug.compute` /
      `debug.compareCompute` sets the field, tree and heat switches and both
      compare toggles, without warnings; the next save writes only the new
      form. A file that already has a `compute` section ignores the old keys.

**UI/UX**: new Compute tab (between Brush and Debug); the Debug tab keeps
only the overlay and status bar toggles. The overlay shows whether GPU
compute is available, then one line per simulation: gravity field (path,
samples, ms, compare difference), gravity tree (n-body only), heat (path,
particles, ms, compare difference), scan (path, ms), reactions (path, ms).
Changing a compute switch doesn't wake the world (it's not physics).

**Edge cases handled** (tests): the old key migrates once and never
overrides a new section; compute settings stay out of world files and
world-only loads; on the CPU, every combination of switches gives the same
world, bit for bit (`make test`); with the GPU (`make gputest`), GPU field
with CPU tree, CPU field with GPU heat, and GPU gravity with CPU heat each
run the chosen paths and report them.

**Notes**
- Liquids, gases and body motion get their rows in the milestones that add
  them (M8, M11, M12), so the tab never shows a switch that does nothing.
- The scan and reactions switches only report for now; they become real
  when a GPU path exists.

## M8: N-body bodies attract each other ✅

**Done**
- [x] Bodies (`classes/game/WorldBodies.cpp`): every `bodyInterval` ticks
      (default 10) the solids and liquids are grouped into connected lumps,
      cell by cell, with cells up to 2 apart counting as connected. Lumps of
      at least `bodyMinCells` (default 50) become bodies; smaller ones (dust,
      drops, a falling stream) stay loose and move as before. A particle's
      body is `Particle::body` (1 + index, 0 = loose), in what used to be
      padding, so `Particle` is still 40 bytes.
- [x] A body's velocity comes only from the other bodies' centres of mass
      and the attractors (direct sum, same softening as the tree, each pair
      summed once both ways, so momentum is exact). Two bodies that reach
      into each other (centres closer than the sum of their extents: a ring
      around a planet, lumps touching) skip the pair, and their grains feel
      each other through the field instead.
- [x] `localGravity` takes the body's acceleration off its grains, so the
      falling-sand rules only see the body's own gravity. Particle
      velocities inside a body are relative to the body.
- [x] Motion: semi-implicit Euler on the body's velocity; when the carried
      movement reaches a cell, the whole body shifts one cell. The shift
      keeps `still` (sleeping grains stay asleep), marks the chunks changed
      so their block masses are summed again, and moves gas and loose
      particles in the way to the cells the body leaves on the same row or
      column. Off a Void edge, grains are removed.
- [x] The body's position is integrated from its velocity, not measured from
      its particles: water sloshing inside a planet moved the measured centre
      and drained the orbit (13% of its energy in 15 s). A relabel moves the
      position only by the change in members.
- [x] Relabelling carries momentum over: a new body takes the momentum of
      everything it is made of (old bodies, their grains' own motion in
      them, loose particles), and the identity (carried movement, position)
      of the old body that gave it the most mass. Every member's velocity is
      re-expressed in the new frame; the ones that change by more than an
      impact's worth wake.
- [x] Fusing keeps inertia: whatever a body's grain gains or loses in the
      scan (landing, crumbling, friction, its body's own gravity) goes to its
      body right after the scan (`_bodyLoss`, fixed-point atomics, so the
      result doesn't depend on the thread count). A moon hitting a planet
      keeps the total momentum exactly, every tick, for sand and for rigid
      stone (stone used to gain 95% from grains stuck with their old speed).
      `impact` takes its kicks off the body again, so a wall or the other
      body really absorbs them.
- [x] Contact: another body in the way is a perfectly inelastic collision
      (both take the common velocity, each body's particles get what it
      lost, so the impact crumbles through the falling-sand rules; the next
      labelling merges them). A wall stops the body the same way.
- [x] Loose grains: a speed under `_restSpeed` is only zeroed for a particle
      that touches something, so a grain alone in space builds up speed from
      a weak pull.
- [x] Rigid solids join bodies like everything else.
- [x] `despawnFar` measures from the nearest body's centre.
- [x] Off when n-body is off, when "Bodies pull each other as a whole" is
      off, or when uniform gravity is on; turning it off hands each particle
      its body's velocity.

**UI/UX**: Gravity tab: "Bodies pull each other as a whole", "Find bodies
every (ticks)", "Smallest body (cells)". Compute tab: "Body motion" row (CPU
only). Render tab: "Colour by: Body" (a colour per body, loose particles
dark) and "Gravity: bodies" (extent ring, centre, velocity arrow). Overlay:
bodies, largest body, reason and ms, and a bodies column in the tick
breakdown. Inspector: the particle's body and its velocity, or "Loose".
New preset "Binary": two planets put on a circular orbit by the first
labelling (it turns n-body and body motion on).

**Edge cases handled** (headless tests, ASan/UBSan): two sand disks close
their gap in the analytic free-fall time (17.32 s vs 17.25 s) and the total
centre of mass moves 0.02 cells; a lone body moves 0.007 cells in 2000
ticks; a rigid stone planet and a sand moon pull together (8.28 s vs 8.23
s); a moon on a circular orbit keeps its distance within 2% and its angular
momentum exactly over 217°; the Binary preset (with oceans) keeps its
distance within 0.3% over 15 s; 1 and 4 threads give the same world; body
motion off keeps the old behaviour; the M4 planet test (a loose ring falling
onto the core) still settles; the two-planet saddle test runs with body
motion off, since it tests the gas.

**Notes**
- Labelling is cell by cell, not at block resolution as planned: blocks
  merged lumps that were up to 7 cells apart.
- Gases are never part of a body. An atmosphere around a moving planet
  doesn't start with the planet's velocity; it is pulled along by the
  field.
- Body velocities are not in world files yet (M14): after a load, bodies
  start from rest.
- In a Wrap world a body crossing the edge has a split centre of mass.

## M8.5: Performance (postponed; solids 64 → 20 ms, planet + vapour 106 → 47 ms, gas 29 → 18 ms at ~400k)

Goal: n-body worlds with many particles (solids, liquids and gases) run at
60 fps on the dev machine (4 cores, RTX 3050) before M9 adds more work per
particle.

Full report with charts: `docs/profiles/2026-12-19-tick-profile.html`.

Measured 2026-12-19 (headless, 4 threads, ms per tick averaged over 50
ticks after 10 warm-up ticks; callgrind single-threaded at 44–52k
particles, as a share of `World::step`). Three scenes: **solids** (stone
planet, sand moon, water drop), **mixed** (stone planet, water-vapour
cloud, sand moon), **gas** (two vapour clouds, no bodies).

| Scene, particles | total | gravity | bodies | scan | heat |
|---|---|---|---|---|---|
| solids 396k | 64.2 | 15.9 | 30.8 | 13.8 | 3.6 |
| mixed 435k | 105.9 | 15.5 | 18.2 | 59.0 | 13.1 |
| gas 464k | 28.9 | 7.1 | 2.9 | 6.3 | 12.5 |

Where the instructions go (inclusive share of a tick):
- Field evaluation (`evaluateFields` → `GravityField::at`): 34% solids,
  12% mixed. Every awake chunk re-evaluates all its blocks every tick, and
  a moving body keeps all its chunks awake.
- Per-particle gravity (`applyGravity` → `sampleField`, `gravityFrom`,
  `chooseDown`): 13% solids, 20% mixed, 21% gas. Four hashed chunk lookups,
  a bilinear blend, `hypot`, `sqrt` and often `atan2` per particle per tick.
- Body labelling (`labelBodies`): 13% solids though it runs every 10 ticks;
  24 neighbours per particle, each through `edges()` and `findChunk`.
  `gatherBodies` walks every particle every tick (3–4%).
- Heat (`diffuseHeat`): 13% solids, 12% mixed, 38% gas.
- Gas movement (`Gas::step` → `tryMove`, `place`/`unplace`, `wakeAround`):
  39% mixed. Gases never sleep, and every move wakes 9 cells through 9
  chunk lookups.
- Block masses (`aggregateMass`): 9% gas, summed again every tick for
  awake chunks.

Tasks
- [x] Tooling: `make scenes` runs the three scenes at four sizes (ms per
      tick by phase, plus the worst tick, which shows labelling hitches);
      `make profile` runs them under callgrind and prints the top
      functions. Optional, still open: build `tracy-capture` for timelines
      of the threaded phases.
- [x] Field (part): awake chunks refresh every 3 ticks on a stagger (was
      every tick); `aggregateMass` reads a per-material table and runs over
      chunks in parallel; the tree walk uses `sqrt` instead of `hypotf`.
- [ ] Field, rest: refresh only when block masses changed by more than a
      threshold; move a body's cached field with it. Moved to M16.
- [x] Per-particle gravity (part): sectors and the hysteresis without
      `atan2`; `sampleField` does one chunk lookup when its 4 blocks share a
      chunk.
- [ ] Per-particle gravity, rest: store each block's finished pull so a
      particle skips `gravityFrom`; pass the chunk from the scan. Moved to
      M16.
- [x] Bodies (part): labelling is a parallel flood fill per chunk, then a
      parallel border pass and a union-find (same body order as before);
      `gatherBodies` sums 64 fixed slices in parallel.
- [x] Bodies, rest: every step of labelling is parallel (old-body sums
      and body sums over fixed slices, numbering from per-chunk piece
      lists without atomics, one parallel re-framing pass): ~60 -> ~21 ms
      per labelling at 400k. `gatherBodies` only runs after labelling or
      when particle indices or materials changed (a layout counter).
- [ ] Bodies, later: skip relabelling when nothing changed. Moved to M16.
- [x] Heat (part): exchange coefficients per material pair from a table.
      A vapour cloud keeps heat awake legitimately: it spawns hot and
      cools through the air at its edges, and gas chunks never sleep.
- [x] Heat, rest: an awake chunk with no heat activity is checked every
      4 ticks instead of every tick (energy still exact; lava+water test:
      vapour 120 -> 117). Little gain in the scenes, whose vapour really
      is cooling; it helps where sand moves at one temperature.
- [x] Gases (part): `wakeAround` reads its 9 cells from one chunk away
      from chunk borders; `edges()` returns at once inside the world.
- [x] Gases, rest: `displace` returns at once for the same material
      (scan 32.9 -> 31.9 ms in the mixed scene). Measured a settled
      atmosphere (stone planet r=120 with a vapour shell, 71k particles,
      ticks 900–1000): 4.3 ms per tick, only ~7.7k of 25k gas particles
      still stepped, so settled gas already sleeps enough. A cloud in
      motion (the mixed scene) is real work; M12's forces are the way to
      make it cheaper.
- [x] Surface level: `findSurfacePotential` (sorting every ground block)
      runs every 10 ticks instead of every tick; height tests identical.
      Gravity phase 8.7 -> 5.8 ms (solids).
- [x] Tree build: the CPU quadtree is built top-down by partitioning
      the masses into quadrants (was one insertion per mass from the
      root); same shape, node layout and Barnes-Hut errors. Gravity phase
      5.9 -> 5.2 ms (solids).
- [x] Drawing: chunk textures are slots in 2048x2048 atlases (1024
      chunks each) drawn grouped by atlas, so a world that fits one atlas
      is one batch instead of one draw call per chunk; dirty chunks are
      coloured in parallel and uploaded with `UpdateTextureRec`. Not
      measurable headlessly (raylib needs a window): check with
      `make run`, zoomed out on a big world, for seams between chunks.
- [x] Frame pacing: `SimClock` stopped catching up only at
      `maxStepsPerFrame` (8), so a world slower than real time spiralled
      to a few fps (8 slow ticks per frame). Catching up now stops after
      one tick period of real time per frame (at least one tick); the
      world runs in slow motion, the HUD shows "behind".
- [ ] Block masses: update them on `place` / `unplace` instead of summing
      awake chunks every tick. Moved to M16.
- [x] Memory order: every 120 ticks (16k+ particles) the particle array
      is sorted into chunk and cell order, in parallel. Over 400 ticks at
      ~180k: gas 13.3 -> 11.9 ms, planet + vapour 26.9 -> 25.2, solids
      unchanged.
- Tried and dropped (no measurable gain): skipping rigid solids in the
  scan (they sit in sleeping chunks).
- [x] Each change so far keeps `make test` (thread determinism included),
      `make gputest` (both shader paths) and the momentum tests green.
      Auto now runs the GPU field on 619 of 900 ticks in the GPU world
      test (was 900): staggered refresh leaves some ticks under the
      2048-sample threshold, where the CPU is cheaper.

Progress (400k particles, 4 threads, ms per tick, best of 3 runs of 60
ticks; worst = slowest tick):

| Scene | baseline | now | gravity | bodies | scan | heat | worst |
|---|---|---|---|---|---|---|---|
| solids 396k | 64.2 | 20.2 | 15.9 → 5.2 | 30.8 → 3.4 | 13.8 → 9.5 | 3.6 → 2.0 | 115 → 50 |
| mixed 435k | 105.9 | 46.9 | 15.5 → 4.4 | 18.2 → 2.2 | 59.0 → 32.7 | 13.1 → 7.5 | 68 |
| gas 464k | 28.9 | 17.9 | 7.1 → 2.7 | 2.9 → 1.3 | 6.3 → 5.5 | 12.5 → 8.3 | 34 |

What is left is spread thin: the mixed scene's scan is a vapour cloud
falling onto a planet, its cost split over `displace`, `resolve`,
`wakeAround`, `sampleField` and `travel` (5–10% each). Fewer gas steps
(settled gas sleeping, or M12's forces) is the way down from here; heat in
the gas scene is real cooling at ~80 ns per particle, bound by memory.

**Targets** (400k particles, 4 threads): solids ≤ 16 ms per tick, mixed
≤ 25 ms, gas ≤ 10 ms.

## M9: Baseline scenarios ✅

Goal: numbers for how gases and liquids behave now, so M10–M12 can show what
changed. Nothing here changes the simulation; it measures it.

Where it goes
- `tests/scenarios.cpp`, built and run by `make scenarios` (same sources
  as `make scenes`, no GPU). `./scenarios` runs all of them;
  `./scenarios <name>` runs one. Each prints a line per sample,
  `<scenario> t=<s> <metric>=<value> ...`, then the ms per tick.
- Only invariants are checked (no particle lost or doubled, grid
  consistent): the numbers are recorded, not judged. M10–M12 add their
  checks against these.
- Fixed worlds with Wall edges, 60 ticks/s, the default seed, uniform
  gravity down unless a scenario says otherwise, reactions off unless
  needed. Materials are the built-in defaults; the mixing scenario loads
  them plus a "Tracer" gas (Water vapour with another colour) from a file
  it writes, through `MaterialRegistry::load`.
- A `model` argument (`rules` now, `forces` from M10) runs the same setups
  under either fluid model, so the tables below get a second column.

Scenarios (setup → what is measured, at the listed times)
- [x] **Sealed box**: 64×48, 512 Water vapour cells as a block at the
      bottom. At 5, 20, 60 s: gas count in each 8-row band from the top,
      mean row, and the fraction of rows that hold any gas. Run with the
      atmosphere on and off. (Today it packs against the ceiling; the M2
      test expects that.)
- [x] **Leak through a gap**: a 64×48 stone chamber full of vapour inside
      a 128×128 world, with one 1-cell hole in its ceiling. Time until 50%
      and 90% of the gas is outside the chamber (cap 120 s), and the
      count outside at 10, 30, 60 s.
- [x] **Mixing**: a 64×32 sealed box, Water vapour in the left half,
      Tracer in the right half, filling the middle 16 rows, atmosphere and
      gravity off (with gravity both pack into one full layer, and equal
      densities never swap). At 0, 5, 10, 20, 40 s: the share of Tracer in
      the left half (0 = apart, 0.5 = mixed).
- [x] **Steam plume**: 128×128, a stone floor 4 rows thick, water 20 rows
      deep on it, reactions on; the 16 floor cells in the middle get
      `addHeat` every tick. At 10, 20, 30 s: vapour and cloud count, the
      highest vapour row, and the plume's width (standard deviation of
      vapour x above the water).
- [x] **U-tube**: a stone U with two arms 8 cells wide and 64 tall,
      joined by a channel 8 tall at the bottom; water fills the left arm to
      48 cells and the channel. At 0, 5, 10, 20, 40, 60 s: water surface
      height in each arm and their difference. (No pressure today, so the
      arms are expected not to level.)
- [x] **Dam break**: 200×64, a water block 40 wide and 48 tall against the
      left wall, nothing holding it. At 0.5, 1, 2, 4 s: the front (the
      rightmost water cell in the floor row) and its speed in cells/s.
- [x] **Waterfall**: 160×96, a stone ledge 40 cells long at height 48,
      water spawned 4 cells from its end (x 32..35, where free) every tick
      for 10 s. At 2, 5, 10 s: the stream's reach at mid-height (mean x of
      water in rows 62..66 past the ledge's end, minus that end) and how
      much water got out. Spawning at the ledge's left end instead, the
      source stays blocked: surface water moves only toward a drop its row
      scan finds, and the scan stops at the first water cell
      (`Liquid::flowSideways`), so a ledge carries water single file, about
      one cell per (distance / fluidity + 1) ticks; cells boxed in at the
      wall fall asleep. M11 should replace this; a quick fix (scanning past
      liquid cells) would make level pools jitter and scans longer.
- [x] **Drop in mid-air**: a water disk of radius 10 at the top of a
      64×160 world. At 0.25, 0.5, 1 s: the number of 8-connected water
      clusters, the largest cluster's share of the water, and the disk's
      width.
- [x] **Lava meets water**: 160×64, lava 20 deep in the left half, water
      20 deep in the right half, nothing between them; reactions and heat
      on. At 2, 5, 10 s: stone formed, vapour formed, and how far the lava
      front has moved.
- [x] Record each scenario's numbers in a "Baseline (rules)" table here,
      plus `make scenarios`' ms per tick, so a slowdown from M10 shows too.

**Baseline (rules), 2026-12-19** (`make scenarios`; t in seconds):

| Scenario | Numbers | ms/tick |
|---|---|---|
| Sealed box, atmosphere | 8-row bands from the top at 60 s: 23, 346, 143, 0, 0, 0; mean row 13.0; gas in 27% of rows (settles in its band by 5 s) | 0.09 |
| Sealed box, no atmosphere | at 60 s: 512, 0, 0, 0, 0, 0; mean row 3.5; 17% of rows (packed at the ceiling) | 0.03 |
| Leak through a gap | outside at 10 / 30 / 60 s: 287 / 878 / 1775 of 2852; 50% out at 48.3 s, 90% at 86.8 s | 0.56 |
| Mixing | Tracer share on the left at 5 / 10 / 20 / 40 s: 0.066 / 0.119 / 0.180 / 0.223 (0.5 = mixed) | 0.12 |
| Steam plume | at 10 / 20 / 30 s: vapour 205 / 230 / 439, cloud 126 / 414 / 486, highest row 66 / 64 / 35, width sd 19.6 / 22.0 / 20.9 | 0.67 |
| U-tube | difference 48.0 cells at every sample to 60 s: the arms never level | 0.04 |
| Dam break | front at 0.5 / 1 / 2 / 4 s: 72 / 90 / 112 / 135 (speed 66 / 36 / 22 / 11.5 cells/s) | 0.47 |
| Waterfall | reach at 2 / 5 / 10 s: 1.3 / 2.8 / 3.3 cells (falls straight down); water out 48 / 113 / 226 (the source manages ~23 cells/s of 240) | 0.10 |
| Drop in mid-air | at 0.25 / 0.5 / 1 s: 23 / 32 / 39 clusters, largest 63% / 52% / 22%, width 38 / 44 / 51 (the disk was 20) | 0.12 |
| Lava meets water | at 2 / 5 / 10 s: stone 55 / 71 / 86, vapour 145 / 197 / 208, lava front +0 / +1 / −2 (lava doesn't advance) | 0.72 |

No particle was lost or doubled in any scenario (water total constant in
the plume). The numbers are deterministic (two runs identical); ms per
tick is from a quiet machine, 4 threads.
- [x] README: one line for `make scenarios`.

**Before starting** (from the M8.5 handoff): `make test SAN=1` passes on
the current code; the atlas renderer and the frame-pacing change still
need a look in a window (`make run`), which doesn't block M9.

## M10: Neighbour forces on the grid (core) ✅

Goal: liquid and gas particles get their velocity from short-range forces
between them and their neighbours. Still one particle per cell, same pool,
same `travel`.

Tasks
- [x] Force pass before `scanAll`, read-only over the grid:
      - For each awake liquid or gas particle, sum the forces from the
        occupied cells within radius R (setting, default 2: a 5×5 window).
        The distance uses cell plus sub-cell offset.
      - The result goes into a side array indexed like the pool, so
        `Particle` stays 40 bytes; swap-removes move its entry.
      - It runs in parallel over chunks and only reads the grid, so the
        thread count can't change the result.
- [x] Force law (the force-sum code adapted from ParticleLifeCpp):
      - Below 1 cell: repel with the material's `repulsion` (no overlap).
        For liquids, M11 turns this into the pressure solve, because on a
        grid the spacing can't change; gases keep it as a neighbour
        force.
      - From 1 cell to `range`: a weak attraction of strength `cohesion`,
        falling off with distance. Between two different materials, the
        smaller of the two `cohesion` values × their `mix` value (default 1).
        A pair with `mix` below 1 gets extra repulsion where they meet,
        scaled by (1 − mix). Gases have `cohesion` 0 unless set.
      - Solid cells, walls and Fixed-world edges only repel, so liquid is
        pushed off walls and floors.
      - Empty cells do nothing, so a surface particle feels its neighbours
        on one side only: pulled in (cohesion) and pushed out (spreading).
- [x] New keys per material in `materials.json`: `repulsion`, `cohesion`,
      `range`, read and range-checked like the others, with live sliders in
      the Materials tab.
- [x] `mix` exceptions: an optional sparse map per material,
      `"mix": {"Oil": 0}`, applied in both directions (if the two sides
      disagree, the smaller value wins, with a warning). Unknown names are
      skipped with a warning. A missing entry means 1. Stored as a small
      symmetric lookup built at load, so the force loop reads one byte per
      pair.
- [x] Moving: `Liquid::step` / `Gas::step` add the force to gravity in
      `travel`. When the cell ahead is taken, the existing rules run, but
      relative to the *force* direction rounded to 8 directions instead of
      gravity: try the two cells 45° off, then the two at 90°. The old
      rules are the case where the force is only gravity.
- [x] Setting "Fluid model: Rules / Forces" (Air or a new Fluids tab), so
      the old behaviour stays available and the old tests keep running.
- [x] Sleep: a particle whose net force and velocity stay under a
      threshold for `sleepTicks` sleeps as now; a neighbour change wakes it.
- [x] Debug render: force arrows per particle, and a "Colour by: Force"
      mode.
- [x] Tests: the thread count doesn't change the result (1 vs 4); force
      pass cost at 10k / 100k / 1M liquid particles in `make bench`; no
      particle is ever lost or doubled.

**Done (2026-12-19)**, built by three agents in parallel on a shared
scaffold (`30977fb`) plus the movement wiring:
- `WorldForces.cpp`: for an awake liquid or gas particle i (material a)
  and each neighbour j within the radius, r = |rel| with sub-cell
  offsets, u = rel / r. Fluid neighbour (b): below 1 cell
  −rep_a·(1 − r); from 1 to R_ab = min(range_a, range_b)
  +C_ab·(R_ab − r)/(R_ab − 1) with C_ab = min(coh_a, coh_b)·mix(a, b);
  with mix < 1 an extra −rep_a·(1 − mix)·(1 − r/R_ab). Solids, walls and
  Fixed edges: −rep_a·(1 − r) below 1 cell. Parallel over awake chunks,
  one thread per particle sum in a fixed order: identical with 1 and 4
  threads (test).
- Materials: `repulsion`, `cohesion`, `range` and the `mix` map are read,
  clamped, saved and have Materials-tab sliders. Defaults (gravity is 50
  cells/s²): Water 200 / 5 / 2, Lava 200 / 15 / 2, gases 100 / 0 / 2,
  solids none.
- Movement: the force joins the acceleration in `travel`; the rules'
  "down" is the direction of gravity × gravityScale + force
  (`World::applyForce`). Under forces a speed below 0.5 cells/s doesn't
  keep a particle awake, so settled water sleeps (0 of 512 stepped
  after 60 s, was 64).
- Render: "Colour by: Force" and force arrows (zoomed in). Not looked at
  in a window yet.

**Forces column** (`./scenarios forces`, same setups as M9's baseline):

| Scenario | Forces | Rules (M9) |
|---|---|---|
| Sealed box, atmosphere | 60 s: bands 36, 313, 162, 1; gas in 44% of rows | 27% |
| Sealed box, no atmosphere | 60 s: 396, 116, 0; 29% of rows | 512 at the ceiling, 17% |
| Leak through a gap | 50% out at 93.2 s, 90% not by 120 s | 48.3 s / 86.8 s |
| Mixing | Tracer left at 40 s: 0.342 | 0.223 |
| Steam plume | 30 s: vapour 403, cloud 515, highest row 38 | 439, 486, 35 |
| U-tube | difference 47.8 at 60 s | 48.0 (pressure is M11) |
| Dam break | front at 0.5 / 1 / 2 / 4 s: 51 / 63 / 75 / 96 | 72 / 90 / 112 / 135 |
| Waterfall | reach 3.0, water out 305 at 10 s | 3.3, 226 |
| Drop in mid-air | largest piece 97% / 87% / 68% at 0.25 / 0.5 / 1 s | 63% / 52% / 22% |
| Lava meets water | 10 s: stone 90, vapour 241, front −2 | 86, 208, −2 |

Cost: 0.06–1.6 ms per tick in these scenes against 0.03–0.75 for the
rules. The agent measured the force pass alone at 23 ms for 100k water
particles and 163 ms for 1M on 4 threads under heavy load. On an idle
machine (`./bench forces`, 2026-12-20):

| Water particles | 1 thread (ms) | 4 threads (ms) |
|---:|---:|---:|
| 10k | 3.7 | 1.7 |
| 100k | 37.6 | 10.9 |
| 1M | 380 | 106 |

**Known limits**
- Settled gas never sleeps under forces: all 512 cells of a settled box
  stay stepped at 60 s, moving at up to 8 cells/s. Cause (measured
  2026-12-20): the repulsion, not the random `drift` (repulsion 0: 0
  stepped; drift 0: still 512). Gas packed against the ceiling by its
  buoyancy and pushed back by walls and neighbours rocks inside its cells.
  Viscosity between gas neighbours (tried up to 0.6) slows it (4 cells/s)
  but doesn't stop it. Moved to M12 (gases on forces), whose model
  replaces this.
- Water spreads more slowly (dam break front 96 vs 135 at 4 s): the
  repulsion only acts within one cell, so it doesn't push a column
  sideways. Fixed by M11's pressure solve: 199 at 4 s.
- Removals during a tick didn't move a particle's force entry: fixed in
  M11, `eraseDead` carries `_forces` and `_pressured` along.


## M11: Liquids on forces ✅ (with known limits below)

Goal: water that can't be squeezed,
holds together, flows with viscosity, splashes, and levels.

**Pressure is the repulsion, on a grid.** The principle is the one from
M10: particles that get too close push each other apart, so liquid takes up
the same space however hard it is pushed. Off a grid (ParticleLifeCpp) that
works by itself: particles at the bottom of a pile get squeezed closer and
repel harder, so depth makes pressure. On the grid every cell holds one
particle at spacing 1, so the push can't grow with distance. A particle deep
in a pool would feel the same push as one at the top, and nothing would
carry the weight of the water above. So for liquids the repulsion is
computed as what it does: the pressure that stops any cell from being
crowded. That is incompressibility, the same rule grid fluid solvers use.

Each tick, for the liquid cells:
1. Each liquid particle has a velocity: its own, plus gravity and the M10
   forces (cohesion, viscosity).
2. Pressure solve: find the pressure p in each liquid cell so that, after
   the velocities are corrected by −∇p / ρ, as much liquid flows out of
   every cell as flows in. A free surface has p = 0; walls, solids and the
   world edge let nothing through. Jacobi iterations (the order doesn't
   matter, so threads can't change the result), starting from last tick's
   p (kept per cell in `Chunk`), only in awake chunks, and across chunk
   seams.
3. Each particle's velocity is corrected by −∇p / ρ and `travel` moves it,
   **in any direction, including up**. The fixed rules (diagonal, sideways)
   are left only to sort out a move into a cell that is taken.

**Speed.** Plain Jacobi moves information one cell per iteration, so a
200-cell-wide pool would need hundreds of iterations per tick. What keeps it
fast:
- **Multigrid.** Each iteration works on three levels: cells, 4×4 blocks
  (the same blocks as the gravity masses) and chunks. A V-cycle needs a
  handful of iterations whatever the pool size, because a change crosses a
  chunk in one coarse step.
- **Warm start.** p barely changes from one tick to the next, so last
  tick's p is almost the answer. Most ticks need one or two V-cycles. Stop
  as soon as the leftover imbalance is under a tolerance, with a cap per
  tick.
- **Only moving liquid.** Sleeping liquid isn't solved; its p stays fixed
  and acts as the boundary for the awake part next to it. A still ocean
  costs nothing, and a splash into it solves only the chunks it woke.
- **Red-black order** instead of plain Jacobi: half the cells, then the
  other half. It converges about twice as fast, is still parallel, and
  still doesn't depend on the thread count.
- **Plain arrays:** one float per cell in each chunk, the same layout as
  the cells, so the loops vectorise like the heat pass. On the GPU (M13)
  it is the same kind of pass as `GpuHeat`.
- **Budget:** the pressure step at most ~2 ms per tick with 100k awake
  liquid cells on 4 threads, and the bench gets a row for it at 10k / 100k
  / 1M. If it misses the budget, solve every other tick (warm start keeps
  that stable) before cutting anything else.

No special cases are needed for these, because pressure reaches through
all the connected liquid at once:
- Liquid sitting still gets exactly the depth pressure (ρ · g · depth).
- A column pushes sideways at its foot and spreads into a pool.
- In a U-tube or a pair of connected vessels, the high side pushes the low
  side up until the two are level.
- A hole in a tank wall spurts.
- Water pushed into a closed pipe comes out the other end.

Tasks
- [x] Velocity per liquid particle with gravity and the M10 forces, before
      the solve.
- [x] Pressure solve (step 2): per-cell p in `Chunk`, starting from last
      tick's values, boundary conditions at the surface, walls, solids and
      Fixed edges, across seams. Kept fast (see "Speed" below).
- [x] Velocity correction and moves (step 3): `Liquid::step` follows the
      corrected velocity through `travel`, up included. The fixed rules
      only resolve blocked moves.
- [x] Two different liquids in contact (water under oil) share one
      solve, each with its own ρ, so the heavier one pushes the lighter
      one up.
- [x] Multigrid levels (cells, blocks, chunks), red-black order,
      tolerance plus a cap per tick, solve only awake liquid with sleeping
      liquid as a fixed boundary.
- [x] Stability: cap the velocity at the speed limit (a move of at most
      `maxCells` per tick).
- [ ] `make bench` rows for the pressure step at 10k / 100k / 1M awake
      liquid cells, checked against the ~2 ms at 100k budget.
      Rows exist (`./bench pressure`). Idle machine, 4 threads,
      2026-12-20: 10k 1.9 ms warm (2.9 cold), 100k 9.5 ms warm (11.2
      cold), 1M 126 ms warm (157 cold), 3 V-cycles per tick: about 5x
      over the 2 ms budget at 100k. Next lever from "Speed": solve every
      other tick (tried, reverted). The budget moved to M16.
- [x] Sleep: a body whose pressure and velocities stopped changing goes
      to sleep; any change in its chunks wakes it.
      Partly: a quiet chunk's liquid rests (keeps p, isn't solved) and
      wakes when its chunk changes; a poured pool never gets quiet (see
      Status).
- [x] Cohesion: the `cohesion` attraction pulls surface particles in,
      so drops and streams hold together and a thin film doesn't scatter
      into single cells.
- [x] Viscosity: the same attraction, plus each particle's velocity
      blended toward its liquid neighbours' mean by `viscosity`. Water low,
      lava high.
- [x] Momentum: sideways moves go through `travel` with the particle's
      velocity, so streams arc off ledges and a fast fall into a pool
      throws its surface particles up and out (a splash).
- [x] Density layering stays: the density swap still runs, so sand sinks,
      vapour bubbles up, and lava sits under water.
- [x] Oil: lighter than water, flammable, `"mix": {"Water": 0}`. It
      checks that two liquids that don't mix form clean layers instead of
      blending at the boundary, while water and another miscible liquid
      would blend.
- [x] Tests: U-tube and connected vessels end within one row of each
      other, also through a one-cell neck; a one-wide column spreads into
      a pool; oil poured into water ends up as a separate layer on top
      with a sharp boundary; dam-break front close to √(2gh); a drop in mid-air lands as
      one mass; lava spreads slower than water; a still pool sleeps; the
      water cycle test still keeps the water total constant.
      In `m11Dynamics`: all but the one-cell neck pass (U-tube 1.2 rows,
      the grid's step; neck 3.4 rows, checked at 5); lava spreads only a
      little slower than water (62 vs 67 cells).

**Status (2026-12-20)**: merged — viscosity and Oil (`19c0e26`), the
pressure solve (`576b682`), multigrid-preconditioned CG with cached faces
and resting liquid (`5099bbf`), liquids following the solved velocity
(`013470e`). Under Forces the U-tube levels (1.2 rows apart, the grid's
step), the dam-break front reaches 199 cells at 4 s, a drop stays whole.
Open:
- Settling, 2026-12-20 follow-up: the motion comes from the surface. 640
  cells in a 64-wide box should make 10 flat rows, but one-cell bumps and
  holes stay (10 cells in row 37, 8 holes in row 38), and each bump drives
  ~0.4 cells/s flows below it that keep solved liquid awake (it sleeps
  under `_solvedWakeSpeed`, 0.1). Done: a solved surface cell creeping
  under 2 cells/s loses 15% of its velocity per tick (`_surfaceCalm`):
  levelling unchanged (U-tube 1.2 rows, neck 3.8), poured pool 475 -> 323
  stepped at 60 s. Raising `_solvedWakeSpeed` to 0.5 settles it fully (29
  stepped) but stalls levelling (U-tube 2.4, neck 7.8 rows): sleeping
  liquid keeps its p as a fixed boundary, so slow-draining water that dozes
  off pins the pressure. The fix is for sleeping liquid to stay in the
  solve (or wake when its p would change), not a tuned threshold.
- A poured pool never settles. Probe: 640 water cells dropped into a
  64×48 box, 60 s: 450–540 still stepped, speeds 2–6 cells/s. Tried,
  none settle it: liquid forces from cell centres instead of sub-cell
  offsets (worse), 12 V-cycles per tick instead of 3 (no change),
  `_blockedKeep` 0 instead of 0.8 (360–430 stepped). Ten times water's
  viscosity calms it to ~1–2 cells/s but it still never rests. Suspect:
  surface cells hopping (each is a whole cell next to p = 0).
- Two vessels through a one-cell neck stall ~3 rows short.
- A one-cell film (waterfall source) barely flows.
- Solve cost against the ~2 ms budget at 100k: not measured on an idle
  machine yet (`./bench pressure`).

**Finished (2026-12-20)**
- Sleep: sleeping liquid next to a face the solved flow moves along wakes
  (`8729044`), so solved liquid can sleep below 0.5 cells/s without
  pinning the pressure: a poured pool goes to 44 of 640 cells stepped
  after 60 s (was 475), the scenario U-tube levels to 0.2 rows, the
  one-cell neck to 4.8, the small test U-tube to 1.8 (8-wide arms; the
  check allows 2). A solved surface cell creeping under 2 cells/s also
  loses 15% of its velocity per tick (`c0971e0`).
- Tried and dropped: solving every other tick (100k: 9.5 -> 8.1 ms only,
  since the fixed work per tick dominates, while the dam break slowed to
  24 cells/s and the test U-tube ended 2.2 rows apart); the old
  sideways levelling rule for slow resting liquid to move thin films
  (waterfall 8 -> 115 cells, but pools churned: 620 stepped; with "only
  with nothing on top" still 567 and the U-tube 2.4 rows).

**Known limits (carried on)**
- Pressure cost: 100k cells 9.5 ms warm, ~5x the 2 ms budget; most of it
  is per-tick prediction, residual and correction, not V-cycles. M13
  (GPU liquids) is the place for it.
- A one-cell film barely flows (waterfall source: 8 cells out in 10 s,
  rules: 226): it has almost no pressure and the solved rules don't
  include the old sideways levelling.
- Two vessels through a one-cell neck stop 4–5 rows apart.
- Oil over water: 0–2 of 48 columns keep a little oil below water.


## M12: Gases on forces ✅ (with known limits below)

Carried over from M10: settled gas never sleeps under forces (the
repulsion keeps it rocking inside its cells; see M10's known limits).

Goal: gases fill containers, escape through gaps, mix, rise as plumes and
puffs, and still settle in bands around planets.

Tasks
- [x] Gas–gas: repulsion only (`cohesion` 0), so gas spreads
      into empty space and presses on its container.
- [x] Thermal kick: a random force ∝ √T from the per-chunk random stream.
      Together with buoyancy (`ρ_air(height) − ρ_gas`, `context.height`),
      this gives the barometric distribution. A sealed box fills, thinning
      toward the floor for a buoyant gas. Under open sky the gas settles in a
      band whose thickness grows with T. This replaces the spring and the
      `bandThickness` setting; `height` in `materials.json` still overrides
      where the band sits.
- [x] Mixing: the thermal kick may swap two neighbouring gas cells, with
      a chance × their `mix` value, so gases of equal density mix unless
      the table says they don't.
- [x] Fire: strong buoyancy, a big kick (hot), a lifetime, a heat source;
      flickering colour as now.
- [x] Clouds: a small cloud–cloud attraction makes puffs that drift
      instead of a flat sheet; rain and snow emits unchanged.
- [x] Vapour made inside water still bubbles up through the density swap.
- [x] Tests: sealed box filled and stable; leak through a gap until the
      two sides even out; two gases mixed to within x% after T seconds;
      the planet vapour shell at its band (the M4 test, same tolerance); the
      water cycle closes.

**Done (2026-12-20)**, in `Gas::stepOnForces` (Forces model only; the
Rules model is unchanged):
- Acceleration = buoyancy + thermal kick + the M10 force. Buoyancy along
  gravity is g (1 − ρ_air(h) / ρ), with ρ taken from the band centre so
  `height` still places the band (capped at 3g upward). The band spring,
  `bandThickness` and the random `drift` don't apply.
- Thermal kick: a random acceleration of `fluids.thermalKick` × √T(K)
  (new setting, default 32) × the local pull / 50 cells/s², so a band is
  as thick under a weak planet as under strong uniform gravity, and
  hotter gas (fire) spreads further. At the first default (1.5) a sealed
  box stayed packed at the top: drag soaks up a weak kick.
- Mixing: 1 tick in 10 a gas cell trades places with a random gas
  neighbour of another material, with a chance of their `mix`
  (`World::swapGas`).
- Clouds: cohesion 3 (cloud with cloud only).
- Fire and vapour bubbling need nothing new: fire is hot and light, and
  moves into occupied cells still go through the density swap.

Tests (`m12Gases`, and the M4 planet shell under Forces):
- sealed box: rows of 8 from the top 155, 114, 89, 64, 44, 46 at 60 s
  (fills, thins toward the floor), 27 of 512 moved between 40 and 60 s;
- leak through a one-cell gap: 0.16 / 0.27 / 0.33 outside at 20 / 40 /
  60 s, still rising toward the even share 0.77;
- two gases of equal density: 0.436 on the left at 40 s (0.5 = mixed);
- planet vapour shell under Forces: 42.9 cells up (expect 34.7, rules
  37.7), all 8 sectors.

Scenarios under Forces: sealed box gas in every row (rules 17–27%),
mixing 0.439 at 40 s (rules 0.223), plume up to row 8 (rules 35).

**Known limits**
- Gas never sleeps under Forces: the thermal kick is meant to keep it
  moving, so a settled atmosphere costs a scan of every gas cell every
  tick (sealed box 0.33 ms per tick against 0.03 under the rules).
- Leaking is slower than under the rules (scenario: 511 of 2852 out at
  60 s, rules 1775): gas spreads through the room instead of streaming
  out of the gap.
- The planet shell sits ~8 cells higher than the rules put it.


## M13: GPU liquids and gases ✅ (with known limits below)

Carried over from M11: the pressure step costs 9.5 ms at 100k liquid
cells on 4 threads (budget ~2 ms); moving it to the GPU like `GpuHeat` is
the plan.

Goal: the liquid and gas passes (forces, pressure relaxation and its
multigrid levels) as compute shaders, the same short-range kernels as the
CPU, following ParticleLifeCpp's GPU path.

Tasks
- [x] `FluidEvaluator` interface (so `World` never sees GL). The awake
      chunks are packed with a one-cell border plus a chunk-coordinate →
      slot table on the GPU, so kernels find neighbour chunks themselves.
- [x] Keep the state on the GPU between substeps and iterations: upload
      once per tick, run the force pass, all pressure iterations and the
      velocity correction there, and read back only velocities. GPU heat
      lost because it copied too much per substep; this must not repeat
      that.
- [x] Plugs into M7's `compute.liquids` / `compute.gases` switches:
      compare mode, fallback reasons, Auto threshold from `make bench`,
      `make gputest` CPU vs GPU checks.

**Stage 1 done (2026-12-20): the force pass on the GPU.**
- `FluidEvaluator` (no GL in World) and `GpuFluids`: World packs each
  awake chunk with a border of `reach` cells already resolved through the
  edge rules (walls, Void, wrap), a per-cell "compute this particle"
  array, compact particle arrays and the material / pair tables; one GPU
  thread per cell runs the same loop and force law as the CPU, and only
  the forces come back.
- Compute switch "Fluid forces" (Auto / CPU / GPU) with compare mode;
  status in the HUD; Auto uses the GPU from 4,096 awake fluid particles.
- `make gputest`, both shader paths (430 and 330): walls and oil/sand/gas
  worlds agree to 2e-6 of the RMS force; a wrap world with partial chunks
  has 1 particle in ~20k differing, a neighbour within rounding of one
  cell taking the other side of the force law's step (cohesion starts at
  full strength at one cell) under the GPU's fused multiply-adds. The test
  checks the share of differing particles (< 0.1%).
- `./bench forces` (packing and readback included):

| Water particles | CPU 1 thread | CPU 4 threads | GPU |
|---:|---:|---:|---:|
| 10k | 3.9 ms | 1.7 ms | 0.84 ms |
| 100k | 38.5 ms | 14.0 ms | 4.9 ms |
| 1M | 397 ms | 117 ms | 63 ms |

**Stage 2 done (2026-12-20): the pressure solve on the GPU.**
- Timing the CPU solve first (100k cells): predict 0.6 ms, build and
  right-hand side 2.1 ms, iterations and correction 8.4 ms. So the
  iterations went to the GPU: World flattens the solved cells' system
  (diagonal, right-hand side, warm p, up to four neighbours and
  coefficients, global parity), in parallel, faces inside a chunk by
  direct index; `GpuFluids::pressure` runs 32 red-black sweeps (one
  colour per dispatch, so the result doesn't depend on the GPU's order)
  and reads back p; the CPU correction runs unchanged. The system's
  structure is re-uploaded only when it changed (rhs and p go up each
  tick).
- One switch for both passes, "Fluid forces and pressure"; compare mode
  reports max |p_gpu - p_cpu| / max p; the HUD shows both.
- `make gputest`, both shader paths: a still pool under the GPU solve has
  p 520 / 1032 at depth 10 / 20 (rho g d 500 / 1000); the U-tube levels
  to 1.8 rows (CPU: 1.8).
- `./bench pressure`, warm ticks, 4 threads against the GPU:

| Liquid cells | CPU | GPU |
|---:|---:|---:|
| 10k | 1.9 ms | 1.7 ms |
| 100k | 9.9 ms | 9.5 ms |
| 1M | 139 ms | 98 ms |

  First version: flattening alone took 12.6 ms at 100k (an edge-rule and
  hash lookup per face, serial) and the GPU 7 ms (64 iterations, the
  whole system uploaded every tick): 23 ms, twice the CPU.

**Known limits**
- The pressure step is still ~5x the 2 ms budget at 100k: prediction,
  building the system and the correction stay on the CPU and now
  dominate. Meeting it needs the liquid's state to live on the GPU
  (positions, chunk structure and velocities kept there between ticks),
  a rewrite of the liquid pipeline rather than more kernels.
- 32 GPU sweeps without multigrid converge more slowly than the CPU's
  preconditioned CG on deep pools from cold; the warm start carries it
  over a few ticks (still pool within 4% of rho g d).
- Gases have no GPU path beyond the force pass: their motion (buoyancy,
  kick, swaps) runs in the CPU scan.

## M14: UI, files and docs ✅

Tasks
- [x] Fluids tab: model (Rules / Forces), window radius R, pressure
      iterations, thermal kick, force cap. The per-material `repulsion`,
      `cohesion`, `range` and `viscosity` stay in the Materials tab, with
      a short list of the material's `mix` exceptions (add, change,
      remove).
- [x] Render: a "Colour by: Pressure" mode; force arrows (from M10).
- [x] World file format v+1: M8's body velocities (pressure is rebuilt
      after a load in a few ticks). Older versions refused with a reason,
      with a test for it this time.
- [x] Presets: Dam break, U-tube, Gas chamber with a gap, Binary planets.
- [x] README, HANDOFF and the "Things that bit us" list.

Done 2026-12-20. Force arrows came with M10. The Fluids tab also got
pressure V-cycles (CPU), pressure sweeps (GPU) and a force cap. Binary
planets is the existing Binary preset. Not yet tried in a window.

# Part 3: what was left open

Every unchecked task, postponed item, known limit and open decision from
Parts 1 and 2, gathered in one place (2026-12-20). The original entries
stay where they were, marked "Moved to M15 / M16".

## M15: Unfinished features and patches

Goal: everything that works on paper also works in the game window, and
the liquid and gas behaviours listed as known limits are fixed or
explained away by a test.

Tasks
- [ ] Window pass with `make run` over everything not yet seen in a real
      window: heat / cool / inspect tools, the Heat, Reactions, Gravity,
      Compute and Fluids tabs, the attractor menu, gravity overlays, body
      overlay and "Colour by: Body / Force / Pressure", F1 help, inspector
      panel and follow, save / load menus, drag and drop, the "Mix with"
      editor, the Binary, Dam break, U-tube and Gas chamber presets. Also
      the atlas renderer (seams between chunks zoomed out, every colour
      mode, painting, loading) and `SimClock` (a slow world runs in slow
      motion at a steady frame rate, "behind" in the HUD). Fix what it
      finds. (M3–M14, handoff known gaps.)
- [ ] Thin liquid films flow: a one-cell film barely moves under Forces
      (waterfall source: 8 cells out in 10 s, rules 226). It has almost no
      pressure, and the solved rules dropped the old sideways levelling.
      (M11 known limits.)
- [ ] Two vessels joined by a one-cell neck level out (today they stop
      4–5 rows apart). (M11.)
- [ ] Oil over water separates fully (today 0–2 of 48 columns keep a
      little oil below the water). (M11.)
- [ ] Gas streams out of a gap instead of spreading through the room
      first (leak scenario: 511 of 2852 out at 60 s, rules 1775). (M12.)
- [ ] A planet's gas shell sits where the rules put it (today ~8 cells
      higher under Forces). (M12.)
- [ ] Gases move with their body: an atmosphere is not part of its
      planet's body, so it neither follows the planet nor starts with the
      planet's velocity after a load. (M8 / M14, handoff.)
- [ ] N-body worlds replay bit for bit after a load (today closely, not
      exactly: cached block fields are re-evaluated). Save the cached
      fields, or re-evaluate them in the saved order. (M6 / M8, handoff.)
- [ ] The Threads setting limits every parallel loop: the M8.5 loops
      (`aggregateMass`, `labelBodies`, `gatherBodies`, `sortParticles`,
      field evaluation) use OpenMP's default thread count. Results don't
      depend on it; the CPU load does. (Handoff.)
- [ ] Close the open decisions below: window radius R (2 or 3) from the
      M10 bench, and body labelling cadence at 1M particles from the M8
      profile.

## M16: Unfinished performance work, and more

Goal: the M8.5 targets (400k particles, 4 threads: solids ≤ 16 ms per
tick, mixed ≤ 25 ms, gas ≤ 10 ms) and the M11 pressure budget (~2 ms at
100k awake liquid cells). Measure first: M12 changed what gas costs, so
re-run `make scenes` before choosing.

Where it stands: solids 20.2, mixed 46.9, gas 17.9 ms (M8.5 table);
pressure 9.5 ms at 100k on either path (M13).

Gravity and bodies (M8.5 leftovers)
- [ ] Field: refresh a block only when its mass changed by more than a
      threshold; move a body's cached field with it.
- [ ] Per-particle gravity: store each block's finished pull so a particle
      skips `gravityFrom`; pass the chunk from the scan.
- [ ] Block masses: update them on `place` / `unplace` instead of summing
      awake chunks every tick.
- [ ] Bodies: skip relabelling when nothing changed.

Gases and liquids
- [ ] Settled gas sleeps under Forces: the thermal kick and the
      repulsion keep every gas cell stepped (sealed box 0.33 ms per tick,
      rules 0.03). Let gas below a speed and with a balanced neighbourhood
      sleep, waking on a neighbour's change. (M10 / M12 known limits.)
- [ ] A GPU-resident liquid pipeline: positions, chunk structure and
      velocities kept on the GPU between ticks, so prediction, building
      the system and the correction run there too. Needed for the 2 ms
      pressure budget; today only the iterations move. (M11 / M13.)
- [ ] Multigrid on the GPU pressure solve (or more sweeps on cold deep
      pools): 32 plain sweeps converge more slowly than the CPU's
      preconditioned CG from cold. (M13.)
- [ ] A GPU path for gas motion (buoyancy, kick, swaps), today in the CPU
      scan. (M13.)
- [ ] Auto threshold for the GPU pressure solve from `./bench pressure`:
      the GPU only clearly wins near 1M cells (98 vs 139 ms), barely at
      100k (9.5 vs 9.9). (M13.)

GPU, the rest
- [ ] GPU heat beats the CPU: today packing and copying cost more than
      the arithmetic. Worth it only with the state kept on the GPU. (M5.)
- [ ] The falling-sand step itself on the GPU (Margolus passes, every
      rule in GLSL). Only with the whole simulation state on the GPU, and
      at the cost of same-seed determinism on that path. (M5 "later".)

Tooling
- [ ] `tracy-capture` built, for timelines of the threaded phases. (M8.5,
      optional.)

## Open decisions

- Window radius R: 2 (5×5) is cheap; 3 (7×7) gives smoother cohesion.
  Decide from the M10 bench. (M15.)
- Do solids feel the forces (wet sand clumping)? Not planned: solids only
  repel, and the density swap handles sinking.
- Body labelling cost at 1M particles (M8): every tick or every N ticks.
  Decide after the M8 profile. (M15.)

---

## Decisions

- World mode: both. Fixed or Infinite is chosen in the main menu when you
  create a world.
- Gas gravitational mass: a setting, zero by default.
