# Weapons and defences

Tim's design (2026-12-01): three weapon families, each strong against a different defence, limited
arsenals that restock out of combat, and hit chances that come from how ships actually move.
This file is the plan and the reference for what is built. Lines marked **(assumption)** are my
reading of the design and are open for Tim to change.

## The triangle

| | Shields | Hull (armour + structure) | Point defence / EM |
| --- | --- | --- | --- |
| **Energy** (laser, plasma, radiation) | blocked | good | n/a |
| **Kinetic** (point defence, cannon, railgun, mass driver) | partly blocked | resisted by armour | n/a |
| **Missiles** (conventional, nuclear) | pass straight through | full damage | shot down, unless saturated |

- **Shields** are a pool of points around the whole ship, fed by shield generator modules. While a
  generator is up (alive and powered) the pool regenerates after a short pause with no hits. If
  every generator is down the pool collapses and stays down. Bigger ships carry more generators.
- **Hull** is the existing face armour (mm) plus structure HP. It never regenerates; only the
  mothership or a dedicated repair ship will fix it (repair is not built yet).
- What a shield takes from each shot, before the rest reaches the hull:

| Weapon | Shield absorbs | Shield points lost per HP absorbed | Then, on the hull |
| --- | --- | --- | --- |
| Laser | 100% | 1 | Ray through armour and modules, like a round |
| Plasma | 100% | 2.5 (it hammers shields) | Mostly structure, shallow; splashes onto nearby ships |
| Radiation | 100% | 1 | Ignores armour and structure; damages modules on its path, life support x3 |
| Cannon, point defence | 40% | 1 | Armour and penetration as before |
| Railgun | 25% | 1 | Armour and penetration, very high penetration |
| Mass driver | 10% | 1 | Huge damage and penetration |
| Missile | 0% | - | Blast on the hull, ignores face armour |

  **(assumption)** The percentages and the 2.5 are my numbers. "Kinetic not as well" became 40%
  for cannons and less for faster, heavier rounds.

## Weapons

All weapons are `gun` modules with a `kind` (the old guns are `cannon`).

- **Laser** (energy): an instant beam that does powerful hull damage, but only after a **lock-on**.
  Shields soak lasers until they run out, so enough lasers overwhelm them. The mount builds a lock on its
  target while the ship's lidar paints it (`Battle::locked`; a laser mount is a lidar of its own
  range, and lidar is off at EMCON 2 and up), in range and in line of sight; losing the paint or
  changing target resets it. The painted ship hears the lidar and jinks. Lock time grows with the target's angular rate across the mount's view,
  (lock time x (1 + crossing rate / 0.05 rad/s)), so a fighter jinking close in takes longer to
  lock than one flying straight. Once locked the beam
  cannot be dodged, which is why lasers are the anti-fighter weapon.
- **Plasma** (energy): a slow bolt (like a round, but slow) that bursts on its target and damages
  every ship within its splash radius, friendly ones too. Shields stop it completely, but it drains
  them fast.
- **Radiation** (energy): short-range projector. Fully blocked by shields; through bare hull it
  hurts internals, mostly **life support**.
- **Cannon** (kinetic): the M1 guns. Fighters, corvettes and wing guns keep them.
- **Point defence** (kinetic): fast, short-ranged, small rounds. It prefers missiles, then fighters.
- **Railgun** (kinetic): long range. Each shot needs a charge-up (3 s cruiser, 5 s capital) once
  loaded and on target, then a very fast round (15 to 20 km/s) that only moving away can dodge.
  Very high penetration; reloads slower than a laser. Aimed at a module type (`setTargetModule`),
  railguns and lasers hit the nearest such module instead of the centre, which wrecks it fast.
- **Mass driver** (kinetic): throws a big slow slug (a chunk of asteroid). Easy to sidestep for a ship
  that sees it coming and can accelerate; devastating to a slow capital ship, or to a ship going too
  fast to change course in time.
- **Missile launcher**: missiles are steered bodies with fuel, thrust and a turn limit, guided by the
  launching side's track over the datalink, and by their own seeker once the target is within
  its reach (small, cold ships are hard to see; jamming cuts it); with neither they fly straight
  on. Launchers do not fire at a target the seeker would only see at the last moment, so fighters
  are left to guns and lasers. They have HP and a radar size, so point defence and EM defences can
  shoot them down, but only the missiles they sense (docs/sensors.md). A defender can only kill so many a
  second, so a big enough salvo gets through. Payloads: **conventional** (blast on contact or
  proximity) and **nuclear** (huge blast radius, hurts everything in it). A nuclear warhead costs
  gas and metal from a depot (`Battle::spend`) each time one is loaded.
  - Tim (2026-12-01): a **nuclear** warhead must detonate past the shields: on direct contact just
    before detonation, or once the shields are down. Its radiation, EM and blast components hit
    shields, hull and every module's health. Shields mitigate a share: if they take 70% of the total,
    hull and modules take 30%. **(assumption)** The share the shield takes is its charge fraction
    (a full shield takes most of it, an empty one none), unless the missile touched the hull first.
  - **Conventional** warheads damage the hull and the modules close to where they hit.
