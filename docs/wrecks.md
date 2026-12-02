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

## Repair ships, yards and the crew reserve

**Repair bays** (`repair` module: `rate_t` HP a second, `range` m) mend structure first, then each
module in order, up to full, including destroyed modules. Repairs cost metal: rebuilding a whole
structure costs 3% of the ship's mass (`kRepairMetal`), modules the same share of their own mass.
The metal comes from the repairer's depot, then its hold. With nothing else to do, a repair bay
mends friendly ships in its reach by itself.

| Ship | Repair | Reach | Crew reserve (berths) | Training |
| --- | --- | --- | --- | --- |
| Mender (tender, new support hull, 200 m, 58 kt, 3,000 t hold, crew 80) | 40 HP/s | 800 m | 300 | none |
| Bastion (cruiser, flagship) | 120 HP/s | 1.5 km | 600 | 6 a minute |
| Monolith (capital, mothership) | 400 HP/s (a yard) | 3 km | 3,000 | 30 a minute |

A **yard** is a ship with a repair bay and a depot: the mothership and flagships. Each ship with
berths starts with half of them filled (`Settings::startReserve`) and trains new crew into its
reserve (Tim's choice, 2026-12-01: crew comes from a mothership reserve). `Settings::tenders`
places Menders beside the fleet.

### Orders

All of them outrank the unit script like a move order, travel the uplink like any order, and are
cancelled by a move, stop, attack, ram or economy order.

| Order | Who | What happens |
| --- | --- | --- |
| Repair (`orderRepair`) | a ship with a repair bay | Comes alongside a friendly ship or any derelict and repairs it to full. A repaired derelict still needs crew. |
| Recrew (`orderRecrew`) | a ship with a crew reserve | Comes alongside (1 km). On an enemy derelict, survivors are taken prisoner first, then the hull is ours. If the hull is below zero structure it patches it first (if it has a repair bay). Then crew move from the reserve, 10 a second. With a quarter of its complement aboard and structure above zero, the derelict runs again on our side; the recrew continues to a full complement or an empty reserve. Also tops up a friendly working ship. |
| Rescue (`orderRescue`) | a ship with berths | Takes survivors off a derelict: ours into the reserve, the enemy's as prisoners. |
| Tow (`orderTow`) | a ship with a repair bay (a tug) | Comes within 300 m, takes the derelict on a tow line (a critically damped spring that only pulls) and hauls it to a point. The tug's autopilot plans for the combined mass; no cruise drive with a tow. |
| Refurbish (`orderRefurbish`) | a tug | Tows the derelict into a yard's reach (the nearest friendly yard, or the one given). The yard holds it there, repairs it to full and recrews it from its reserve; it joins the yard's side. |
| Recycle (`orderRecycle`) | a tug | Tows it into a yard's reach. Survivors go to the reserve (or are taken prisoner); the yard strips it for its salvage plus a further 25% of its mass in metal (`kRecycleExtra`), at the depot rate, into its depot. Then it is gone, with no debris. |

A derelict already in a yard's reach is handed straight to the yard. `Totals` counts `revived`,
`captured`, `recycled`, `rescued` and `prisoners`.

## Front end

`get_ship_flags` gives 3 for a derelict and 4 for a broken-up ship. Derelicts are drawn as grey
hulls, regardless of fog of war (they are inert, like debris). The ship panel shows `derelict`,
crew or survivors. Event 6 is a break-up.

## Assumptions to confirm with Tim

- The break-up threshold (-50% structure), fighters always breaking up, 60% casualties at zero
  structure, and the ten-minute survivor half-life are first guesses.
- Derelicts are visible to everyone, without fog of war.
- Cargo survives aboard a derelict as salvage; a ship blown straight to debris loses it. A
  derelict brought back into service does not get its cargo back.
- Repair costs (3% of the mass for a whole structure), rates, reserve sizes and training rates,
  25% crew to run again, recycling worth half the ship's mass in all, and that only ships with a
  repair bay can tow.
- Prisoners are only counted for now.

### Playing it

`godot --path game -- --scenario=salvage` (E1 map): four frigates lie disabled east of home, two
ours and two theirs, with survivors aboard; the two Menders are group 1 and the mothership has
30 kt of metal. Guns are off so the scene stays calm.

| Key | Button | Then click | Who acts |
| --- | --- | --- | --- |
| K | Repair | a derelict or one of our ships | selected ships with a repair bay |
| L | Recrew | a derelict or one of our ships | selected ships with a crew reserve |
| Shift+L | | a derelict | selected ships with berths: rescue its survivors |
| Y | Refurbish | a derelict | the first selected repair ship tows it to the nearest yard |
| Shift+Y | | a derelict | the same, to recycle it |

Derelicts are drawn as grey hulls and markers. The ship panel shows crew (or survivors), the
reserve, the job and any yard work; the stats show derelicts, break-ups, crew lost, revived,
captured and recycled. Towing to an arbitrary point is in the sim and the script API, not on a
key yet.

### Scripts

`world.wrecks` lists every derelict (`id, side, role, x, y, z, vx, vy, vz, dist, length, health,
crew`); `me` has `crew, crew_max, reserve, berths, repair_rate, job`. Orders: `repair(id)`,
`recrew(id)`, `rescue(id)`, `tow(id, x, y, z)`, `refurbish(id [, yard])`, `recycle(id [, yard])`.
Like economy orders they wait while the player's order or a running job has the ship.
`game/data/scripts/tender.luau` (the Mender's default) recrews derelicts within 10 km when no
enemy is within 15 km: ours always, the enemy's while it has more than 50 spare crew.

Bindings: `order_repair`, `order_recrew`, `order_rescue`, `order_tow`, `order_refurbish`,
`order_recycle`; ship status has `reserve`, `berths`, `job`, `job_target`, `towing`, `towed_by`,
`yard_work`, `yard`. Events 7 (revived) and 8 (recycled).

## Next steps

- A tow-to-point command in the UI, and selecting a derelict to inspect it.
- Towing larger wreck sections, and crew numbers affecting how well a ship works.
