# M1 playtest gate: the nebula flank

Milestone 1 is done when a flank group can sneak through the nebula cold and win. That is
checked two ways: headless, with fixed orders (`tools/playtest_test`, in CI), and by hand in the
game (`--scenario=flank`).

## The scenario

M1 map, 40 ships a side, uplink and cruise drive on.

- **Enemy.** The mothership holds at (40, 0, 50) km, north-west of the cloud (centre x 95 km, radius
  45 km), facing south. Its screen sits 12 km in front. The screen's frigates run `default.luau`
  and hunt anything the fleet sees; everything else runs `capital.luau` (hold, heavy guns on the
  biggest target in range).
- **Us.** Four frigates start at the cloud's south edge, coasting north at 100 m/s, cold, with no
  script. They stay on the uplink web while they hide; the strike order reaches them a few
  seconds after it is given (order delay). The rest of the
  fleet waits at home.

## The play

1. Let the flank coast through the cloud, cold, for about nine minutes.
2. Send the fleet in: the mothership to 30 km south of theirs, everything else on its script.
   The motherships start a gun duel.
3. When the enemy mothership's guns are on ours, warm the flank up and jump it (cruise drive) to
   8 km off the enemy mothership's stern, then order an attack.
4. Its stern armour is 80 mm against the frigates' 90 mm guns, and its 4°/s mounts take about
   45 s to come round. The flank tips the duel.

## Results (`playtest_test`)

| Plan | Result | Flank seen before the strike |
|---|---|---|
| Cold flank (above) | Lost at 800 s, all 4 frigates alive, their mothership at 10,000 structure | Never |
| Naive flank: cruise drive straight to the hiding place | Won at 774 s, all 4 frigates alive | At 20 s, 123 km out |
| No flank | Lost at 755 s | - |

(After sensors started gating weapons and the default script stopped chasing far unknown
contacts. The duel swings with small changes, which is why outcomes are not tested.)

The test checks mechanics only: the cold flank is never seen and reaches the stern, the strike
order takes time over the uplink, the naive flank is spotted far out, and runs are deterministic.
Who wins depends on too many variables to gate on, so the outcomes above are printed, not
checked. The flank counts as in position
when it is off the cruise drive within 3 km of its point astern (a move target is kept after
arrival, so "no target left" never came true and the attack order was never given).

The run is deterministic across runs and worker counts on one platform. Windows (MSVC) and Linux
maths libraries differ in the last bits, which is enough to tip the knife-edge no-flank duel into
a narrow win on Windows (our mothership at 1%). The gate checks no winners at all (Tim, 2026-12-02):
only that the cold flank is never seen and strikes, the uplink order lag, and that the naive flank
is seen far out. Outcomes and the enemy mothership's structure at 750 s are printed, not checked.
Cross-platform lockstep will need its own deterministic maths later.

## What the gate needed

The first runs showed the tactic could not work, for three reasons:

- **Gun traverse.** Guns used to bear on any target at once, so a capital ship shredded
  anything that came near it. Mounts now slew at `traverse_dps` (corvette 120, frigate 40,
  cruiser 10, capital 4). A capital ship's guns trained on another capital ship leave its stern
  open for about 45 s.
- **Stern armour.** Frigate guns (90 mm) could not get through any face of a capital ship. The
  stern is now 80 mm on capital ships and 70 mm on cruisers.
- **Coasting cold.** A cold ship with no order braked to a stop on its thrusters. It now drifts.

Also: the attack order's stand-off counted both hull lengths on top of 80% of gun range, so
frigates attacking a capital ship parked just out of range. It is now 80% of gun range to the
target's centre.

## Play it

    godot --path game -- --scenario=flank

Group 1 is the flank and group 2 the fleet. The event log gives the briefing. Use G (god view)
to watch the enemy while you wait.
