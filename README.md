# GravitySand

Falling sand with temperature and reactions, on a chunked grid, pulled by
uniform gravity, Barnes–Hut n-body gravity or attractors you place. Gases
settle in height bands around whatever mass there is, so a planet gets an
atmosphere, clouds and rain. Built with raylib; the gravity field can run on
the GPU.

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
Volcano, Rain.

## Tests

```sh
make test         # headless simulation tests (grid, materials, heat, reactions, gravity)
make test SAN=1   # the same under ASan/UBSan (slow)
make gputest      # GPU gravity against the CPU, headless EGL context, no window
make bench        # gravity benchmark, CPU vs GPU (table below)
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
"whole tick" includes the falling-sand scan, which is still single-threaded.

<!-- BENCH-TABLE -->
4 CPU threads (OpenMP), NVIDIA GeForce RTX 3050, θ 0.6, mean of 12 ticks.

| Particles | Field samples | Tree nodes | Field CPU (ms) | Field GPU (ms) | Gravity phase CPU / GPU (ms) | Whole tick CPU / GPU (ms) |
|---:|---:|---:|---:|---:|---:|---:|
| 9984 | 2304 | 918 | 0.65 | 0.24 | 0.88 / 0.47 | 4.0 / 3.47 |
| 99992 | 9472 | 8600 | 6.17 | 1.23 | 8.21 / 3.31 | 39.5 / 34.66 |
| 999972 | 72960 | 84141 | 72.88 | 31.97 | 94.60 / 53.80 | 413.1 / 372.94 |

The GPU field is 2.3–5× faster than the CPU field. At 1M particles the
falling-sand scan is most of the tick, so it is the next thing to speed up
(see the M5 "later" items in `docs/ROADMAP.md`). GPU numbers depend on its
clock: a run made while a game kept the GPU busy measured ~8 ms for the 1M
field, so an otherwise idle GPU may not be at full speed here.
<!-- /BENCH-TABLE -->
