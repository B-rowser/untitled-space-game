# Ship design files

Support hulls (harvester, transport, drone) use the same format; their `role` keeps them out
of the combat fleet mix.

Each hull is one JSON file in `game/data/ships/`. The sim core parses it (`sim/src/ship_design.cpp`);
Godot only passes the text across. Hull space: +z is the bow, +y dorsal, +x port. Units are
metres, tonnes, kN, MW and mm.

| Field | Meaning |
| --- | --- |
| `name`, `role` | Display name; role is fighter, corvette, frigate, cruiser or capital. |
| `length`, `cruise_speed` | Overall length (m) and the autopilot's speed limit (m/s). |
| `structure_hp` | Hull structure. At zero the ship is a wreck (break-up comes in M1 step 3). |
| `structure_density` | kg per m³ of hull box volume: frame, plating, crew space. |
| `internal_shielding` | mm of penetration a shot loses per metre inside the hull, so deep modules are safer. |
| `armour` | mm per face zone: `bow`, `stern`, `dorsal`, `ventral`, `port`, `starboard`. |
| `hull` | Collision boxes: `half` extents and centre `at`. Also what Godot draws. |
| `g_tolerance`, `max_turn_rate` | Optional. Crew g tolerance (g) and the fastest turn (rad/s); defaults by role, see `docs/flight.md`. |
| `modules` | See below. `mirror: true` adds a copy at -x, named "P" (port) and "S" (starboard). |

Module fields: `type` (reactor, engine, thruster, sensor, gun, uplink, and the economy modules
hold, scoop, miner and depot, see `docs/economy.md`, and the defence modules shield and
life_support, see `docs/weapons.md`), `name`, `half`, `at`, `mass_t`, `hp`,
`armour` (mm of plating around the module), `power_mw` (output for a reactor, draw for the
rest), `thrust_kn` (engines push along +z; thrusters turn the ship), `range` (m, sensors and
guns), and optional `priority` for power rationing (lower is fed first; defaults: thrusters 0,
engines 1, sensors 2, guns 3).

Guns also need `damage` (HP per round), `penetration` (mm), `rate` (rounds per second),
`muzzle_velocity` (m/s, added to the ship's own velocity) and `spread_mrad` (cone half-angle).
Optional `traverse_dps` is how fast the mount slews, in degrees a second (left out: at once).
A round flies in a straight line until it hits a hull or runs out of `range`.
Optional `facing` (a direction in hull space) and `arc_deg` give the firing arc: the gun bears on
anything within `arc_deg` of `facing`, and the hull has to turn for the rest. Left out, it bears all
round. Turrets on deck have 100 degrees, wing guns 75 forward and out, broadsides 60, the bow laser
70, fighter guns 15. Missiles and EM projectors need no arc. Mirrored mounts face the other way.

Weapons (`docs/weapons.md`): a gun's `kind` is `cannon` (default), `point_defence`, `railgun`,
`laser`, `plasma` or `radiation`. Optional `ammo` is what one shot draws from its family's pool
(default 1), `lock_s` a laser's lock-on time, `charge_s` a railgun's charge-up, `splash` a plasma
bolt's burst radius (m). A `shield` module needs `shield` (points) and `regen` (points a second).
A `life_support` module makes the hull crewed. A hull's `arsenal` gives its `energy`, `kinetic`
and `missile` pools; a hull without one has unlimited ammunition.

## What is derived

- Mass, centre of mass and inertia come from the hull boxes (at `structure_density`) plus every
  module as a solid box. Move a heavy reactor aft and the ship turns differently.
- Acceleration is engine thrust over mass. Engines also push backwards at 50% and sideways at 25%.
- Turn rate comes from thruster thrust times each thruster's distance from the centre of mass,
  over the largest moment of inertia. Thrusters also give 3% of their thrust as translation.

`ship_test` prints the derived numbers for every design.

## Damage

A shot is a ray with `damage` and `penetration` (mm). It enters through one face zone. If
penetration does not beat that face's armour, it bounces and the structure takes 5% of the
damage. Otherwise the structure takes 15%, and the shot walks through the module boxes in the
order it reaches them. Each module's plating and the internal shielding along the way use up
penetration, and each module takes damage up to its remaining HP; the rest carries on.

A module at or below half HP is degraded and works at half strength. At zero it is destroyed.
When the reactors cannot cover the draw, consumers are fed in priority order and the last ones
go unpowered. Engines, thrusters, sensors and guns all scale with health times power (a
degraded gun fires at half rate).

## Fire control and break-up

Every ship's guns pick the nearest enemy in range every half second (a unit script's `attack` or a
player attack order overrides that), lead it, and fire with their spread. Each mount first has to
slew onto the target, inside its arc, at its `traverse_dps`: 120 a second for corvettes, 40 frigates, 10 cruisers,
4 capital ships (fighter guns are fixed and the ship aims them). A capital ship takes about 45 s to
bring its guns round from bow to stern, which is the window a flank attack works in. Mounts start
trained ahead and turn with the ship. When a ship's structure reaches zero it is
removed from the physics world and replaced by debris: one wreck section per hull box (drifting
apart at 1 to 4 m/s) and fragments thrown out at 5 to 35 m/s. Every piece goes into the debris
catalogue with `sourceShip` set, so it persists forever and can be traced back to its ship.
