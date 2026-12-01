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
| `sim/include/usg/battle.h` | One running battle: ships, autopilot, guns and rounds, break-up into debris, debris wake/sleep. What Godot drives. |
| `sim/include/usg/ship_design.h` | Hull and module designs loaded from JSON; mass, inertia, thrust and turn rate derived from modules. |
| `sim/include/usg/ship_systems.h` | Live module HP, power rationing, failure effects, and hit resolution through armour and module boxes. |
| `game/data/ships/` | The five hull designs (one JSON file each). Edit these to change ships. |
| `tools/ship_test/` | Ship model test: derived stats table plus hit, failure, autopilot and determinism checks. |
| `tools/battle_test/` | Two fleets fight with default fire control: kills, wreck pieces, tick cost, determinism. |
| `sim/include/usg/scripting.h` | Luau unit scripts: sandbox, instruction budget, the `think(me, world)` API. |
| `game/data/scripts/` | Unit behaviour scripts. `default.luau` drives every ship unless a script named after its role exists. |
| `tools/script_test/` | Sandbox, hot reload, player-order priority and a scripted battle's determinism. |
| `tools/sensor_test/` | Detection ranges, running cold, occlusion, track memory, guns holding fire on unseen ships. |
| `tools/map_test/` | Map loading, paths around asteroids, asteroid impacts, nebula hiding, determinism. See `docs/maps.md`. |
| `tools/cruise_test/` | Cruise drive: spool, cruise, drop-out, thermal glow, determinism. See `docs/scale.md`. |
| `tools/uplink_test/` | Uplink relay chain, sensor sharing, cut-off ships, mothership takeover and defeat. See `docs/uplink.md`. |
| `tools/collision_test/` | Avoidance, ram orders, impact damage split by size, determinism. See `docs/collisions.md`. |
| `docs/sensors.md` | How detection works. |
| `gdext/` | `usg_gdext`, the GDExtension that exposes `Battle` to Godot as `SimBattle`. |
| `game/` | The Godot 4.7 project (GDScript front end). |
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

## Play in Godot (Windows)

Build the GDExtension, which writes the DLL into `game/bin/`, then open `game/project.godot` in
Godot 4.7 and press Play.

```sh
cmake -S . -B build-godot -DUSG_BUILD_GODOT=ON
cmake --build build-godot --config Release --parallel --target usg_gdext
```

CI also uploads the built DLL as the `usg-gdext-windows` artifact; unzip it into `game/bin/`.

Controls: T fires a test shot at the cursor (Shift+T a heavy one); select a single ship to see its
modules drawn through the hull and listed with their state. Left click or drag selects (Shift adds).
Right click opens the move disc on the plane through the selection: move the mouse to pick the point,
hold Shift and move the mouse up/down to set altitude, left click to go, right click or Esc to cancel.
Ctrl+S stops, F focuses. Middle drag (or Alt+left drag) orbits, wheel zooms, WASD pans,
Q/E moves down/up. Space pauses, +/- changes speed.

Headless smoke test (loads the extension, runs 10 s twice, checks determinism):
`godot --headless --path game --script res://tests/smoke.gd`

Move widget test (opens the disc, raises it with Shift, confirms, checks the ships climb):
`godot --headless --path game --script res://tests/move_widget_test.gd`

## Watch a replay

```sh
./build/tools/m0_spike/m0_spike --workers 4 --debris 5000 --ticks 1200 --record tools/viewer/replay
cd tools/viewer && python3 -m http.server 8000   # then open http://localhost:8000
```

The viewer (`tools/viewer/index.html`) is plain HTML with three.js from a CDN. Replay files are not committed.
