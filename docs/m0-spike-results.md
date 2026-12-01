# M0 spike results

Run on 1 Dec 2026 in a 4-core Linux cloud VM (GCC 13, Release, SSE2), Box3D v0.1.0.
30 Hz tick, 4 sub-steps, zero gravity, 900 ticks (30 s) unless noted. Timings are from a shared
cloud machine, so treat them as rough; a desktop should be faster.

## Verdict

Box3D can carry the simulation. 300 ships plus 10,000 debris pieces fit in a 30 Hz tick with
room to spare once multithreaded, runs are bit-identical across repeats and thread counts, and
region handover works. Two things need our own code: debris never goes to sleep in zero-g on
its own, and cross-platform determinism is still unproven until CI runs on Windows and macOS.

## Numbers

| Scenario | Bodies | Workers | Step avg (ms) | p95 (ms) | Max (ms) |
| --- | --- | --- | --- | --- | --- |
| Fleet: 300 ships, 12 m to 1.5 km, crossing | 300 | 1 | 0.71 | 0.78 | 1.81 |
| Debris: 10,000 rocks expanding from a wreck | 10,000 | 1 | 8.37 | 9.72 | 24.5 |
| Debris | 10,000 | 4 | 4.19 | 5.07 | 50.6 |
| Fleet + debris | 10,300 | 1 | 9.86 | 11.98 | 18.2 |
| Fleet + debris | 10,300 | 4 | 4.76 | 5.95 | 15.1 |
| Fleet + debris, 300 ticks | 30,300 | 4 | 15.99 | 18.96 | 24.4 |

Budget from the design doc is under 10 ms for the whole sim tick. Fleet + 10,000 debris uses
about half of that on 4 workers. 30,000 pieces in one region is over budget on this machine.

## Findings

1. **Ship scale is fine for rigid-body motion.** A 1.5 km capital (about 3 million t) and 12 m
   fighters (about 1 t) share one world with no blow-ups (all states finite), and contacts
   between them produce hit events. Setting Box3D's length unit to 10 instead of 1 made no
   performance difference. This spike has no metric for contact quality (overlap, jitter), so the
   unit choice is still open; it needs a visual check once we have a viewer. Keep 1 for now.
2. **Debris does not sleep.** Even with linear damping 2.0, about 9,980 of 10,000 rocks were still
   awake after 30 s, because their spin is barely damped and zero-g gives nothing to settle on.
   Damping still cut step cost by about a third (fewer fast movers). We need our own rule, for
   example: debris far from ships and slower than a threshold gets frozen (velocity and spin
   zeroed so Box3D sleeps it) or moved to cold storage.
3. **Determinism holds on one machine.** Two identical runs, and runs with 1 and 4 workers, gave
   the same final state hash (`3d83cd2503133a9b` for units=1). The CI workflow compares this
   hash on Windows, Linux and macOS; that result decides whether lockstep multiplayer is viable
   without extra work (compiler floating-point flags are the likely risk, especially FMA on ARM).
4. **Region handover works.** A ship flown 30 km through three region worlds, handed over twice by
   destroying and recreating its body, stayed within 0.3 mm of the exact path. The three worlds
   were stepped on three threads at once. A single world with its origin at 0 was also accurate
   here (1.1 mm at 30 km), but that test has no forces or contacts, so it does not prove float
   precision is fine far from the origin. Regions stay the plan.
5. **Occasional slow steps.** Max step time is 2 to 10 times the average (up to 50 ms once with
   4 workers). It could be the shared VM or broad-phase rebuilds; profile on a desktop before
   worrying.

## Still to do in M0

- Cross-platform hash comparison (CI, Windows and macOS).
- Embed Luau with an instruction budget.
- Godot GDExtension wrapping `usg_sim`, with a viewer to judge contact quality and unit scale.
- Debris freeze rule, then re-measure sleeping counts and cost.
