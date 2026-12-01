# Sensors v1

Two bands. Every ship sees with its own sensors; ships on the uplink chain also share what they
see (see `docs/uplink.md`). Radar, lidar and jamming come in M3. Code: `sim/src/battle_sensors.cpp`.

- **Visual.** A sensor module's `range` is how far it sees a 120 m frigate. Range scales with the
  square root of the target's length: the same sensor sees a 12 m fighter at about a third of it.
- **Thermal.** 1.5 times the sensor's range for a frigate at full burn (about 2.4 GW of heat),
  scaled by the square root of the target's heat. Heat is 10% of reactor output plus three
  times the power fed to the main engines, times how hard they are burning. A burning capital
  ship shows up across the map; a coasting one much less.
- **Running cold** (`C` in game, `run_cold()` in scripts) caps the reactors at 30% and shuts the
  engines and guns. Heat drops about fifty-fold (a frigate goes from 2.4 GW to 49 MW), so only
  close visual contact finds it. The ship drifts and turns on thrusters only.
- **Line of sight.** Occluders (asteroids, from the map in step 6) block both bands.
- **Tracks.** A pass runs every 6 ticks (5 Hz). A detected ship's track is fresh; one that is not
  re-detected keeps its last position and velocity for 30 s, dead-reckoned, then is dropped.
  Scripts see all known tracks; guns only fire at fresh ones.

In Godot, undetected enemies are hidden, and a lost track shows as a grey ghost marker where the
side thinks it is. `G` toggles a god view for debugging.

`sensor_test` checks the ranges, running cold, occlusion, track memory and that guns hold fire on
what they cannot see.
