# Newtonian flight

Code: `sim/src/battle_flight.cpp` (autopilot), `sim/src/battle_cruise.cpp` (cruise torch),
`sim/src/battle_collisions.cpp` (avoidance). Test: `tools/flight_test`.

Ships are rigid bodies in zero g with no drag. A ship keeps its velocity until its own engines
change it. Speeding up, braking, turning and killing sideways drift are all burns, and every burn
shows on thermal sensors.

## What a ship can push with

| Push | Strength |
| --- | --- |
| Main engines, along the nose | full thrust (`accel` in the design) |
| Reversed | half the main thrust, plus thrusters |
| Sideways or up and down | a quarter of the main thrust, plus thrusters |
| Turning | thruster torque, capped at 1 rad/s (fighters 3 rad/s, `max_turn_rate` in the design) |

## The autopilot

- **Speed cap.** A move order can carry a speed cap. With none, a short move uses the hull's
  combat speed (`cruise_speed` in the design). A long move uses the cruise drive's top speed.
  Scripts call `move(x, y, z, speed)`. Godot calls `order_move(ship, target, origin, speed)`.
- **Burn direction.** When a big change of velocity is needed, the ship turns its main engines
  onto it. It points at the target to speed up and flips end for end to brake (flip and burn). It
  swings sideways to kill drift. Small corrections use the thrusters and reversed thrust, without
  turning. The main engines hold fire until the nose is within about 25° of the burn, so a flip
  does not push the ship sideways.
- **Braking.** The ship plans to stop on 80% of its thrust, counting the time a flip takes from
  where its nose is now. At each corner of a path around rocks, it slows enough to swing onto the
  next leg.
- **Facing while braking.** Once on the stopping curve, the ship keeps its nose on the burn. A
  long move therefore ends stern first, facing back the way it came. That matters in a fight:
  stern armour is thin, and big guns traverse slowly.
- **No order.** A ship with no order burns to a stop. Running cold, it drifts instead.
- **Rams** fly at combat speed, or faster if the ship is already going faster. They never brake.

## Attack runs and hiding

