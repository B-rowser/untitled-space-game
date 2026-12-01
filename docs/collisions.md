# Collisions

Code: `sim/src/battle_collisions.cpp`. Test: `tools/collision_test`.

## Avoidance

Every tick, each ship predicts its closest approach to every other ship. It uses the velocity it
wants and the other ship's current velocity, and looks ahead 3 to 20 s.

If they would pass closer than `0.6 × (both lengths) + 20 m`, it adds a dodge away from the
predicted closest point. The dodge can be sideways, up or down. It is as fast as needed to open
the gap in time, capped at cruise speed.

The dodge is weighted by the other ship's share of the pair's mass, so the smaller ship gives
way. A fighter crossing a capital ship's path swerves, and the capital ship drifts about a metre.
A ship that is being rammed puts its full effort into getting out of the way.

Avoidance is a setting (`Settings::avoidance`) so tests can turn it off.

## Ramming

`orderRam(ship, target)` sends the ship into the target. In Godot, press R with ships selected
and the cursor on a visible enemy. Scripts use `ram(id)`.

While ramming, the ship:

- flies at cruise speed with no braking,
- aims at the lead intercept of its side's track of the target,
- turns off avoidance against that one ship.

The order clears when any of these happens:

- the two ships touch,
- the track is lost,
- a move or stop order is given.

A player ram outranks the script, like a move order.

## Impact damage

Box3D resolves the collision itself, including bounce and spin. Each ship-to-ship contact faster
than 3 m/s becomes a hit on both ships:

- **Energy.** `E = ½ μ v²`, where μ is the reduced mass and v is the approach speed.
- **Split by size.** Each ship takes the share `L_other / (L_self + L_other)`, so the smaller
  ship takes more.
- **Damage.** `structure_max × (share × E / own mass) / 1500 J/kg`. All of it comes off
  structure, and the hit also damages modules.
- **The hit itself.** It enters at the contact point through face armour, along the same path as
  a gun round. Penetration is `5 mm × sqrt(J/kg)`, so a hard hit reaches the modules behind the
  armour.

| Case | Result |
| --- | --- |
| Fighter rams a capital ship | Fighter destroyed, capital loses under 0.01% |
| Corvette rams a crossing frigate | Corvette destroyed, frigate loses about 4% |
| Two frigates head-on at cruise | Both destroyed |

There is no ram bonus. A thick bow is what makes a ship a good ram.

Not yet: debris and wreck contacts do no damage. That comes with the map step.
