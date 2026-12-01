# Debris catalogue prototype results

Run on 1 Dec 2026 in a 4-core Linux cloud VM (GCC 13, Release), Box3D v0.1.0 built with
double-precision positions. 30 Hz tick, 4 sub-steps, zero gravity.

## Verdict

It works. One million debris pieces are kept forever at about 0.13 ms per tick, ships never pass
through a piece that wasn't woken in time, pieces that are woken and put back stay on their
exact path, and the whole run is bit-identical when repeated. Box3D only ever holds the few
hundred pieces near ships.

## Setup

- 1,000,000 rocks (0.5 to 5 m) drifting at 0.5 to 30 m/s through a 40 km cube.
- 24 ships (12 m to 450 m) on straight runs across it at 60 to 220 m/s for 2 minutes.
- Every 0.2 s each ship asks the catalogue which cold pieces will enter its activation bubble
  (ship radius + 250 m) over the next 0.7 s, and those are woken into Box3D at their exact state.
- Awake pieces more than 600 m (plus ship radius) from every ship are written back and removed.

## Numbers

| Measure | Result |
| --- | --- |
| Catalogue work per tick | 0.13 ms average, 2.2 ms worst |
| Box3D step | 0.21 ms average, 4.2 ms worst |
| Pieces awake in Box3D at once | 281 peak, of 1,000,000 |
| Wakes and sleeps over 2 minutes | 4,074 each |
| Pieces hit by ships | 15 (their new paths are kept) |
| Missed collisions (cold piece inside a ship) | 0 in 120 brute-force audits |
| Drift of woken-and-slept untouched pieces | 0.04 mm worst, over 3,678 pieces |
| Catalogue memory | 119 MB (88-byte record + path index) |
| Path index build | 241 ms, on a worker thread every 30 s |
| Determinism (two full runs) | identical hashes for catalogue and world |

## What the testing caught

1. **A real bug.** The first full run had 9 missed collisions. A piece put to sleep on the exact
   tick a new index snapshot started was in neither the snapshot nor the "recently changed" list.
   Fixed with a one-character boundary change; the audit now runs in CI on every push.
2. **A 45 ms stall** every 30 s from copying a million records for the background index build.
   The copy is now a slim 48-byte snapshot spread over 15 ticks; worst catalogue tick is 2.2 ms.
3. **Centre of mass versus body origin.** Box3D's velocity is the centre of mass's, while its
   position is the body origin's. Rocks have an off-centre mass, so storing one and restoring the
   other bent paths by a few centimetres per second of spin. The catalogue now stores the centre
   of mass (`PhysicsWorld::createHullAtCenter` and `centerState`).
4. **Float positions drift.** With single-precision Box3D, pieces that spent a few seconds awake
   came back up to 17 cm off their true line, even near the origin; per-sub-step rounding of
   position adds up. Box3D's double-precision mode removes it (0.04 mm) for about 4% more step
   time in the M0 fleet test (4.97 ms versus 4.76 ms). **Double precision is now the default**
   (`USG_DOUBLE_PRECISION=ON`).

## Not covered yet

- Gravity wells (pieces would need a numerical update instead of a straight line).
- Dense fresh wreck clouds, where cold pieces would hit each other; the plan keeps those hot until
  they have spread out.
- Splitting the field into region worlds; this prototype uses one world for the whole 40 km.
- Sensor queries against the catalogue (finding a drifting reactor by its heat).
