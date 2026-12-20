# GravitySand

Falling sand with temperature and reactions, on a chunked grid, pulled by
uniform gravity, Barnes–Hut n-body gravity or attractors you place. Gases
settle in height bands around whatever mass there is, so a planet gets an
atmosphere, clouds and rain. Lumps of matter move as bodies that attract,
collide and merge. Liquids and gases can follow forces instead of the
falling-sand rules (Fluids tab): liquids get pressure (U-tubes level, a dam
breaks), gases buoyancy and thermal motion (a sealed box fills, gases mix).
Built with raylib; the gravity field, the neighbour forces and the liquid
pressure can run on the GPU.

## Build and run

```sh
make run          # build and start (needs the raylib in lib/ and X11/GL)
make PROFILE=1    # build with Tracy zones (fetches Tracy into lib/tracy)
```

Settings, materials and reactions live in `config/` (`settings.json`,
`materials.json`, `reactions.json`). The last two are written from the
built-in defaults when missing; delete a file to get the defaults back.
Saved worlds go to `saves/` (`.gsnd`).

## Controls

| Input | Action |
|---|---|
| Left mouse | paint the selected material (Shift: erase) |
| 1–9, 0 / palette | pick a material (back to the Paint tool) |
| H / C | heat / cool tool (press again for Paint) |
| I, then click | inspect a particle (graphs of its temperature and speed) |
| F | camera follows the inspected particle |
| Ctrl+Z | undo the last brush stroke |
| F5 / F9 | quick save / quick load (`saves/quicksave.gsnd`) |
| F1 | all shortcuts |
| Ctrl + wheel | brush radius |
| Middle click | pick the material under the mouse |
| Right or middle drag, WASD / arrows | pan |
| Wheel, Q / E | zoom |
| Right click | attractor menu (place / remove) |
| Space / . | pause / step one tick |
| Tab | settings panel |
| F3 | debug overlay |
| Esc | pause menu (Save world) |
| Drop a `.gsnd` file | load that world |

Every keyboard shortcut can be remapped in `config/settings.json` under
`"keys"`, e.g. `"undo": "CTRL+Z"`, `"quickSave": "F5"`.

Starting presets (World tab): Empty, Flat ground, Planet (n-body), Hourglass,
Volcano, Rain, Binary (two planets on an orbit), Dam break, U-tube, Gas
chamber (a one-cell gap in its roof). The last three switch the fluid model
to Forces.

Fluids tab: "Fluid model" Rules (the falling-sand rules) or Forces: each
liquid and gas particle feels repulsion, cohesion and viscosity from its
neighbours (per material, Materials tab, with a "Mix with" exception such as
oil on water); liquids get an incompressible pressure (multigrid on the CPU,
or red-black sweeps on the GPU); gases get buoyancy from the air's density at
their height and a thermal kick ∝ √T. "Colour by: Force / Pressure" and force
arrows (zoomed in) show what drives them; the Compute tab chooses CPU or GPU
for the forces and the pressure (Auto: GPU from ~4k particles).

World files keep everything needed to go on: settings (physics sections),
chunks, particles, attractors, and body velocities (format version 2; files
from another version are refused with a reason).

With n-body gravity (and uniform gravity off), every connected lump of at
least 50 cells is a body: bodies pull each other as a whole, fall together,
collide and merge, or orbit, while the sand and water inside each one only
feel its own gravity (Gravity tab, "Bodies pull each other as a whole").

Heavier materials fall faster through air (Gravity tab, "Air resistance";
0 is a vacuum where everything falls alike). Stone is rigid by default and
never falls; untick Rigid in the Materials tab to drop it.

## Tests

```sh
make test         # headless simulation tests (grid, materials, heat, reactions, gravity)
make test SAN=1   # the same under ASan/UBSan (slow)
make gputest      # GPU gravity, heat, fluid forces and pressure against the CPU, headless EGL
make bench        # gravity benchmark, CPU vs GPU (table below)
make scenes       # n-body performance scenes, ms per tick by phase
make profile      # the same scenes under callgrind, top functions
make scenarios    # gas and liquid baselines as numbers (docs/ROADMAP.md, M9)
```

