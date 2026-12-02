# RTS layer and HUD (M1 step 7)

Greybox command layer on top of the sim. Everything goes through `SimBattle`; the UI never
changes sim state except through orders, which the sim refuses for ships cut off from the uplink.

## Orders

| Order | Input | Sim call |
|---|---|---|
| Move | Right click: move disc (Shift for height), or the Move button; Ctrl queues | `order_move` |
| Attack | Right click or Ctrl+click an enemy, or Attack then click one | `order_attack` |
| Ram | R over an enemy, or Ram then click one | `order_ram` |
| Stop | Ctrl+S or Stop | `order_stop` |
| Hold fire | H or Hold fire (toggles the selection) | `set_hold_fire` |
| Run cold | C or Run cold (toggles) | `set_run_cold` |
| Hide | O or Hide | `order_hide` |

**Attack** (`Battle::orderAttack`) makes the ship close to its attack course and keeps every gun on
that target (`Ship::playerAim` wins over fire control's own pick and over the script's `attack`).
It holds until the target is wrecked or another order replaces it. It lifts hold fire.

**Hold fire** is the player's (`Ship::holdFire`) and is separate from the script's `fire_at_will`
/ `hold_fire`: while it is set, guns are quiet whatever the script says, except at an attack-order
target.

Esc or right click cancels a pending Attack / Ram pick.

## Selection

- Fleet list (left): one row per class, alive / total and how many are cut off. Click selects the
  class, Shift adds.
- Control groups: Ctrl+1..9 stores the selection, 1..9 selects it, pressing it again focuses it.
- One ship selected: the module panel (right). Several: a summary (classes, structure, cut off,
  holding fire, running cold, cruise drive, attack targets).

## Status and events

- Top line: who is in command (and a takeover in progress), ships on the uplink, enemy ships seen
  and tracked.
- Event log (bottom right): orders, ships lost and destroyed, ships dropping off or rejoining the
  uplink, mothership takeover, the outcome.
- Victory / defeat banner: a side loses when it has no ship left to take command
  (`get_side_status(side).defeated`) or no ship at all.

## Calm view (default) and tactical view

The screen is kept quiet so play can be judged; detail is on demand, as in Homeworld.

- **Always on:** a one-line clock and speed (top left), the fleet list, the command status line,
  the selection summary, the command bar and the move lines of the selected ships.
- **F1** shows the controls in a panel (a one-line hint otherwise). **F3** shows the sim
  counters (tick, step time, debris, rounds, hits and so on).
- **Command bar:** only the orders the selection can give. Harvest needs a scoop or mining rig,
  Ferry/Unload a hold, Repair/Refurbish a repair bay, Recrew a crew reserve. With nothing
  selected only Scripts shows.
- **Event log:** six lines at most, hidden when empty; each line fades after 20 s (scenario
  briefings after 90 s). Arrivals are no longer logged; the tag already says it.
- **Selected ships:** a short lead line and trail, one tag for the group at its centre (a single
  ship gets its own tag and gun ring), and a line to the ship's gun target. Hover a ship for its
  tag.
