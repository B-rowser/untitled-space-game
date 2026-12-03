# Unit scripting

Every ship is driven by a Luau script in `game/data/scripts/`. A ship uses the script named after
its role (`fighter.luau`, `corvette.luau`, `frigate.luau`, `cruiser.luau`, `capital.luau`) if one
exists, otherwise `default.luau`. Both sides run scripts; the player's move orders take priority
over a ship's script until the ship arrives, and the guns keep following the script meanwhile.

A script defines one function:

```lua
function think(me, world)
  -- decide, then give orders
end
```

It runs for each ship every 10 ticks (3 times a second), staggered across ships.

| `me` field | Meaning |
| --- | --- |
| `id`, `side`, `role`, `name` | Which ship this is. |
| `x y z`, `vx vy vz`, `fx fy fz` | Position (m), velocity (m/s) and nose direction. |
| `health` | Structure left, 0 to 1. `structure`, `structure_max` give the numbers. |
| `accel`, `accel_max`, `turn` | Thrust left (m/s²), design thrust, turning left (0 to 1). |
| `gun_range`, `fight_range`, `sensor_range`, `guns` | Longest weapon range (missiles included), the range most aimed guns reach, working sensor range, guns working. |
| `cruise_speed`, `length` | Design numbers. |
| `has_order`, `fire_at_will` | The player is steering it; guns free. |
| `linked`, `ram` | On the uplink chain (sees what the fleet sees); ship being rammed or -1. |
| `time`, `tick` | Battle clock. |
| `cargo_gas`, `cargo_metal`, `hold_capacity` | Tonnes in the holds, and their capacity (economy). |
| `pool_gas`, `pool_metal`, `depot_capacity` | Tonnes in the ship's depot, and its capacity per resource. |
| `task` | Economy task: `"none"`, `"harvest"`, `"ferry"` or `"unload"`. |
| `memory` | A table that is yours. It survives between calls and across script reloads. |

`world.tracks` lists the enemy ships this ship knows about: its own sensors, plus the whole
fleet's while it is linked. Each has `id`, `side`, `role`,
`x y z`, `vx vy vz`, `dist` (from you), `length`, `fresh` (detected on the latest sensor pass),
`age` (seconds since last detected) and `bands` (1 visual, 2 thermal, 3 both). A lost track's
position is a dead-reckoned guess, kept for 30 s. Guns only fire at fresh tracks. `world.friends` lists your side's other ships with the same fields plus
`health`.

Economy orders (see `docs/economy.md`): `harvest()` or `harvest("gas" | "metal")` (gather from
the nearest source and bring it home, round and round), `unload()` (unload at the nearest depot
with room), `ferry(from_id, to_id)` (carry between two depot ships). Like a move, they wait while
the player's order or a running task has the ship. `harvester.luau` starts harvesting when idle
and runs home when an enemy comes within 15 km; `transport.luau` and `drone.luau` wait for orders.

Wreck orders (see `docs/wrecks.md`): `world.wrecks` lists the derelicts (with `crew` survivors and
`health`, the share of structure left); `me.crew`, `me.reserve`, `me.berths`, `me.repair_rate`
and `me.job`. `repair(id)`, `recrew(id)`, `rescue(id)`, `tow(id, x, y, z)`,
`refurbish(id [, yard])` and `recycle(id [, yard])` wait like economy orders. `tender.luau`
recrews derelicts close by when no enemy is near.

Orders: `move(x, y, z [, speed])` (speed: m/s cap, default automatic), `stop()`, `attack(id)`, `hold_fire()`, `fire_at_will()`,
`orbit(id, radius)` (circle that ship, guns on it; radius is optional, docs/flight.md),
`approach(id)` (an attack run on that ship, the course an attack order flies: a long run flies past
the target and brakes beyond it, nose on; `move` or `stop` cancels it), `hide()` (get behind the
nearest rock big enough to cover the ship from the nearest known enemy, and stay in its shadow as
the enemy moves; add `run_cold(true)` to drop off every sensor but grav), `run_cold(on)` (throttle the reactors, shut engines and guns, nearly vanish from thermal
sensors; `me.cold` tells you the state), `ram(id)` (fly into that ship at full speed, leading
it; `me.ram` is the target, or -1; a later `move` or `stop` cancels it), `log(...)`.

The player's orders win: a player attack order keeps the guns on its target whatever `attack`
says, and the player's hold fire (H) keeps them quiet whatever `fire_at_will()` says. Scripts
can be edited in game with F2 (see `rts.md`).

## Weapons and defences

`me` also has `shield`, `shield_max`, `ammo_energy`, `ammo_kinetic`, `ammo_missile` (-1 means
unlimited), `life_support` (false: the crew is gone; the ship keeps its routine but takes no new
player orders), `in_combat`, `evade`, `evading` (jinking this turn) and `nukes` (loaded warheads).
`world.threats` lists what is coming at the ship: `kind` ("missile" or "slug"), `nuclear`,
`x y z`, `vx vy vz`, `dist`, `eta` (s to closest approach) and `miss` (m it would pass from the
centre if nobody moved).

Orders: `evade(on)` turns jinking on or off (on by default), `target_module(type)` makes railguns
and lasers aim at the nearest working module of that type ("shield", "gun", "engine", "uplink",
"reactor", "life_support" ...; no argument: the centre), `load_nuke()` loads a nuclear warhead
(paid in gas and metal from a depot) and `launch_nuke(id)` fires one. See `weapons.md`.

## Rules

- No `os`, `io`, `debug` or `require`. `math.random` is seeded by the battle, so replays and
  multiplayer stay identical.
- Each call has an instruction budget. A script that runs over it, or errors, gives no orders
  that turn; the error shows in the HUD and the Godot output.
- Save a script while the game runs and it reloads within a second. If the new version does not
  compile, the old one keeps running.