## Profiling

`make PROFILE=1` builds with [Tracy](https://github.com/wolfpld/tracy)
(pinned in the Makefile as `TRACY_TAG`). Start the game, then connect with the
Tracy profiler of the **same version**. Zones cover every phase of a tick
(gravity: mass aggregation, tree build, field evaluation, surface; scan;
heat; reactions; settle), texture uploads and the frame. Without Tracy the
debug overlay (F3) still shows the milliseconds of each phase.

## Benchmark

`make bench`: a disc planet of N particles (stone core, sand mantle) with
n-body gravity and every chunk kept awake, so the field is sampled at every
4×4 block each tick (the worst case; a settled world samples almost
nothing). Heat and reactions off. "Field" is the evaluation of the field at
the block centres, the part that moves to the GPU; "gravity phase" adds the
mass aggregation, tree build and surface potential, which stay on the CPU;
"whole tick" includes the falling-sand scan (multithreaded, last column on
one thread).

<!-- BENCH-TABLE -->
4 CPU threads (OpenMP), NVIDIA GeForce RTX 3050, θ 0.6, mean of 12 ticks.
On the GPU path the tree is built on the GPU too (LBVH) from 16k masses.

| Particles | Field samples | Tree nodes | Field CPU (ms) | Field GPU (ms) | Gravity phase CPU / GPU (ms) | Whole tick CPU / GPU (ms) | Whole tick, scan on 1 thread (ms) |
|---:|---:|---:|---:|---:|---:|---:|---:|
| 9984 | 2304 | 918 | 0.76 | 0.65 | 1.01 / 0.86 | 4.0 / 3.64 | 4.7 |
| 99992 | 9472 | 8600 | 6.26 | 1.49 | 8.45 / 3.38 | 21.5 / 22.17 | 46.2 |
| 999972 | 72960 | 84141 | 72.77 | 15.37 | 94.29 / 31.38 | 206.9 / 144.40 | 479.3 |

Heat diffusion alone (`heatOnly` in `tests/bench.cpp`: a packed square of
stone and water with hot spots, every chunk kept warm):

| Particles | Heat, 1 thread (ms) | Heat, 4 threads (ms) | Heat, GPU (ms) |
|---:|---:|---:|---:|
| 10000 | 0.46 | 1.02 | 0.78 |
| 100000 | 4.79 | 2.07 | 3.32 |
| 1000000 | 56.12 | 23.03 | 36.95 |

- The multithreaded scan more than halves the tick at 100k and 1M
  particles (46.2 → 21.5 ms, 479 → 207 ms), with the same result for any
  thread count.
- The GPU field (with its own tree) is 2–5× faster than the CPU field at
  100k and 1M (4.2× and 4.7× in this run). GPU timings move a lot between runs with the GPU's clock: over
  three runs the 1M field took 15–34 ms and the 100k whole tick 16–22 ms.
- GPU heat is slower than the multithreaded CPU pass at every size: packing
  the chunks and copying them each tick costs more than the arithmetic it
  saves. Auto therefore keeps heat on the CPU; choosing GPU still runs it.

Liquids and gases on forces (`./bench forces` and `./bench pressure`, a
square of water; the GPU columns include packing and readback):

| Water particles | Forces, 4 threads (ms) | Forces, GPU (ms) | Pressure, 4 threads (ms) | Pressure, GPU (ms) |
|---:|---:|---:|---:|---:|
| 10k | 1.7 | 0.84 | 1.9 | 1.7 |
| 100k | 14.0 | 4.9 | 9.9 | 9.5 |
| 1M | 117 | 63 | 139 | 98 |

- The pressure step is still above its ~2 ms budget at 100k: prediction,
  building the system and the velocity correction run on the CPU either
  way; only the iterations move to the GPU.
<!-- /BENCH-TABLE -->