- **Contacts:** one small ring; the role tag shows on hover.
- **Overlay levels (Tab cycles, as in Homeworld's tactical overlay; V jumps to level 2 and back):**
  0 calm (default, as above); 1 adds every visible ship's motion, a tag per selected ship and
  contact tags; 2 adds sensor and fighter rings, gun rings, lines to what each ship sees and the
  coverage outline.
- **Order feedback:** a short double pulse where the order points, coloured by order type (move
  green, attack red, ram amber, repair blue).
- **Backspace** hides every panel and tag; **Home** focuses the home fleet.
- **Uplink lines (U)** start off.
- **Nebulae** are drawn as soft-edged volumes (clear face-on, denser at the rim) instead of a
  flat purple disc.

## Pings, health bars and the sensors view (after Homeworld 2)

`game/scripts/pings.gd`, `game/scripts/sensors_view.gd`. Both read the sim only.

- **Pings.** A short-lived marker in the world where something happened: a new contact (an
  enemy not seen in the last 20 s; "heat:" when thermal is all we have), a ship of ours lost, an
  enemy killed, a ship dropping off the uplink, a ship taking command, a derelict back in
  service. The ring closes in, holds with a slow pulse, then fades (4 to 6 s). Same-kind pings
  within 8 km merge and count up. Off screen, a ping is an arrow on the screen edge.
- **Battle pings.** Hits are pooled on a 15 km grid. After 6 hits a battle gets corner brackets,
  green ("winning") while we have dealt more damage than we took over the last 10 s, red
  otherwise; it lingers 6 s after the last hit. Hits on enemies count only while we see them.
- **Health bars.** A slim bar over each selected ship and the ship under the cursor (structure:
  green, amber under 50%, red under 25%; a blue line above for shields). Enemies under the cursor
  get one too while we see them.
- **Sensors view (Space).** The camera pulls out to frame everything we know about (at least
  150 km). Each cluster of ships becomes a blob: a screen-facing ring with a label ("12 ships
  8 Dart, 4 Kestrel" or "3 contacts  2 frigate, 1 cruiser") and a foot dropped to a reference
  plane at our fleet's height, so height reads in 3D. Clusters are single-linkage: ships closer
  than max(4 km, 3.5% of the camera distance) share a blob. Ours are blue, contacts red, and a
  blob in a battle takes the battle's colour. Click one of ours to select it (Shift adds).
  Space or Esc leaves: the camera goes to the blob under the cursor, or back where it was.
  Pause moved to **P** (or Pause).

`tests/sensors_test.gd` (headless, in CI) checks the blobs, blob click, P, ping merging, battle
colour and the health bar.

## Usability pass (after Homeworld 2 and 3)

`game/scripts/order_queue.gd` plus helpers in `main.gd`, `move_widget.gd`, `pings.gd`, `hud.gd`.
UI only: the sim sees the same order calls as before.

- **Contextual right click.** With ships selected, a right click on an enemy attacks it; on a
  derelict, or one of our ships below 95% hull, it sends the selection's repair ships (and, for a
  derelict, the ships with a crew reserve to recrew it); on one of our other ships it moves the
  selection to it, keeping the formation and stopping short. Empty space opens the move disc as
  before. Alt + right click on a ship, or a right click with nothing selected, opens the ship's
  menu (centre, zoom, follow, select).
- **Queued orders.** Ctrl + any right click queues the order instead of replacing the current
  one. The queue lives in the UI: when a ship's current order ends (no player order, no job, no
  live attack target, nothing still travelling the uplink), the next goes out. The Ctrl move disc
  opens from the end of the selection's queue. Selected ships draw their queue as a dim path
  with a cross at each stop. Any order given without Ctrl clears the queue. Ctrl, not Shift,
  queues, so Shift keeps setting the move height.
- **Stances (F5 aggressive, F6 neutral, F7 evasive; the Stance button cycles).** How a ship acts
  when the player is not steering it. A stance runs a copy of the ship's script with
  `local STANCE = "aggressive";` in front (same line, so error line numbers match), loaded as
  `<script>:<stance>`; the plain script is neutral. Saving the script reloads its stance copies.
  `default.luau`: neutral holds where it was put; aggressive never holds and chases even far
  unknown blips, falling back only below 10% hull; evasive keeps the nearest enemy beyond 1.3x its
  own gun range, holds otherwise, and falls back below 50%. Stances do not touch hold fire or
  running cold; those stay their own toggles.
- **Selection helpers.** M: all warships (not the mothership, harvesters, transports, tenders,
  drones). Home: the mothership, twice to centre on it. I: idle harvesters, twice to centre
  (a notice by the clock counts them and selects them on click). X: keep only the damaged ships of
  the selection (under 75% hull or a module down). Z: every ship of the same class(es). A drag box
  over warships and support ships keeps the warships only.