- **EM defence**: a short-range pulse that kills every missile in its radius, recharging between
  pulses. **(assumption)** EM as an offensive weapon (knocking out ship electronics) waits until after
  missiles.

## Arsenals

Each ship has three ammunition pools: **energy** (charge), **kinetic** (rounds) and **missiles**.
Every shot draws from its family's pool, and an empty pool silences that family. A ship is out of
combat when it has not fired or been hit for 20 s; then its pools refill: energy in about 20 s,
kinetic in about 2 minutes, missiles in about 5 minutes. **(assumption)** Restocking is free; only
nuclear warheads cost resources. Energy weapons also need reactor power, as all guns do now.

## Life support

A new `life_support` module on every crewed hull. A ship with no working life support keeps running
its current script and last order, but takes no new player orders (`Battle::command` and
`playerCanCommand` refuse them). **(assumption)** It still shares its sensors over the uplink, since
that is automatic.

## Movement and evasion

Hits are not dice rolls. Rounds, plasma bolts, slugs and missiles fly real paths against ships that
really move, so:

- small, agile ships are hard to hit with rounds and missiles (they leave the lead point, and
  out-turn a missile at the end);
- lasers ignore that once locked, but the lock is slower on a fast-crossing target;
- slow, big ships cannot leave the path of a mass-driver slug, and a ship at high speed cannot turn
  away in time.

Ships also **evade**: a ship that sees an incoming missile or slug, or is under fire, adds a jink
(a deterministic sideways burn that changes every few seconds) to its steering, on top of collision
avoidance. Scripts see incoming threats and can turn evasion on or off.

## Status

Step 1 is built: `kind` on gun modules, shield and life support modules, arsenals, laser lock-on,
railgun charge-up and module aim, plasma splash, radiation, point defence preferring small craft.
`tools/weapon_test` checks each rule. Balance calls made so the M1 flank gate still passes: capital
railgun and laser range 35 km (same as its cannons; at 50 km a stationary mothership outguns one
that advances), capital shield 20,000 points at 300 a second, capital railgun 450 mm penetration.

Step 2 is built too: missile launchers fire conventional missiles on their own (`kind: missile`);
nuclear warheads only on an order (`loadNuke` pays 4,000 t gas and 6,000 t metal from the ship's
depot or its mothership's; `launchNuke`). Point defence engages missiles first, then small craft;
EM projectors (`kind: em`) pulse when missiles come within range. A conventional warhead takes half
its damage off the structure and hits modules within its blast; shields and armour do not help. A
nuclear one does 150,000 HP at ground zero over 3 km; the shield takes a share equal to its charge
unless the warhead touched the hull, and what gets through hits the structure and every module.
Balance calls for the M1 gate: capital missiles 5,000 HP and 20 km reach, frigates 800 HP and 15 km,
four missiles per frigate; the gate's naive flank no longer has to be wiped out (four frigates with
point defence and missiles can now beat the hunters), only to achieve no clear win.

Step 3 is built: the **mass driver** (`kind: mass_driver`, cruisers) throws a 600 m/s slug;
`Battle::threats` warns a ship of missiles aimed at it, slugs on a line through it and enemy lidar
painting it, as far as it or its group can sense them (a slug is seen only a few km out), and ships
**evade** by default: off a slug's line at full sideways speed, or a jink across a missile's line
(or for 4 s after being hit) that changes direction every 3 s. Scripts and the Godot extension can
read shields, ammo and threats and set evasion, module targeting and nukes. Capital ships carry no
mass driver for now: with one, the M1 gate's mothership duel flipped.

The M1 playtest gate now measures the flank by what it does, not who wins: who wins the whole
battle had become a coin toss that flipped with any weapon change and differed between MSVC and
Linux. Per Tim (2026-12-02) it has no "who wins" or damage checks at all: it checks the flank's mechanics
(never seen, strikes, order lag, naive flank seen far out) and prints the outcomes.

## Build steps

1. **Damage model and arsenals**: weapon kinds; shield generator and life support modules; ammo pools
   with out-of-combat restock; lasers with lock-on, plasma with splash, radiation, point defence and
   railguns; refit the five combat hulls; `weapon_test` in CI; HUD shows shields and ammo. Keep the
   M1 playtest gate passing.
2. **Missiles and missile defence**: launchers, guided missiles, point defence and EM pulse against
   them, saturation, nuclear payloads paid for from a depot.
3. **Mass driver and evasion**: slugs, threat warnings, evasive jinking, script API for weapons,
   threats and evasion.
4. **Front end**: beams, bolts, missiles and shield hits drawn; arsenal and shield bars in the HUD.
