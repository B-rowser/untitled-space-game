# RTS layer and HUD (M1 step 7)

Greybox command layer on top of the sim. Everything goes through `SimBattle`; the UI never
changes sim state except through orders, which the sim refuses for ships cut off from the uplink.

## Orders

| Order | Input | Sim call |
|---|---|---|
| Move | Right click: move disc (Shift for height), or the Move button | `order_move` |
| Attack | Ctrl+click an enemy, or Attack then click one | `order_attack` |
| Ram | R over an enemy, or Ram then click one | `order_ram` |
| Stop | Ctrl+S or Stop | `order_stop` |
| Hold fire | H or Hold fire (toggles the selection) | `set_hold_fire` |
| Run cold | C or Run cold (toggles) | `set_run_cold` |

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
