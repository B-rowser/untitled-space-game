# Uplink

Code: `sim/src/battle_uplink.cpp`, plus sensor sharing in `battle_sensors.cpp`. Test: `tools/uplink_test`.

Each side has a **mothership**. It leads the fleet, and it is where the player's commands come
from. The **uplink** is the chain of communication from every ship back to it.

## Who links

- **Uplink modules.** Every ship larger than a fighter carries one, with a range. Corvettes
  reach 40 km, frigates 80 km and cruisers 150 km. The capital ship's command uplink reaches 300 km.
- **Relaying.** Two uplink ships link when they are within the shorter of their two ranges.
  Links relay, so a ship far from the mothership can still be on the chain through others.
- **Fighters.** Fighters have no uplink. A fighter joins through any linked uplink ship within
  that ship's range, but it relays nothing.
- **Recomputed often.** The chain is rebuilt on every sensor pass (5 times a second). A ship that
  comes back in range relinks at once, as long as its uplink module still works.

Uplink modules take damage and power like any other module. Destroy one and the ship drops off
the chain.

## What a link gives

| | Linked | Cut off |
| --- | --- | --- |
| Sensors | Shares what it sees, and sees what the fleet sees. Its guns can fire at targets only a friend can see. | Sees with its own sensors only. It remembers the fleet's last picture, which fades after 30 s. |
| Player | The player sees what it sees and can give it orders. | No vision from it, and no new orders. It keeps its last order. |
| Script | Runs. | Runs, and is now in charge. |

Scripts get `me.linked`.

## Losing the mothership

- **Takeover.** If the mothership is destroyed, or its command uplink is, the biggest ship with
  a working command uplink takes command. That takes 10 s (`Battle::kTakeover`), and nothing is
  linked during it.
- **Defeat.** If no such ship is left, the side is defeated and the game ends.

Today only capital ships carry a command uplink, so a second capital ship is your redundancy.
Other factions may get other ways to form a new mothership later.

## In Godot

- Faint lines show side 0's uplink chain. U toggles them.
- The ship panel shows each ship's uplink state.
- Orders to a cut-off ship are ignored.
- The report line announces a takeover, defeat or victory.
