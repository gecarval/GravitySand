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

## M3: Temperature and reactions

**Tasks**
- [ ] Heat diffusion on the grid (explicit, stable step:
      `dt * conductivity <= 0.25`, substep if not) plus loss to the ambient
      temperature. Empty cells are air with their own conductivity.
- [ ] `ReactionTable` from `reactions.json`: threshold rules (from, temp
      comparison, to) and contact rules (A + B → C + D, probability, energy
      released or absorbed).
- [ ] Stone, Glass, Lava, Ice, Water vapour and Cloud reactions, from the
      table above. Lava + Water contact → Stone + Vapour.
- [ ] Water cycle: Water boils → Vapour floats to its band → condenses into
      Cloud → rains Water or snows Snow depending on temperature → Snow/Ice
      melt back into Water.
- [ ] Ambient temperature drops with height (a lapse rate on φ), so clouds
      high up are cold enough to snow. Configurable, can be off.
- [ ] A conversion keeps the particle's index, pos, vel and temperature and
      changes only its material. Mass changes with the new material.

**UI/UX**: Heat / Cool brushes (add or remove °C per second). Temperature
heatmap with a legend. A Reactions tab that lists the rules, each with an
on/off switch and editable thresholds. A short highlight on cells that just
reacted (can be turned off). A log of reaction counts per second.

**Edge cases**
- Flip-flopping at a threshold (Lava ↔ Stone every tick around 1000°). Use
  **hysteresis**: melt above `meltPoint`, freeze below `freezePoint`, with
  `freezePoint < meltPoint`.
- Chained reactions in one tick (Stone → Lava → Stone). At most one
  conversion per particle per tick.
- Latent heat: melting takes energy away so lava doesn't spread through stone
  instantly. Each conversion has an energy cost/release, and keeping energy
  balanced is a checkbox you can turn on.
- Vapour filling the screen: `life`, condensation and a particle cap.
- Fire next to Water: water should heat up, not turn into vapour after one
  frame. Thresholds plus heat capacity handle this.
- Glass is a dead end on purpose (it never melts back in this version). Write
  that down so it doesn't get reported as a bug.
- Water vanishing over time: boiling, clouds and rain must keep the total
  water roughly constant. Track it in the debug overlay (water + vapour +
  cloud moisture + ice + snow).
- Rain or snow spawning into an occupied cell: skip the emit and keep the
  moisture, never overwrite.
- Clouds forming a single vapour particle at a time (looks like noise). The
  neighbour count in the condense rule prevents it.
- Snow landing on lava or fire: melts and boils in the same tick? No: one
  conversion per tick still applies.
- Temperatures that blow up to NaN or inf (unstable diffusion). Clamp to
  `[absoluteZero, maxTemp]` and show it in the debug overlay.

## M4: Barnes–Hut gravity (CPU, correct)

**Tasks**
- [ ] A flat quadtree (nodes in a `std::vector`, child indices, no `new` /
      `delete` per frame) rebuilt each tick from particle positions. Bounds
      come from the grid in Fixed mode, and from the box around the occupied
      chunks in Infinite mode (rounded up to a power of two so the tree is
      stable from frame to frame). Positions are made relative to the tree's
      centre before going to floats.
- [ ] Replace the old `Gravity::attract(QuadTree)` (no θ test, only looks
      at parent siblings) and `QuadTree::clear` (`delete this`).
- [ ] θ-criterion traversal (`size / dist < θ`) with softening `ε`, run in
      parallel over particles with OpenMP. Returns acceleration **and**
      potential φ.
- [ ] Gas height bands switch from uniform-gravity height to φ, so the
      atmosphere wraps around whatever mass there is.
- [ ] Mixing modes: `Uniform` / `N-body` / `Both`, plus point attractors you
      can place.
- [ ] Rounding local gravity to 8 directions for the CA rules. When the
      gravity is too weak (`|a| < gMin`) the particle floats and doesn't fall
      in any direction.
- [ ] A mass threshold so empty and sleeping regions are cheap. Static solids
      can be cached as a fixed mass field.

**UI/UX**: sliders for θ, G, ε and the uniform-g angle and strength. Overlay
toggles: quadtree, mass centres, field arrows at a sample of points, and
height bands (contour lines of φ with each gas's band shaded). Atmosphere
sliders: `ρ0`, scale height `H`, lapse rate, per-gas target height. Right-click
context menu to "Place attractor / Remove attractor".

**Edge cases**
- A particle exactly at a mass centre, or two particles very close: softening
  prevents divide-by-zero and huge kicks.
- Collapse to a single point: the grid stops overlap, so mass builds up as a
  pile around the core. Confirm the core doesn't jitter where gravity is close
  to zero (`gMin`).
- Many particles in one cell's footprint: stop subdividing at the cell size.
- The direction rounding near 45° flipping every tick. Add hysteresis on the
  chosen direction.
- Energy blowing up with large `dt`: a stable integrator (semi-implicit Euler
  first, leapfrog as an option) and a speed cap.
- Gases counting toward the mass they float on: give gases a tiny or zero
  gravitational mass (setting), or a big cloud layer shifts the planet's own
  centre.
- φ changing as the planet grows or merges: bands move with it, gas drifts to
  the new height instead of snapping.
- Gas between two planets (φ saddle point): it settles to whichever side is
  lower and must not oscillate. Damping on gas velocity.
- φ is only relative: measure height from `φ_surface`, the potential at the
  outermost solid/liquid cell along the gravity direction, not from an
  absolute value.

## M5: GPU path

**Tasks**
- [ ] `GpuGravity`: upload the flat tree and particles to SSBOs, walk the tree
      in a compute shader, write back `acc` only (or keep `vel`/`pos` on the
      GPU if the CA moves there too).
- [ ] Grid texture updates with `UpdateTexture` only for dirty chunks, or
      write the texture directly from compute.
- [ ] Benchmark against the CPU path at 10k / 100k / 1M particles. Put the
      numbers in the README, as ParticleLifeCpp does.
- [ ] Later: build the LBVH on the GPU, then Margolus CA passes and heat
      diffusion as compute shaders. CPU code stays as the reference and
      fallback.

**UI/UX**: a "Compute: Auto / CPU / GPU" dropdown that switches live, and the
overlay shows which path is running and why it fell back.

**Edge cases**: no compute support (fall back and say so in the overlay); SSBO
size above the driver limit (split, or cap the particle count); CPU and GPU
results drifting apart (a debug compare mode that runs both and reports the
largest difference); the readback stall on every frame (keep the data on the
GPU and only read back for the inspector or for saves).

## M6: Tools, persistence and polish

- [ ] Save/load the world (binary grid + particle pool + settings + seed).
      Drag a file onto the window to load it.
- [ ] Undo for brush strokes (snapshot of the dirty chunks per stroke).
- [ ] Scenario presets: Hourglass, Volcano, Planet (n-body sand ball), Rain.
- [ ] Inspector: click a particle to follow it, with a graph of its
      temperature and velocity.
- [ ] Shortcut help overlay (F1). Every shortcut can be remapped in the
      settings JSON.

---

## Decisions

- World mode: both. Fixed or Infinite is chosen in the main menu when you
  create a world.
- Gas gravitational mass: a setting, zero by default.