- **Fly past, brake nose-on.** A flip-and-burn arrival shows the target the stern. So an attack
  order (or a script's `approach(id)`) from farther than three standoffs flies past the target,
  off to one side, and brakes beyond it. The braking burn then points the nose and bow guns at the
  target. Then it circles (below). A shorter attack closes from its own side.
- **Run speed.** An attack run arrives at a speed the ship can shed within about one and a half
  standoffs (farther out, whatever covers the distance in five minutes), so it ends in a fight
  rather than a pass at kilometres a second.
  `Battle::shipFlyPast` and Godot's `fly_past` tell which.
- **Hide.** `Battle::orderHide` (Godot `order_hide`, key O; scripts `hide()`) flies the ship to the
  far side of the nearest rock big enough to cover it from the nearest known enemy, and keeps it in
  the rock's shadow as the enemy moves. Rocks block every sensor band, so a hidden ship that also
  runs cold drops off every sensor but grav, which feels mass through rock (docs/sensors.md). Move, stop, attack and ram orders end it. With no enemy
  known or no rock, the order is refused.
- **Dodging.** Missile and slug evasion (docs/weapons.md) jinks in all three axes.

## Circling and bringing guns to bear

- **Circling.** In range, an attack order (or a script's `orbit(id, radius)`) circles the target
  instead of parking: by default at 70% of `fight_range`, the range at least 60% of the aimed
  firepower reaches, and outside the traffic rule's safe distance. Speed is what the side
  thrusters can bend into the circle, up to 90% of combat speed. Each ship's circle has its own
  tilt, so a group surrounds the target in three dimensions. A rock in the way reverses it. Ships
  move with the target only up to combat speed, so two circling each other do not drift away.
- **Facing.** With an enemy within 1.3 times its longest aimed gun, a ship yaws and pitches to
  present the side that brings the most working, loaded guns to bear (re-chosen once a second, ties
  to the bow). This applies parked, circling or coasting. It does not while braking, cruising,
  running cold, hiding or on hold fire.
- **Dodging in a fight.** With guns on an enemy, jinks and corrections go on the thrusters. The hull
  only swings away for a burn beyond combat speed, or to dodge a missile or slug.
- `Battle::shipOrbiting`, Godot `get_ship_orbits`. Test: `tools/firing_test`.

## Cruise drive (a torch)

Any move order farther than 30 km, with no speed cap at or below combat speed, uses the drive.

1. **Spool, 8 s.** The ship keeps flying normally. Its guns are off, and it runs at three times
   its full-burn heat.
2. **Burn.** The drive boosts the main engines to 50 m/s² (about 5 g), whatever the hull. The
   crew's g tolerance holds the burn to about 3 g unless the ship is on an emergency burn. The
   autopilot's top speed becomes 10 km/s. The ship stays in the physics world: it can be shot,
   it can collide, and it wakes debris. Burning flat out, it glows at 25 times its full-burn heat.
   Coasting with the drive engaged, it is three times that heat.
3. **Brake.** The ship flips and brakes on the torch. The drive disengages once the ship is within
   30 km of the target and slow enough for its own engines to finish the stop.

The drive cuts out at once if the engines fail, the ship runs cold, or a stop, ram or short move
order arrives. The ship keeps whatever speed it had. To go dark at speed, burn and then run cold.

Fighters' own engines (200 m/s², about 20 g) beat the torch, so they never spool it.

| Trip | Time | Top speed |
| --- | --- | --- |
| Frigate, 300 km | about 4 min | about 2.8 km/s (held to 3 g) |
| Capital ship, 150 km | about 3 min | about 1.7 km/s |

## Crew g-limits

Each crewed hull has a g tolerance, the acceleration its crew can take indefinitely. It is set by
`g_tolerance` in the design file, or else by role:

| Role | Tolerance |
| --- | --- |
| Fighter | 25 g (one or two crew in acceleration couches) |
| Corvette | 4 g |
| Frigate, cruiser, support ships | 3 g |
| Capital ship | 2.5 g |
| Unmanned (drones) | no limit |

- **Autopilot.** It never plans or burns harder than the tolerance, so normal flight costs no
  lives.
- **Emergency burns.** `Battle::setGLimit(ship, k)` raises the limit to k times the tolerance.
  Godot calls it with `set_g_limit` (an order that travels the uplink), and scripts with
  `g_limit(k)`. Scripts can read `me.g`, `me.g_tolerance` and `me.g_limit`.
- **Casualties.** Above the tolerance, crew die at 2% of the crew a second at twice the
  tolerance, and four times that at three times it. The rate grows with the square of the excess.
  A frigate on the torch at about 5 g for 90 s loses about half its crew. A ship that loses its
  whole crew is disabled, like any crewless ship. `Totals::gDeaths` counts these deaths.
- **Fighters** are built for hard manoeuvres: one or two crew in acceleration couches, engines of
  about 20 g and thrusters that turn the ship end for end in about a second. A fighter pulls about
  21 g on an about-face; a frigate takes four seconds.
- **Not yet counted:** g from collisions and rams, and injuries short of death.

## Traffic

Avoidance (docs/collisions.md) still dodges sideways, and the smaller ship gives way. A ship faster
than its combat speed looks ahead far enough to stop, as far as its braking allows. If it cannot
slide clear in time, it slows down instead: the slower ships ahead could never get out of its way.

## Heat

The main engines' heat scales with the throttle. Thrusters add up to 15% of the main engines'
full-burn heat while turning or pushing sideways. See docs/sensors.md for how heat turns into
detection range.

## Physics notes

- **Speed limit.** Box3D's default speed limit is 400 m/s, and it was silently bleeding momentum.
  The world now allows 40 km/s. `Battle::kMaxSpeed` (30 km/s) is the game's sanity limit.
- **Mass scale.** Box3D inverts each body's inertia through a float determinant. For cruisers and
  capital ships that determinant overflows, and Box3D returned a zero inverse: those ships could
  never rotate. PhysicsWorld now keeps every mass inside Box3D at 1e-7 of the real one and scales
  forces and torques to match. Motion is unchanged, and the rest of the game sees real kilograms.
