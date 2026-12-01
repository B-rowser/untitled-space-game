-- Harvesters: gather whatever is nearest, bring it home, go again (the harvest loop runs in the
-- sim and keeps going when the ship is cut off from the uplink). If an enemy shows up close,
-- run for a depot with whatever is aboard and stay clear for a minute.
--
-- me.cargo_gas, me.cargo_metal, me.hold_capacity: tonnes aboard and room in the holds.
-- me.task: "none", "harvest", "ferry" or "unload".
-- harvest() / harvest("gas") / harvest("metal"), unload(), ferry(from_id, to_id).

local DANGER = 15000  -- m

function think(me, world)
	for _, t in world.tracks do
		if t.fresh ~= false and t.dist < DANGER and t.role ~= "harvester" and t.role ~= "transport" and t.role ~= "drone" then
			if me.task ~= "unload" then
				log("enemy close: running home")
				unload()
			end
			me.memory.wait_until = me.time + 60
			return
		end
	end
	if me.task == "none" and me.time >= (me.memory.wait_until or 0) then
		harvest()
	end
end
