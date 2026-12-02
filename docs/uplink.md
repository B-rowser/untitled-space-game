# Uplink

Code: `sim/src/battle_uplink.cpp`, plus sensor sharing in `battle_sensors.cpp`. Test: `tools/uplink_test`.

Each side has a **mothership**. It leads the fleet, and it is where the player's commands come
from. The **uplink** is the chain of communication from every ship back to it.

## Who links

- **Uplink modules.** Every ship larger than a fighter carries one, with a range. Corvettes
  reach 160 km, frigates 320 km and cruisers 600 km. The capital ship's command uplink reaches
  1200 km. Range is generous because distance costs time instead (see Order delay).
- **Relaying.** Two uplink ships link when they are within the shorter of their two ranges.
  Links relay, so a ship far from the mothership can still be on the chain through others.
- **Fighters.** Fighters have no uplink. A fighter joins through any linked uplink ship within
  that ship's range, but it relays nothing.
- **Recomputed often.** The chain is rebuilt on every sensor pass (5 times a second). A ship that
  comes back in range relinks at once, as long as its uplink module still works.

Uplink modules take damage and power like any other module. Destroy one and the ship drops off
the chain.

## Groups

The links form a web, not a single chain. Ships within link reach of each other form a
**proximity group**, whether or not the group reaches the mothership; a fighter joins the nearest
uplink ship that reaches it. Members of a group pool what their sensors see. The group that holds
the mothership is the side's picture, and the player's. A group cut off from it still fights with
its pooled picture, on its scripts. `Battle::shipGroup` names each ship's group by its lowest
member's index.

## Order delay

Orders travel the web at `Battle::kUplinkSpeed` (20 km/s) along the relay path from the
mothership, so a ship 300 km away along the chain hears an order 15 s after it was given. Orders
reach a ship in the order they were sent. An order that arrives at a ship that has been cut off
meanwhile is lost. Orders go through `Battle::command`; `orderDelay(ship)` says how long one sent
now would take and `ordersInFlight(ship)` how many are on the way.

## Subspace relays

Relays are map objectives. A relay is held by a ship with a working uplink (EMCON 2 or less)
inside its `radius` (5 km) while no enemy ship is inside it. While held, the holder and every
friendly ship within the relay's `range` join the uplink through subspace as if they were beside
the mothership: no order delay, and no relay chain needed. Lose it and those ships fall back to
the web, with its delay, or drop off the uplink. Taking and losing a relay are events
(`RelayTaken`, `RelayLost`). `Battle::relays()`, `relayHolder(r)`, `relaySide(r)`; in Godot
`get_relays(origin)`.

## What a link gives

| | Linked | Cut off |
| --- | --- | --- |
| Sensors | Shares what it sees, and sees what the fleet sees. Its guns can fire at targets only a friend can see. | Sees what its own group sees. It remembers the fleet's last picture, which fades after 30 s. |
| Player | The player sees what it sees and can give it orders, which arrive after the order delay. | No vision from it, and no new orders. It keeps its last order. |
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
- Orders to a cut-off ship are ignored; others arrive after the order delay.
- `SimBattle`: `get_ship_groups()`, `get_order_delay(ship)`, `get_orders_in_flight(ship)`,
  `can_link_at(ship, position, origin)` (would the ship be on the web there),
  `get_ship_detections(ship)` and `get_sensor_reach(ship)`.
- The report line announces a takeover, defeat or victory.