- **Focus last event (.).** The camera goes to the newest event (contact, loss, kill, battle,
  uplink loss); pressing again within 4 s steps back through the last 12.
- **Time buttons** right of the clock: pause, x0.05, x0.25, x1, x2, x4, x8. Shift+P toggles nearly
  paused (x0.05) and back; - now steps down to x0.05.
- **Move disc readouts.** Distance, height change and a rough arrival time for the slowest
  selected ship (burn, coast, flip and burn; past 30 km the cruise drive with its 8 s spool, held
  to the crew's g tolerance), and an amber warning when the straight line crosses an asteroid.
- **Focus compass.** A faint ring on the horizontal plane at the camera's orbit point with north
  marked; it brightens while the camera turns or pans and fades back when it stops.

`tests/orders_test.gd` (headless, in CI) covers each of these.

## Tactical overlay

`game/scripts/tactical_overlay.gd`. Reads the sim only.

- **Motion.** Every ship you can see has a line to where it will be in 20 s and a fading 40 s
  trail. There are no trails through the fog: an enemy's trail starts when we first see it.
- **Selected ships.** Each gets a tag with name, speed or cruise state (SPOOLING, CRUISE x km/s),
  whose orders it is following (your order, its script, or NO UPLINK), and cold or hold fire.
  - Up to 12 of them also get:
    - a sensor sphere: the range at which they see a frigate;
    - an inner ring: the range at which they see a fighter;
    - the gun range, as an orange ring;
    - a bright red line to each enemy they see themselves, a dim line to each one known only
      over the uplink, and a strong red line to their gun target.
  - "Sees itself" is estimated from range alone (the sim does not report it per ship), so a
    ship behind an asteroid can still get a bright line.
- **Sensor coverage (V).** One blended outline: the union of every friendly ship's sensor circle,
  seen from above. This is the edge of the fog of war. It is on by default.
- **Contacts.** An enemy in contact gets a red ring and its role ("heat only" if thermal is all
  we have). A lost track is a grey "role?  lost Ns" ring at its dead-reckoned position, growing
  150 m per second of age.
- **Camera follow.**
  - F focuses on the selection and keeps following it; F again stops.
  - Double click a ship (ours, or an enemy in contact) to select it, zoom in and follow it.
  - Right click a ship marker (within 14 px) to open its menu: Centre camera, Zoom to, Follow,
    and Select / Add to selection for ours, or Attack / Ram with the selection for an enemy.
    Right click on empty space still opens the move disc.
  - WASD/QE stop following.
- **Arrivals.** When a selected ship finishes a player move, the event log says so.
  `default.luau` now holds that spot: the ship shoots what comes into range and goes back if
  pushed off. Getting badly hurt still sends it back to the fleet. Before this change it ran off
  after the nearest enemy, which felt like ignoring the order.
- **Speed.** +/- now goes up to x32.

`tests/overlay_test.gd` (headless, in CI) checks follow, double click, the V toggle, the tags and
the hold after arrival. Screenshot: `DEMO=tactical` with `tests/shot.gd` (`DIST`, `YAW` optional).

## Unit script editor

F2 or the Scripts button. Pick a script, edit, Save (Ctrl+S) writes `data/scripts/<name>.luau` and
reloads it; a compile error is shown and ships keep the old version. Assign to selection hands the
selected ships to the script on screen. New copies `default.luau` under a new name. Files edited
outside the game are still picked up when their time stamp changes.

The camera ignores WASD/QE while a text field has the keyboard.

## Tests

`game/tests/rts_test.gd` (headless, in CI): class select, groups, hold fire, Attack pick and click,
the event log, and the editor's New / Save / Assign / compile error.
`tools/collision_test` covers attack and hold fire in the sim.
Screenshot: `DEMO=rts` (and `EDITOR=1`) with `tests/shot.gd`.
