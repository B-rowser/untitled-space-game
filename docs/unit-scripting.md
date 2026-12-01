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
| `gun_range`, `sensor_range`, `guns` | Longest gun range, working sensor range, guns working. |
| `cruise_speed`, `length` | Design numbers. |
| `has_order`, `fire_at_will` | The player is steering it; guns free. |
| `time`, `tick` | Battle clock. |
| `memory` | A table that is yours. It survives between calls and across script reloads. |

`world.tracks` lists the enemy ships your side can see (until sensors arrive in M1 step 5: any
enemy inside a friendly ship's sensor range): `id`, `side`, `role`, `x y z`, `vx vy vz`, `dist`
(from you), `length`. `world.friends` lists your side's other ships with the same fields plus
`health`.

Orders: `move(x, y, z)`, `stop()`, `attack(id)`, `hold_fire()`, `fire_at_will()`, `log(...)`.

## Rules

- No `os`, `io`, `debug` or `require`. `math.random` is seeded by the battle, so replays and
  multiplayer stay identical.
- Each call has an instruction budget. A script that runs over it, or errors, gives no orders
  that turn; the error shows in the HUD and the Godot output.
- Save a script while the game runs and it reloads within a second. If the new version does not
  compile, the old one keeps running.
