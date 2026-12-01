# Untitled Space Game

A fleet-scale, true-3D space RTS. Ships are physical assemblies of modules, fleets are driven by
scripts, and detection is the main resource.

- Design doc: [Space RTS: Design & Technical Architecture](https://claude.ai/artifact/BCxTUXnbvwy8iFCAU3dJAw)
- Physics: [Box3D](https://github.com/erincatto/box3d) v0.1.0, pinned by commit in `CMakeLists.txt`
- Front end (later): Godot 4, GDScript for interface and RTS layers

## Layout

| Path | What |
| --- | --- |
| `sim/` | `usg_sim`, the C++ simulation core. No Godot dependency; runs headless. |
| `sim/include/usg/physics_world.h` | The only place that talks to Box3D. One instance per hot map region. |
| `sim/include/usg/debris_catalogue.h` | Every debris piece forever: exact straight-line records, woken into Box3D near ships. |
| `tools/m0_spike/` | M0 spike: stress test for ship scale, debris, region handover and determinism. |
| `tools/debris_spike/` | Debris catalogue test: 1 million pieces, missed-collision audit, round-trip accuracy. |
| `docs/m0-spike-results.md` | Results of the spike and what they decide. |
| `docs/debris-catalogue-results.md` | Results of the debris catalogue prototype. |
| `.github/workflows/m0-spike.yml` | CI: builds on Windows (the only target) and checks determinism. |

## Build and run

Needs CMake 3.22+ and a C17/C++20 compiler. Box3D is fetched at configure time and built with
double-precision positions (`-DUSG_DOUBLE_PRECISION=OFF` to compare with single precision).

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release --parallel
./build/tools/m0_spike/m0_spike            # full run, about a minute
./build/tools/m0_spike/m0_spike --quick    # what CI runs
```

Spike flags: `--units N` (Box3D length units per metre), `--workers N`, `--ticks N`, `--debris N`,
`--damping X` (debris linear damping), `--scenario fleet|debris|handover|determinism|hash`.

## Watch a replay

```sh
./build/tools/m0_spike/m0_spike --workers 4 --debris 5000 --ticks 1200 --record tools/viewer/replay
cd tools/viewer && python3 -m http.server 8000   # then open http://localhost:8000
```

The viewer (`tools/viewer/index.html`) is plain HTML with three.js from a CDN. Replay files are not committed.
