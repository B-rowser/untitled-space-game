# Wrecks: derelicts, crew and salvage

Code: `sim/src/battle_wrecks.cpp`, `Battle::breakUp` in `sim/src/battle_combat.cpp`, salvage in
`sim/src/battle_economy.cpp`. Test: `tools/wreck_test` (E1 map), in CI.

A ship that is put out of action does not vanish. Unless the damage makes it fall apart, it stays
as a **derelict**: a disabled hull that keeps everything the sim knew about it, so it can be
salvaged now and (next step) repaired, recrewed, towed in, refurbished or recycled.

## Disabled, derelict, broken up

| State | When | What is left |
| --- | --- | --- |
| Active | | A working ship. |
| Derelict | Structure reaches zero, or the whole crew is dead. | The hull, still a physics body. It drifts forever at the velocity it had (zero g, no autopilot), collides, blocks rounds, wakes debris, and ships steer around it. It keeps its per-module HP, its surviving crew, and its cargo and depot contents (as salvage). It has no power, guns, sensors or uplink, belongs to no fleet, and takes no orders. |
| Broken up | Structure driven to **-50%** of its maximum (`kWreckIntegrity`), by the killing blow (overkill) or by more damage to the derelict. Fighters always break up. A derelict stripped of all its metal by salvage also breaks up. | Wreck sections (one per hull box) and fragments in the debris catalogue, tagged with the ship, as before. Everyone still aboard dies. |

Shots and collisions keep landing on a derelict: its structure goes below zero and its modules
keep taking damage, so a wreck that is fought over can still be blown apart. An **attack order on a
derelict** (any side's) sends the ship's guns at it, to deny it to the enemy's salvagers.

A ship that is disabled counts once in `Totals::shipsDestroyed` (and in `derelicts` or, on
overkill, `brokenUp`). A derelict that later breaks up adds to `brokenUp` only.

## Crew

Each hull has a crew complement (`crew` in the design file): fighter 1, corvette 12, frigate 60,
cruiser 400, capital 2,500, harvester 20, transport 30. Drones are unmanned (0).

- **Casualties.** Structure damage kills crew in proportion: damage equal to the whole structure
  kills 60% of the complement. So a ship disabled by gunfire usually has about 40% of its crew
  alive aboard, fewer if it was already short of crew.
- **No crew, no ship.** A crewed ship whose crew all die is disabled and becomes a derelict even
  if its hull is sound (radiation weapons will do this).
- **Survivors** on a derelict have no power or life support: half of them are lost every ten
  minutes. Rescue is a race.
- **Break-up** kills everyone still aboard.
- `Totals::crewLost` counts all of these.

Crew does not change how a working ship performs yet.

## Salvage

A derelict is one salvage source (`Salvage::debris == Battle::kNoDebris`) holding a quarter of
the ship's mass as metal and 3% as fresh gas (as in [economy](economy.md)), **plus whatever was
in its holds and depots**. Harvesters strip it like a wreck section, parking by its hull. When it
breaks up, what is left is shared among its sections by volume; the derelict's entry is emptied
(salvage entries are never removed, since orders refer to them by index).

## Front end

`get_ship_flags` gives 3 for a derelict and 4 for a broken-up ship. Derelicts are drawn as grey
hulls, regardless of fog of war (they are inert, like debris). The ship panel shows `derelict`,
crew or survivors. Event 6 is a break-up.

## Assumptions to confirm with Tim

- The break-up threshold (-50% structure), fighters always breaking up, 60% casualties at zero
  structure, and the ten-minute survivor half-life are first guesses.
- Derelicts are visible to everyone, without fog of war.
- Cargo survives aboard a derelict as salvage; a ship blown straight to debris loses it.

## Next steps

- Repair ship hull and `repair` module; repair (structure and modules, paid in metal), recrew
  (from the mothership crew reserve, which also captures enemy derelicts), tow, refurbish at a
  mothership, recycle at a mothership for more metal than field salvage, survivor rescue into the
  reserve. Crew reserve on motherships and flagships (Tim's choice, 2026-12-01).
- Godot commands for these, and a wreck info panel.
- Towing larger wreck sections.
