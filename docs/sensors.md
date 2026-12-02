# Sensors

Six bands, emission control, jamming and tracks you can doubt. Every ship senses with its own
modules. Proximity groups pool what their transmitting members sense, and the group holding the
mothership is the side's picture (see `docs/uplink.md`). Code: `sim/src/battle_sensors.cpp`.
Test: `tools/sensor_test`.

## Bands

Sensor modules carry a `band` (`passive` by default, `radar`, `lidar` or `grav`); the jammer is its
own module type. Each band's reach is the module's `range` scaled by the target's signature.

| Band | Bit | Module | Sees | Reach | Error (of distance) | Class |
|---|---|---|---|---|---|---|
| Visual | 1 | passive | size | `range` × √(length / 250 m) | 0.05% | yes |
| Thermal | 2 | passive | heat | 1.5 × `range` × √(heat / 22 GW) | 0.3% | no |
| Radar | 4 | radar, EMCON 0 | size × radar cross-section | `range` × √(length / 250 m) × RCS^¼ | 0.2% | yes |
| Lidar | 8 | lidar, EMCON ≤ 1 | the gun target only | `range` | 0.02% + 1 m | yes |
| EM | 16 | passive | radar, jammers, uplink chatter, lidar painting you | emission × √(passive range / 40 km) | 8% | no |
| Grav | 32 | grav, every 5 s | mass × (acceleration + 0.5 m/s²) | `range` × √(signal / frigate at full burn) | 5% + 1 km | no |

- **Visual and thermal** are as before: running cold cuts heat about fifty-fold; burning and the
  cruise drive give a ship away (cruising is 25 times full-burn heat).
- **Radar** finds hulls far beyond the eye, but a pinging radar is heard on EM at twice its range.
  Hulls can carry `radar_cross_section` (default 1) for shaping and coatings.
- **Lidar** paints whatever the guns are on (the attack target if there is one). It is precise and
  it is a laser's lock-on: `Battle::locked(ship, target)`. The painted ship hears it on EM.
- **EM** is passive listening. Emissions, as the range a frigate's passive sensor hears them at:
  radar 2 × its range (EMCON 0), uplink chatter 0.1 × the uplink range (EMCON ≤ 1), jammer
  3 × its range. EM gives a rough bearing: an 8% error and no class.
- **Grav** ignores asteroids and nebulae but updates only every `kGravEvery` (5 s) and is coarse.
  Big hulls under thrust and cruising ships stand out; a small ship drifting is nearly invisible.

Asteroids (occluders) block every band but grav. Nebulae attenuate visual, radar and lidar with
their visual factor, thermal and EM with their thermal factor.

## Emission control (EMCON)

| Level | Radar | Lidar | Jammer | Uplink |
|---|---|---|---|---|
| 0 | on | on | allowed | full |
| 1 (default) | off | on | off | full |
| 2 | off | off | off | receive only: takes orders and the fleet picture, shares and relays nothing, no chatter |
| 3 | off | off | off | off: silent, runs on its script |

EMCON is separate from running cold (heat). Hiding properly is both: EMCON 2 or 3 and cold.
`Battle::setEmcon`, `setJamming`; scripts `emcon(level)`, `jam(on)`, `me.emcon`, `me.jamming`.

## Jamming

An active jammer (EMCON 0, `setJamming`) screens friendly ships within its range from enemy radar
(reach × 0.35) and lidar (× 0.6), and enemy ships within its range find their own radar, lidar and
uplink links degraded (uplink reach × 0.25). It is the loudest thing on EM.

## Tracks

A side's track on a ship has the bands it was sensed on, an error (the best band's), whether its
class is known (visual, radar or lidar), and a position that is off by up to that error in a
direction that wanders every 4 s. Guns aim at the track, so a heat- or EM-only track at range
misses; `default.luau` closes in on tracks with more than 100 m of error. Scripts see `error`,
and `role` is `"unknown"` (length 0) when the class is not known. A track not refreshed is kept
30 s, dead-reckoned, then dropped. Guns fire only at fresh tracks.

## Hull fit

