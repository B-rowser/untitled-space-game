# Sensors v1

Two bands. Every ship sees with its own sensors; ships on the uplink chain also share what they
see (see `docs/uplink.md`). Radar, lidar and jamming come in M3. Code: `sim/src/battle_sensors.cpp`.

- **Visual.** A sensor module's `range` is how far it sees a 250 m frigate. Range scales with the
  square root of the target's length: the same sensor sees a 15 m fighter at about a quarter of it.
- **Thermal.** 1.5 times the sensor's range for a frigate at full burn (about 22 GW of heat),
  scaled by the square root of the target's heat. Heat is 10% of reactor output plus three
  times the power fed to the main engines, times how hard they are burning. A burning capital
  ship shows up across the map; a coasting one much less.
- **Running cold** (`C` in game, `run_cold()` in scripts) caps the reactors at 30% and shuts the
  engines and guns. Heat drops about fifty-fold (a frigate goes from 22 GW to about 0.4 GW), so only
  close visual contact finds it. The ship drifts and turns on thrusters only: with no order it
  keeps its velocity rather than braking, so the way to move quietly is to burn, go cold and coast.
  A warm frigate at constant speed is not much hotter (about 1.5 GW); burning and the cruise drive
  are what give a ship away.
- **Cruise drive.** Spooling triples a ship's full-burn heat. Cruising is 25 times it: a cruising
  frigate shows on a capital ship's thermal from about 900 km.
- **Line of sight.** Occluders (asteroids, from the map in step 6) block both bands.
- **Tracks.** A pass runs every 6 ticks (5 Hz). A detected ship's track is fresh; one that is not
  re-detected keeps its last position and velocity for 30 s, dead-reckoned, then is dropped.
  Scripts see all known tracks; guns only fire at fresh ones.

In Godot, undetected enemies are hidden, and a lost track shows as a grey ghost marker where the
side thinks it is. `G` toggles a god view for debugging.

`sensor_test` checks the ranges, running cold, occlusion, track memory and that guns hold fire on
what they cannot see.