Not every hull carries every band (`tools/gen_ships.py`, `ACTIVE`):

| Hull | Bands |
|---|---|
| Fighter, drone, harvester, transport, tender | passive only |
| Corvette | + radar 80 km (a picket) |
| Frigate | + lidar 15 km |
| Cruiser | + radar 150 km, lidar 30 km, jammer 15 km |
| Capital | + radar 250 km, lidar 45 km, grav 300 km |

A laser mount also paints its own target out to its range, so a corvette's laser can lock. A
stealth hull (low radar cross-section, cold, fast, light) comes later. `default.luau` leaves
unclassified contacts (heat, EM or grav only) alone beyond 20 km.

## Sensors and weapons

Weapons act on what the ship senses, not on the truth:

- **Missiles and slugs** are small. Each sensor pass works out who senses each missile (by eye at
  6 m, on radar, and on heat: a burning motor is hot, a coasting one is not). A slug (1 m, cold) is
  seen by eye a few km out. A ship knows of a missile if it sees it, its proximity group pools it,
  or (linked and listening) the fleet does. `Battle::missileSeen`, `pointSensed`.
- **Threats** (`Battle::threats`, scripts' `me.threats`) list only those: missiles aimed at the
  ship, slugs on a line through it, and `laser` (kind 2): an enemy lidar painting it.
- **Point defence and EM** engage only missiles the ship knows of; each mount takes one at a time,
  so a big salvo still saturates them.
- **Missile seekers**: `Battle::seekerReach(target)` is `kSeeker` (10 km) for a frigate-sized hull
  on radar or a frigate at full burn on heat, scaled like the bands above (√length × RCS^¼, √heat);
  a friendly jammer cuts the radar part. A fighter is seen only about 2.4 km out. Beyond it the
  missile steers on its side's track; with neither it flies straight on. Launchers hold fire when
  the seeker reach is under `kSeekerMinLock` (3 km).
- **Lasers** lock only while the ship's lidar paints the target (`Battle::locked`).

## Own signature

`Battle::signature(ship)` is how far reference enemy sensors would pick the ship up in open space
right now: a frigate's eye and heat sensor (40 km), a cruiser's radar (150 km), a frigate's EM
listening and a capital ship's grav sensor (300 km). `Battle::spottedBy(ship)` is the bands the
other side's fleet picture has it in on the latest pass (0: not seen).

## Godot

- `get_tracks`: bands carry +64 when the class is known; the last float is the error in metres.
- `get_ship_status`: `emcon`, `jamming`, `radar_range`, `lidar_range`, `grav_range`, `jam_range`,
  `emission`.
- `get_sensor_reach`: adds `radar`, `lidar`, `grav`, `jam`.
- `set_emcon(ship, level)` and `set_jamming(ship, on)` go over the uplink like other orders.
- `get_ship_detections(ship)`: what that ship senses itself, with band bits.
- `get_ship_status` also has `sig_visual`, `sig_thermal`, `sig_radar`, `sig_em`, `sig_grav` (m) and
  `spotted` (bands).

In play:

- **EMCON**: Shift+C or the EMCON button steps the selection through 0 to 3 (Shift+click goes
  back); the button shows the level. **Jam** (shown for ships with a jammer) starts or stops jamming
  and sets EMCON 0 or back to 1. Both are uplink orders.
- **Ship panel**: EMCON, heat, the signature loudest first ("enemy picks it up at: ..."), and
  SPOTTED with the bands, or "not seen by the enemy".
- **Contacts**: a contact seen by eye, radar or lidar is classified (red ring, class, bands).
  One seen only on heat, EM or grav is an orange blip of unknown class: no hull is drawn, the
  marker sits at the track position, and a ring shows how far off that may be (when it is wider
  than the marker). Its tag reads "unknown (heat)  ±3.2 km". Clicks pick it where it is shown.
- **Relays**: a ring at each subspace relay, coloured by who holds it, with its range in sensors
  view and a tag ("ours: no order delay within 50 km", "enemy", "free").
- Test: `game/tests/stealth_test.gd`, in CI.
